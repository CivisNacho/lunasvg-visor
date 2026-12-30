#include "lunasvg.h"
#include "svgelement.h"
#include "cssparser.h"
#include "cssfonts.h"
#include "svganimation.h"
#include "htmlelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <functional>
#include <map>
#include <cassert>

namespace lunasvg {

inline bool decodeText(std::string_view input, std::string& output)
{
    output.clear();
    while(!input.empty()) {
        auto ch = input.front();
        input.remove_prefix(1);
        if(ch != '&') {
            output.push_back(ch);
            continue;
        }

        if(skipDelimiter(input, '#')) {
            int base = 10;
            if(skipDelimiter(input, 'x'))
                base = 16;
            unsigned int cp;
            if(!parseInteger(input, cp, base))
                return false;
            char c[5] = {0, 0, 0, 0, 0};
            if(cp < 0x80) {
                c[1] = 0;
                c[0] = char(cp);
            } else if(cp < 0x800) {
                c[2] = 0;
                c[1] = char((cp & 0x3F) | 0x80);
                cp >>= 6;
                c[0] = char(cp | 0xC0);
            } else if(cp < 0x10000) {
                c[3] = 0;
                c[2] = char((cp & 0x3F) | 0x80);
                cp >>= 6;
                c[1] = char((cp & 0x3F) | 0x80);
                cp >>= 6;
                c[0] = char(cp | 0xE0);
            } else if(cp < 0x200000) {
                c[4] = 0;
                c[3] = char((cp & 0x3F) | 0x80);
                cp >>= 6;
                c[2] = char((cp & 0x3F) | 0x80);
                cp >>= 6;
                c[1] = char((cp & 0x3F) | 0x80);
                cp >>= 6;
                c[0] = char(cp | 0xF0);
            }

            output.append(c);
        } else {
            if(skipString(input, "amp")) {
                output.push_back('&');
            } else if(skipString(input, "lt")) {
                output.push_back('<');
            } else if(skipString(input, "gt")) {
                output.push_back('>');
            } else if(skipString(input, "quot")) {
                output.push_back('\"');
            } else if(skipString(input, "apos")) {
                output.push_back('\'');
            } else {
                return false;
            }
        }

        if(!skipDelimiter(input, ';')) {
            return false;
        }
    }

    return true;
}

constexpr bool IS_STARTNAMECHAR(int c) { return IS_ALPHA(c) ||  c == '_' || c == ':'; }
constexpr bool IS_NAMECHAR(int c) { return IS_STARTNAMECHAR(c) || IS_NUM(c) || c == '-' || c == '.'; }

inline bool readIdentifier(std::string_view& input, std::string& output)
{
    if(input.empty() || !IS_STARTNAMECHAR(input.front()))
        return false;
    output.clear();
    do {
        output.push_back(input.front());
        input.remove_prefix(1);
    } while(!input.empty() && IS_NAMECHAR(input.front()));
    return true;
}

using EntityMap = std::map<std::string, std::string, std::less<>>;

// <!ENTITY name "value"> in the internal subset of the document type.
static void parseEntities(std::string_view input, EntityMap& entities)
{
    for(size_t n; (n = input.find("<!ENTITY")) != std::string_view::npos;) {
        input.remove_prefix(n + 8);
        std::string name;
        skipOptionalSpaces(input);
        if(!readIdentifier(input, name) || !skipOptionalSpaces(input) || (input.front() != '"' && input.front() != '\''))
            continue;
        auto quote = input.front();
        input.remove_prefix(1);
        auto end = input.find(quote);
        if(end == std::string_view::npos)
            return;
        entities.emplace(name, input.substr(0, end));
        input.remove_prefix(end + 1);
    }
}

// Returns false if they nest or grow too much, which only a malicious document does.
static bool expandEntities(std::string_view input, const EntityMap& entities, std::string& output, int depth = 0)
{
    constexpr size_t kMaxLength = size_t(256) << 20;
    if(depth > 16)
        return false;
    while(!input.empty()) {
        auto n = std::min(input.find('&'), input.length());
        output.append(input.substr(0, n));
        input.remove_prefix(n);
        if(input.empty())
            break;
        auto end = input.find(';');
        auto it = end == std::string_view::npos ? entities.end() : entities.find(input.substr(1, end - 1));
        if(it == entities.end()) {
            output.push_back('&');
            input.remove_prefix(1);
        } else {
            if(!expandEntities(it->second, entities, output, depth + 1))
                return false;
            input.remove_prefix(end + 1);
        }

        if(output.length() > kMaxLength) {
            return false;
        }
    }

    return true;
}

inline bool isTextContainer(const SVGElement* element)
{
    return element && (element->id() == ElementID::Text || element->id() == ElementID::Tspan || element->id() == ElementID::TextPath);
}

inline bool isNumber(std::string_view input)
{
    return !input.empty() && input.length() < 6 && std::all_of(input.begin(), input.end(), [](char c) { return IS_NUM(c); });
}

// The style that the old attributes of HTML stand for, or an empty one.
inline std::string htmlAttributeStyle(ElementID id, std::string_view name, const std::string& value)
{
    if(value.find_first_of(";{}") != std::string::npos)
        return std::string();
    const auto isCell = id == ElementID::HtmlTd || id == ElementID::HtmlTh;
    const auto isTable = id == ElementID::HtmlTable;
    if(name == "dir")
        return "direction:" + value;
    if(name == "align" && (value == "left" || value == "right" || value == "center")) {
        if(!isTable)
            return "text-align:" + value;
        return value == "left" ? std::string() : value == "center" ? "margin-left:auto;margin-right:auto" : "margin-left:auto";
    }

    if(name == "valign" && (isCell || id == ElementID::HtmlTr))
        return "vertical-align:" + value;
    if(isCell && (name == "colspan" || name == "rowspan") && isNumber(value))
        return (name == "colspan" ? "grid-column-start:span " : "grid-row-start:span ") + value;
    if(name == "bgcolor")
        return "background-color:" + value;
    if((name == "width" || name == "height") && (isTable || isCell || id == ElementID::HtmlTr || id == ElementID::HtmlHr)) {
        if(isNumber(value))
            return std::string(name) + ':' + value + "px";
        return isNumber(std::string_view(value).substr(0, value.length() - (value.empty() ? 0 : 1))) && value.back() == '%' ? std::string(name) + ':' + value : std::string();
    }

    if(isTable && name == "border" && isNumber(value))
        return "border:" + value + "px outset gray";
    if(isTable && name == "cellspacing" && isNumber(value))
        return "border-spacing:" + value + "px";
    if(id == ElementID::HtmlFont && name == "face")
        return "font-family:" + value;
    if(id == ElementID::HtmlFont && name == "size") {
        static const char* const sizes[] = {"10px", "13px", "16px", "18px", "24px", "32px", "48px"};
        if(value.length() == 1 && value[0] >= '1' && value[0] <= '7')
            return std::string("font-size:") + sizes[value[0] - '1'];
        if(value.length() == 2 && (value[0] == '+' || value[0] == '-') && value[1] >= '1' && value[1] <= '6')
            return std::string("font-size:") + sizes[std::clamp(3 + (value[0] == '+' ? value[1] - '0' : '0' - value[1]), 1, 7) - 1];
    }

    return std::string();
}

inline bool isHtmlContainer(const SVGElement* element)
{
    return element && (element->id() == ElementID::ForeignObject || isHtmlElement(element->id()));
}

// The same name can be of SVG or of HTML, depending on where it is.
static ElementID elementIdInside(const SVGElement* parent, const std::string& name, std::string_view* style = nullptr)
{
    if(isHtmlContainer(parent) && name != "svg" && name != "svg:svg" && name != "style")
        return htmlelementid(name, style);
    auto id = elementid(name);
    if(id == ElementID::G && isTextContainer(parent) && (name == "a" || name == "svg:a"))
        id = ElementID::Tspan; // a link in the middle of a text is part of it
    return id;
}

bool Document::parse(const char* data, size_t length)
{
    constexpr int kMaxDepth = 400; // of the elements inside others, because they are laid out and drawn one inside another
    int depth = 0;
    std::string expanded;
    std::string buffer;
    std::string styleSheet;
    SVGElement* currentElement = nullptr;
    int ignoring = 0;
    std::map<const SVGElement*, std::string> cellStyles; // what the attributes of a table say of its cells
    auto handleText = [&](const std::string_view& text, bool in_cdata) {
        if(text.empty() || currentElement == nullptr || ignoring > 0)
            return;
        if(!isTextContainer(currentElement) && !isHtmlContainer(currentElement) && currentElement->id() != ElementID::Style) {
            return;
        }

        if(in_cdata) {
            buffer.assign(text);
        } else {
            decodeText(text, buffer);
        }

        if(currentElement->id() == ElementID::Style) {
            const auto& type = currentElement->getAttribute(PropertyID::Type);
            if(type.empty() || (type.length() == 8 && std::equal(type.begin(), type.end(), "text/css", [](char a, char b) { return (a | 32) == (b | 32); }))) {
                removeStyleComments(buffer);
                styleSheet.append(buffer);
            }
        } else {
            auto node = std::make_unique<SVGTextNode>(this);
            node->setData(buffer);
            currentElement->addChild(std::move(node));
        }
    };

    std::string_view input(data, length);
    while(!input.empty()) {
        if(currentElement) {
            auto text = input.substr(0, input.find('<'));
            handleText(text, false);
            input.remove_prefix(text.length());
        } else {
            if(!skipOptionalSpaces(input)) {
                break;
            }
        }

        if(!skipDelimiter(input, '<'))
            return false;
        if(skipDelimiter(input, '?')) {
            if(!readIdentifier(input, buffer))
                return false;
            auto n = input.find("?>");
            if(n == std::string_view::npos)
                return false;
            input.remove_prefix(n + 2);
            continue;
        }

        if(skipDelimiter(input, '!')) {
            if(skipString(input, "--")) {
                auto n = input.find("-->");
                if(n == std::string_view::npos)
                    return false;
                input.remove_prefix(n + 3);
                continue;
            }

            if(skipString(input, "[CDATA[")) {
                auto n = input.find("]]>");
                if(n == std::string_view::npos)
                    return false;
                handleText(input.substr(0, n), true);
                input.remove_prefix(n + 3);
                continue;
            }

            if(skipString(input, "DOCTYPE")) {
                while(!input.empty() && input.front() != '>') {
                    if(input.front() == '[') {
                        int brackets = 1;
                        input.remove_prefix(1);
                        const auto subset = input;
                        while(!input.empty() && brackets > 0) {
                            if(input.front() == '[') ++brackets;
                            else if(input.front() == ']') --brackets;
                            input.remove_prefix(1);
                        }

                        EntityMap entities;
                        parseEntities(subset.substr(0, subset.length() - input.length()), entities);
                        if(!entities.empty() && expanded.empty()) {
                            if(!expandEntities(input, entities, expanded))
                                return false;
                            input = expanded;
                        }
                    } else {
                        input.remove_prefix(1);
                    }
                }

                if(!skipDelimiter(input, '>'))
                    return false;
                continue;
            }

            return false;
        }

        if(skipDelimiter(input, '/')) {
            if(currentElement == nullptr && ignoring == 0)
                return false;
            if(!readIdentifier(input, buffer))
                return false;
            if(ignoring == 0) {
                if(currentElement == nullptr || elementIdInside(currentElement->parentElement(), buffer) != currentElement->id())
                    return false;
                currentElement = currentElement->parentElement();
                --depth;
            } else {
                --ignoring;
            }

            skipOptionalSpaces(input);
            if(!skipDelimiter(input, '>'))
                return false;
            continue;
        }

        if(!readIdentifier(input, buffer))
            return false;
        SVGElement* element = nullptr;
        AnimationNode* animation = nullptr;
        const auto childIndex = currentElement && ignoring == 0 ? currentElement->addChildIndex() : 1;
        const auto animationName = std::string_view(buffer).substr(buffer.find(':') + 1); // all of it if there is no prefix
        if(ignoring > 0) {
            if(animationName == "mpath" && m_animations)
                animation = m_animations->addNode(animationName, nullptr);
            ++ignoring;
        } else {
            std::string_view style;
            auto id = elementIdInside(currentElement, buffer, &style);
            if(id == ElementID::Unknown || depth >= kMaxDepth) {
                ignoring = 1;
                if(currentElement && (animationName == "animate" || animationName == "set" || animationName == "animateTransform" || animationName == "animateMotion")) {
                    if(m_animations == nullptr)
                        m_animations = std::make_unique<SVGAnimations>(m_rootElement.get());
                    animation = m_animations->addNode(animationName, currentElement);
                }
            } else {
                if(m_rootElement && currentElement == nullptr)
                    return false;
                if(m_rootElement == nullptr) {
                    if(id != ElementID::Svg)
                        return false;
                    m_rootElement = std::make_unique<SVGRootElement>(this);
                    element = m_rootElement.get();
                } else {
                    auto child = SVGElement::create(this, id);
                    element = child.get();
                    currentElement->addChild(std::move(child));
                    element->setChildIndex(childIndex);
                    parseInlineStyle(style, element, 0);
                    if(id == ElementID::HtmlUl || id == ElementID::HtmlOl) {
                        // The lists inside other ones have no margins, and their marks are others.
                        int level = 0;
                        for(auto parent = element->parentElement(); parent && isHtmlElement(parent->id()); parent = parent->parentElement())
                            level += parent->id() == ElementID::HtmlUl || parent->id() == ElementID::HtmlOl;
                        if(level > 0)
                            parseInlineStyle("margin:0", element, 0);
                        if(id == ElementID::HtmlOl)
                            parseInlineStyle("list-style:decimal", element, 0);
                        else
                            parseInlineStyle(level == 0 ? "list-style:disc" : level == 1 ? "list-style:circle" : "list-style:square", element, 0);
                    } else if(id == ElementID::HtmlTd || id == ElementID::HtmlTh) {
                        for(auto parent = element->parentElement(); parent && isHtmlElement(parent->id()); parent = parent->parentElement()) {
                            if(parent->id() == ElementID::HtmlTable) {
                                if(auto it = cellStyles.find(parent); it != cellStyles.end())
                                    parseInlineStyle(it->second, element, 1);
                                break;
                            }
                        }
                    }
                }
            }
        }

        if(element)
            element->setName(animationName);
        skipOptionalSpaces(input);
        while(readIdentifier(input, buffer)) {
            skipOptionalSpaces(input);
            if(!skipDelimiter(input, '='))
                return false;
            skipOptionalSpaces(input);
            if(input.empty() || !(input.front() == '\"' || input.front() == '\''))
                return false;
            auto quote = input.front();
            input.remove_prefix(1);
            auto n = input.find(quote);
            if(n == std::string_view::npos)
                return false;
            if(animation) {
                std::string value;
                decodeText(input.substr(0, n), value);
                const auto isReference = buffer == "href" || (buffer.length() > 5 && buffer.compare(buffer.length() - 5, 5, ":href") == 0);
                animation->attributes[isReference ? ignoring > 1 ? "mpath" : "href" : buffer] = value;
            }

            auto id = PropertyID::Unknown;
            if(element != nullptr)
                id = propertyid(buffer);
            if(isHtmlProperty(id))
                id = PropertyID::Unknown;
            constexpr size_t kMaxOther = 1024; // for the styles, that do not need the long ones
            if(element && id == PropertyID::Unknown && n <= kMaxOther && (buffer.find(':') == std::string::npos || buffer == "xml:lang")) {
                std::string value;
                decodeText(input.substr(0, n), value);
                element->setOtherAttribute(buffer, std::move(value));
            }

            if(element && element->id() == ElementID::HtmlImg && buffer == "src")
                id = PropertyID::Href;
            const auto isPlainReference = buffer == "href";
            if(element && isHtmlElement(element->id())) {
                std::string value;
                decodeText(input.substr(0, n), value);
                parseInlineStyle(htmlAttributeStyle(element->id(), buffer, value), element, 1);
                if(element->id() == ElementID::HtmlTable) {
                    if(buffer == "border" && value != "0")
                        cellStyles[element] += "border:1px inset gray;";
                    else if(buffer == "cellpadding" && isNumber(value))
                        cellStyles[element] += "padding:" + value + "px;";
                }
            }

            switch(id) { // these are only for CSS
            case PropertyID::Background_Color:
            case PropertyID::Font:
            case PropertyID::Isolation:
            case PropertyID::Marker:
            case PropertyID::Mix_Blend_Mode:
                id = PropertyID::Unknown;
                break;
            default:
                break;
            }

            if(id != PropertyID::Unknown) {
                decodeText(input.substr(0, n), buffer);
                if(id == PropertyID::Style) {
                    removeStyleComments(buffer);
                    parseInlineStyle(buffer, element);
                } else {
                    if(id == PropertyID::Id)
                        m_rootElement->addElementById(buffer, element);
                    // href wins over xlink:href, whatever their order.
                    element->setAttribute(id == PropertyID::Href && isPlainReference ? 0x2 : 0x1, id, buffer);
                }
            }

            input.remove_prefix(n + 1);
            skipOptionalSpaces(input);
        }

        if(skipDelimiter(input, '>')) {
            if(element != nullptr) {
                currentElement = element;
                ++depth;
            }

            continue;
        }

        if(skipDelimiter(input, '/')) {
            if(!skipDelimiter(input, '>'))
                return false;
            if(ignoring > 0)
                --ignoring;
            continue;
        }

        return false;
    }

    if(m_rootElement == nullptr || ignoring > 0 || !input.empty())
        return false;
    applyStyleSheet(styleSheet);
    wrapDrawings(m_rootElement.get());
    m_rootElement->applyVariables(SVGVariables(), false);

    // The collections of icons are hidden in the pages, but as an image they are seen with their usual size.
    if(m_rootElement->getAttribute(PropertyID::Display) == "none")
        m_rootElement->replaceAttribute(PropertyID::Display, emptyString, false);
    for(auto id : {PropertyID::Width, PropertyID::Height}) {
        Length length;
        if(length.parse(m_rootElement->getAttribute(id), LengthNegativeMode::Allow) && length.value() == 0.f) {
            m_rootElement->replaceAttribute(id, "100%", false);
        }
    }

    if(m_animations) {
        m_animations->addFromNodes();
        if(m_animations->isEmpty()) {
            m_animations.reset();
        }
    }

    m_rootElement->build();
    setTime(0.0);
    return true;
}

void Document::applyStyleSheet(const std::string& content)
{
    CssMedia media;
    media.isDark = m_isDark;
    LengthContext lengthContext(m_rootElement.get());
    const auto& viewBox = m_rootElement->viewBox().value();
    auto sideOf = [&](const SVGLength& length, float viewBoxSide, float defaultValue) {
        const auto& value = length.value();
        if(m_rootElement->hasAttribute(length.id()) && (value.units() == LengthUnits::None || value.units() == LengthUnits::Px || value.units() == LengthUnits::Em || value.units() == LengthUnits::Rem))
            return lengthContext.valueForLength(length);
        return viewBoxSide > 0.f ? viewBoxSide : defaultValue;
    };

    media.width = sideOf(m_rootElement->width(), viewBox.w, media.width);
    media.height = sideOf(m_rootElement->height(), viewBox.h, media.height);
    CssParser parser(media);
    parser.parse(content);
    for(auto& [name, rules] : parser.keyframes()) {
        if(m_animations == nullptr)
            m_animations = std::make_unique<SVGAnimations>(m_rootElement.get());
        m_animations->setKeyframes(name, std::move(rules));
    }

    for(const auto& descriptors : parser.fontFaces())
        m_fonts->add(descriptors);
    parser.apply(m_rootElement.get());
}

ElementList Document::querySelectorAll(const std::string& content) const
{
    ElementList elements;
    for(auto element : querySelectors(m_rootElement.get(), content))
        elements.push_back(element);
    return elements;
}

} // namespace lunasvg
