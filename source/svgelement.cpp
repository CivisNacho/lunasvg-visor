#include "svgelement.h"
#include "cssvalue.h"
#include "svganimation.h"
#include "svgpaintelement.h"
#include "svggeometryelement.h"
#include "htmlelement.h"
#include "svgtextelement.h"
#include "svgfilterelement.h"
#include "svgproperty.h"
#include "svglayoutstate.h"
#include "svgrenderstate.h"
#include "svgparserutils.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <functional>
#include <optional>
#include <windows.h>
#endif

#include <algorithm>

#include <cassert>
#include <cstring>
#include <cmath>

namespace lunasvg {

// The names of HTML that change something. The rest are drawn as a <span>.
static const struct {
    std::string_view name;
    ElementID value;
    std::string_view style;
} htmlElements[] = {
    {"b", ElementID::HtmlB, "font-weight:bold"},
    {"big", ElementID::HtmlOther, "font-size:larger"},
    {"blockquote", ElementID::HtmlBlockquote, "display:block;margin:1em 40px"},
    {"body", ElementID::HtmlBody, "display:block;margin:8px"},
    {"br", ElementID::HtmlBr, ""},
    {"caption", ElementID::HtmlBlock, "display:table-caption;text-align:center"},
    {"center", ElementID::HtmlBlock, "display:block;text-align:center"},
    {"code", ElementID::HtmlCode, "font-family:monospace"},
    {"dd", ElementID::HtmlBlock, "display:block;margin-left:40px"},
    {"del", ElementID::HtmlS, "text-decoration:line-through"},
    {"div", ElementID::HtmlDiv, "display:block"},
    {"dl", ElementID::HtmlBlock, "display:block;margin:1em 0"},
    {"dt", ElementID::HtmlBlock, "display:block"},
    {"em", ElementID::HtmlEm, "font-style:italic"},
    {"font", ElementID::HtmlFont, ""},
    {"h1", ElementID::HtmlH1, "display:block;font-size:2em;margin:.67em 0;font-weight:bold"},
    {"h2", ElementID::HtmlH2, "display:block;font-size:1.5em;margin:.83em 0;font-weight:bold"},
    {"h3", ElementID::HtmlH3, "display:block;font-size:1.17em;margin:1em 0;font-weight:bold"},
    {"h4", ElementID::HtmlH4, "display:block;margin:1.33em 0;font-weight:bold"},
    {"h5", ElementID::HtmlH5, "display:block;font-size:.83em;margin:1.67em 0;font-weight:bold"},
    {"h6", ElementID::HtmlH6, "display:block;font-size:.67em;margin:2.33em 0;font-weight:bold"},
    {"hr", ElementID::HtmlHr, "display:block;margin:.5em 0;border:1px solid gray"},
    {"html", ElementID::HtmlBlock, "display:block"},
    {"i", ElementID::HtmlI, "font-style:italic"},
    {"img", ElementID::HtmlImg, "display:inline-block"},
    {"kbd", ElementID::HtmlCode, "font-family:monospace"},
    {"li", ElementID::HtmlLi, "display:list-item"},
    {"mark", ElementID::HtmlOther, "background-color:yellow;color:black"},
    {"ol", ElementID::HtmlOl, "display:block;margin:1em 0;padding-left:40px"},
    {"p", ElementID::HtmlP, "display:block;margin:1em 0"},
    {"pre", ElementID::HtmlPre, "display:block;margin:1em 0;font-family:monospace;white-space:pre"},
    {"s", ElementID::HtmlS, "text-decoration:line-through"},
    {"section", ElementID::HtmlBlock, "display:block"},
    {"small", ElementID::HtmlSmall, "font-size:smaller"},
    {"span", ElementID::HtmlSpan, ""},
    {"strike", ElementID::HtmlS, "text-decoration:line-through"},
    {"strong", ElementID::HtmlStrong, "font-weight:bold"},
    {"sub", ElementID::HtmlSub, "vertical-align:sub;font-size:smaller"},
    {"sup", ElementID::HtmlSup, "vertical-align:super;font-size:smaller"},
    {"table", ElementID::HtmlTable, "display:table;box-sizing:border-box"},
    {"tbody", ElementID::HtmlTbody, "display:table-row-group"},
    {"td", ElementID::HtmlTd, "display:table-cell;padding:1px;vertical-align:middle"},
    {"tfoot", ElementID::HtmlTbody, "display:table-row-group"},
    {"th", ElementID::HtmlTh, "display:table-cell;padding:1px;vertical-align:middle;font-weight:bold;text-align:center"},
    {"thead", ElementID::HtmlTbody, "display:table-row-group"},
    {"tr", ElementID::HtmlTr, "display:table-row"},
    {"u", ElementID::HtmlU, "text-decoration:underline"},
    {"ul", ElementID::HtmlUl, "display:block;margin:1em 0;padding-left:40px"}
};

ElementID htmlelementid(std::string_view name, std::string_view* style)
{
    if(auto colon = name.find(':'); colon != std::string_view::npos)
        name.remove_prefix(colon + 1);
    for(const auto& element : htmlElements) {
        if(element.name == name) {
            if(style)
                *style = element.style;
            return element.value;
        }
    }

    // These are not for the page.
    for(auto hidden : {"head", "link", "meta", "script", "template", "title"}) {
        if(name == hidden) {
            return ElementID::Unknown;
        }
    }

    return ElementID::HtmlOther;
}

ElementID elementid(const std::string_view& name)
{
    if(name.substr(0, 4) == "svg:") // <svg:rect>: documents that declare the SVG namespace with its usual prefix
        return elementid(name.substr(4));

    static const struct {
        std::string_view name;
        ElementID value;
    } table[] = {
        {"a", ElementID::G},
        {"circle", ElementID::Circle},
        {"clipPath", ElementID::ClipPath},
        {"defs", ElementID::Defs},
        {"ellipse", ElementID::Ellipse},
        {"feBlend", ElementID::FeBlend},
        {"feColorMatrix", ElementID::FeColorMatrix},
        {"feComponentTransfer", ElementID::FeComponentTransfer},
        {"feComposite", ElementID::FeComposite},
        {"feConvolveMatrix", ElementID::FeConvolveMatrix},
        {"feDiffuseLighting", ElementID::FeDiffuseLighting},
        {"feDisplacementMap", ElementID::FeDisplacementMap},
        {"feDistantLight", ElementID::FeDistantLight},
        {"feDropShadow", ElementID::FeDropShadow},
        {"feFlood", ElementID::FeFlood},
        {"feFuncA", ElementID::FeFuncA},
        {"feFuncB", ElementID::FeFuncB},
        {"feFuncG", ElementID::FeFuncG},
        {"feFuncR", ElementID::FeFuncR},
        {"feGaussianBlur", ElementID::FeGaussianBlur},
        {"feImage", ElementID::FeImage},
        {"feMerge", ElementID::FeMerge},
        {"feMergeNode", ElementID::FeMergeNode},
        {"feMorphology", ElementID::FeMorphology},
        {"feOffset", ElementID::FeOffset},
        {"fePointLight", ElementID::FePointLight},
        {"feSpecularLighting", ElementID::FeSpecularLighting},
        {"feSpotLight", ElementID::FeSpotLight},
        {"feTile", ElementID::FeTile},
        {"feTurbulence", ElementID::FeTurbulence},
        {"filter", ElementID::Filter},
        {"foreignObject", ElementID::ForeignObject},
        {"g", ElementID::G},
        {"image", ElementID::Image},
        {"line", ElementID::Line},
        {"linearGradient", ElementID::LinearGradient},
        {"marker", ElementID::Marker},
        {"mask", ElementID::Mask},
        {"path", ElementID::Path},
        {"pattern", ElementID::Pattern},
        {"polygon", ElementID::Polygon},
        {"polyline", ElementID::Polyline},
        {"radialGradient", ElementID::RadialGradient},
        {"rect", ElementID::Rect},
        {"stop", ElementID::Stop},
        {"style", ElementID::Style},
        {"svg", ElementID::Svg},
        {"switch", ElementID::Switch},
        {"symbol", ElementID::Symbol},
        {"text", ElementID::Text},
        {"textPath", ElementID::TextPath},
        {"tspan", ElementID::Tspan},
        {"use", ElementID::Use}
    };

    auto it = std::lower_bound(table, std::end(table), name, [](const auto& item, const auto& name) { return item.name < name; });
    if(it == std::end(table) || it->name != name)
        return ElementID::Unknown;
    return it->value;
}

SVGTextNode::SVGTextNode(Document* document)
    : SVGNode(document)
{
}

void SVGTextNode::setData(const std::string& data)
{
    rootElement()->setNeedsLayout();
    m_data.assign(data);
}

std::unique_ptr<SVGNode> SVGTextNode::clone(bool deep) const
{
    auto node = std::make_unique<SVGTextNode>(document());
    node->setData(m_data);
    return node;
}

const std::string emptyString;

std::unique_ptr<SVGElement> SVGElement::create(Document* document, ElementID id)
{
    switch(id) {
    case ElementID::Svg:
        return std::make_unique<SVGSVGElement>(document);
    case ElementID::Path:
        return std::make_unique<SVGPathElement>(document);
    case ElementID::G:
    case ElementID::Switch:
        return std::make_unique<SVGGElement>(document, id);
    case ElementID::Rect:
        return std::make_unique<SVGRectElement>(document);
    case ElementID::Circle:
        return std::make_unique<SVGCircleElement>(document);
    case ElementID::Ellipse:
        return std::make_unique<SVGEllipseElement>(document);
    case ElementID::Line:
        return std::make_unique<SVGLineElement>(document);
    case ElementID::Defs:
        return std::make_unique<SVGDefsElement>(document);
    case ElementID::Polygon:
    case ElementID::Polyline:
        return std::make_unique<SVGPolyElement>(document, id);
    case ElementID::Stop:
        return std::make_unique<SVGStopElement>(document);
    case ElementID::LinearGradient:
        return std::make_unique<SVGLinearGradientElement>(document);
    case ElementID::RadialGradient:
        return std::make_unique<SVGRadialGradientElement>(document);
    case ElementID::Symbol:
        return std::make_unique<SVGSymbolElement>(document);
    case ElementID::Use:
        return std::make_unique<SVGUseElement>(document);
    case ElementID::Pattern:
        return std::make_unique<SVGPatternElement>(document);
    case ElementID::Mask:
        return std::make_unique<SVGMaskElement>(document);
    case ElementID::ClipPath:
        return std::make_unique<SVGClipPathElement>(document);
    case ElementID::Marker:
        return std::make_unique<SVGMarkerElement>(document);
    case ElementID::Image:
        return std::make_unique<SVGImageElement>(document);
    case ElementID::Style:
        return std::make_unique<SVGStyleElement>(document);
    case ElementID::Text:
        return std::make_unique<SVGTextElement>(document);
    case ElementID::Tspan:
        return std::make_unique<SVGTSpanElement>(document);
    case ElementID::TextPath:
        return std::make_unique<SVGTextPathElement>(document);
    case ElementID::Filter:
        return std::make_unique<SVGFilterElement>(document);
    case ElementID::ForeignObject:
        return std::make_unique<SVGForeignObjectElement>(document);
    case ElementID::FeBlend:
    case ElementID::FeColorMatrix:
    case ElementID::FeComponentTransfer:
    case ElementID::FeComposite:
    case ElementID::FeConvolveMatrix:
    case ElementID::FeDiffuseLighting:
    case ElementID::FeDisplacementMap:
    case ElementID::FeDropShadow:
    case ElementID::FeFlood:
    case ElementID::FeGaussianBlur:
    case ElementID::FeImage:
    case ElementID::FeMerge:
    case ElementID::FeMorphology:
    case ElementID::FeOffset:
    case ElementID::FeSpecularLighting:
    case ElementID::FeTile:
    case ElementID::FeTurbulence:
        return std::make_unique<SVGFilterPrimitiveElement>(document, id);
    case ElementID::FeDistantLight:
    case ElementID::FeFuncA:
    case ElementID::FeFuncB:
    case ElementID::FeFuncG:
    case ElementID::FeFuncR:
    case ElementID::FeMergeNode:
    case ElementID::FePointLight:
    case ElementID::FeSpotLight:
        return std::make_unique<SVGFilterChildElement>(document, id);
    default:
        assert(isHtmlElement(id));
        return std::make_unique<HTMLElement>(document, id);
    }
}

SVGElement::SVGElement(Document* document, ElementID id)
    : SVGNode(document)
    , m_id(id)
{
}

bool SVGElement::hasAttribute(const std::string_view& name) const
{
    auto id = propertyid(name);
    if(id == PropertyID::Unknown)
        return false;
    return hasAttribute(id);
}

const std::string& SVGElement::getAttribute(const std::string_view& name) const
{
    auto id = propertyid(name);
    if(id == PropertyID::Unknown)
        return emptyString;
    return getAttribute(id);
}

bool SVGElement::setAttribute(const std::string_view& name, const std::string& value)
{
    auto id = propertyid(name);
    if(id == PropertyID::Unknown)
        return false;
    return setAttribute(0x1000, id, value);
}

const Attribute* SVGElement::findAttribute(PropertyID id) const
{
    for(const auto& attribute : m_attributes) {
        if(id == attribute.id()) {
            return &attribute;
        }
    }

    return nullptr;
}

bool SVGElement::hasAttribute(PropertyID id) const
{
    for(const auto& attribute : m_attributes) {
        if(id == attribute.id()) {
            return true;
        }
    }

    return false;
}

const std::string& SVGElement::getAttribute(PropertyID id) const
{
    for(const auto& attribute : m_attributes) {
        if(id == attribute.id()) {
            return attribute.value();
        }
    }

    return emptyString;
}

bool resolveVariables(std::string& value, const SVGVariables& variables)
{
    constexpr size_t kMaxLength = 1 << 16; // the ones that refer to each other can grow without end
    constexpr int kMaxCount = 256;
    int count = 0;
    for(size_t begin; (begin = value.rfind("var(")) != std::string::npos;) { // the last one has no other inside
        auto end = value.find(')', begin);
        for(auto open = value.find('(', begin + 4); open < end && end != std::string::npos; open = value.find('(', open + 1))
            end = value.find(')', end + 1); // the fallback has functions of its own, such as rgb()
        if(end == std::string::npos || value.length() > kMaxLength || ++count > kMaxCount)
            return false;
        const auto comma = std::min(value.find(',', begin), end);
        std::string_view name(value);
        name = name.substr(begin + 4, comma - begin - 4);
        stripLeadingAndTrailingSpaces(name);
        std::string replacement;
        if(auto it = variables.find(name); it != variables.end())
            replacement = it->second;
        else if(comma < end)
            replacement = value.substr(comma + 1, end - comma - 1);
        else
            return false;
        value.replace(begin, end + 1 - begin, replacement);
    }

    auto first = value.find_first_not_of(" \t\r\n");
    value.erase(0, first == std::string::npos ? value.length() : first);
    return !value.empty();
}

void SVGElement::setVariable(int specificity, const std::string& name, const std::string& value)
{
    auto& variable = m_variables[name];
    if(specificity >= variable.first) {
        variable = std::make_pair(specificity, value);
    }
}

// The value is only known once the whole document is read.
static bool isPending(const std::string& value)
{
    return value.find("var(--") != std::string::npos || value.find("light-dark(") != std::string::npos;
}

void SVGElement::applyVariables(const SVGVariables& inherited, bool isDark)
{
    SVGVariables own;
    auto variables = &inherited;
    if(!m_variables.empty()) {
        own = inherited;
        for(const auto& [name, value] : m_variables)
            own[name] = value.second;
        // The ones that refer to others take the values that those have here, not where they are used.
        const auto declared = own;
        for(const auto& [name, value] : m_variables) {
            if(value.second.find("var(--") == std::string::npos)
                continue;
            if(!resolveVariables(own[name], declared)) {
                own.erase(name);
            }
        }

        variables = &own;
    }

    std::vector<Attribute> pending;
    m_attributes.remove_if([&](const auto& attribute) {
        if(!isPending(attribute.value()))
            return false;
        pending.push_back(attribute);
        return true;
    });

    if(const auto& scheme = getAttribute(PropertyID::Color_Scheme); !scheme.empty()) {
        auto hasLight = false, hasDark = false;
        for(auto word : splitCss(scheme)) {
            hasLight |= word == "light";
            hasDark |= word == "dark";
        }

        isDark = hasDark && (!hasLight || document()->isDark());
        setAttribute(0x2000, PropertyID::Color_Scheme, isDark ? "dark" : "light");
    }

    for(const auto& attribute : pending) {
        auto value = attribute.value();
        if(resolveVariables(value, *variables)) {
            resolveSchemes(value, isDark);
            simplifyMath(value);
            setStyle(attribute.specificity(), attribute.id(), value);
        }
    }

    if(document()->animations() && hasAttribute(PropertyID::Animation_Name))
        document()->animations()->addFromStyle(this, *variables, isDark);
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child)) {
            element->applyVariables(*variables, isDark);
        }
    }
}

// margin and padding: the top, the right, the bottom and the left.
static bool setSides(SVGElement* element, int specificity, std::string_view input, std::initializer_list<PropertyID> ids)
{
    std::vector<std::string> values;
    while(skipOptionalSpaces(input) && values.size() < 4) {
        size_t count = 0;
        while(count < input.length() && !IS_WS(input[count]))
            ++count;
        values.emplace_back(input.substr(0, count));
        input.remove_prefix(count);
    }

    if(values.empty())
        return false;
    if(values.size() < 2)
        values.push_back(values[0]);
    if(values.size() < 3)
        values.push_back(values[0]);
    if(values.size() < 4)
        values.push_back(values[1]);
    auto value = values.begin();
    for(auto id : ids)
        element->setAttribute(specificity, id, *value++);
    return true;
}

// Two values, or one for both.
static bool setPair(SVGElement* element, int specificity, const std::string& input, char separator, PropertyID first, PropertyID second)
{
    std::string_view value(input);
    stripLeadingAndTrailingSpaces(value);
    const auto end = value.find(separator);
    element->setAttribute(specificity, first, std::string(value.substr(0, end)));
    if(separator == ' ' || end != std::string_view::npos)
        element->setAttribute(specificity, second, std::string(end == std::string_view::npos ? value : value.substr(end + 1)));
    return true;
}

// Sets the properties that a shorthand stands for.
static bool setFont(SVGElement* element, int specificity, std::string_view input)
{
    std::string style("normal"), variant("normal"), weight("normal"), size, lineHeight("normal");
    while(skipOptionalSpaces(input)) {
        size_t count = 0;
        while(count < input.length() && !IS_WS(input[count]))
            ++count;
        auto word = input.substr(0, count);
        input.remove_prefix(count);
        if(word == "italic" || word == "oblique") {
            style.assign(word);
        } else if(word == "bold" || word == "bolder" || word == "lighter" || (word.length() == 3 && word.substr(1) == "00")) {
            weight.assign(word);
        } else if(word == "small-caps") {
            variant.assign(word);
        } else if(word != "normal") {
            auto slash = word.find('/');
            size.assign(word.substr(0, slash));
            if(slash != std::string_view::npos && slash + 1 < word.length()) { // 12px/1.5
                lineHeight.assign(word.substr(slash + 1));
            } else if(slash != std::string_view::npos || (skipOptionalSpaces(input) && skipDelimiter(input, '/'))) { // 12px / 1.5
                skipOptionalSpaces(input);
                lineHeight.clear();
                while(!input.empty() && !IS_WS(input.front())) {
                    lineHeight.push_back(input.front());
                    input.remove_prefix(1);
                }
            }

            break;
        }
    }

    stripLeadingAndTrailingSpaces(input);
    if(size.empty() || input.empty())
        return false;
    element->setAttribute(specificity, PropertyID::Font_Style, style);
    element->setAttribute(specificity, PropertyID::Font_Variant, variant);
    element->setAttribute(specificity, PropertyID::Font_Feature_Settings, "normal");
    element->setAttribute(specificity, PropertyID::Font_Kerning, "auto");
    element->setAttribute(specificity, PropertyID::Font_Weight, weight);
    element->setAttribute(specificity, PropertyID::Font_Size, size);
    element->setAttribute(specificity, PropertyID::Line_Height, lineHeight);
    element->setAttribute(specificity, PropertyID::Font_Family, std::string(input));
    return true;
}

// Sets the properties of the animations, which are lists with an item for each one.
static bool setAnimation(SVGElement* element, int specificity, std::string_view input)
{
    static const struct {
        std::string_view words;
        PropertyID id;
    } keywords[] = {
        {" linear ease ease-in ease-out ease-in-out step-start step-end ", PropertyID::Animation_Timing_Function},
        {" infinite ", PropertyID::Animation_Iteration_Count},
        {" normal reverse alternate alternate-reverse ", PropertyID::Animation_Direction},
        {" none forwards backwards both ", PropertyID::Animation_Fill_Mode},
        {" running paused ", PropertyID::Animation_Play_State}
    };

    std::map<PropertyID, std::string> lists;
    for(auto item : splitCss(input, ',')) {
        std::map<PropertyID, std::string> values = {
            {PropertyID::Animation_Delay, "0s"},
            {PropertyID::Animation_Direction, "normal"},
            {PropertyID::Animation_Duration, "0s"},
            {PropertyID::Animation_Fill_Mode, "none"},
            {PropertyID::Animation_Iteration_Count, "1"},
            {PropertyID::Animation_Name, "none"},
            {PropertyID::Animation_Play_State, "running"},
            {PropertyID::Animation_Timing_Function, "ease"}
        };

        auto hasDuration = false;
        for(auto word : splitCss(item)) {
            auto id = PropertyID::Animation_Name;
            const auto isNumber = IS_NUM(word.front()) || word.front() == '.' || word.front() == '-' || word.front() == '+';
            if(isNumber && word.back() == 's') {
                id = hasDuration ? PropertyID::Animation_Delay : PropertyID::Animation_Duration;
                hasDuration = true;
            } else if(isNumber && word.compare(0, 2, "--") != 0 && !(word.length() > 1 && IS_ALPHA(word[1]))) {
                id = PropertyID::Animation_Iteration_Count;
            } else if(word.back() == ')') {
                id = PropertyID::Animation_Timing_Function;
            } else {
                for(const auto& keyword : keywords) {
                    if(keyword.words.find(" " + std::string(word) + " ") != std::string_view::npos) {
                        id = keyword.id;
                    }
                }
            }

            values[id].assign(word);
        }

        for(const auto& [id, value] : values) {
            auto& list = lists[id];
            list += list.empty() ? value : "," + value;
        }
    }

    for(const auto& [id, list] : lists)
        element->setAttribute(specificity, id, list);
    return true;
}

PropertyID geometryProperty(const SVGElement* element, PropertyID id, std::string& value)
{
    const auto isBox = element->id() == ElementID::Rect || element->id() == ElementID::Image || element->id() == ElementID::ForeignObject || (element->id() == ElementID::Svg && !element->isRootElement());
    switch(id) {
    case PropertyID::Css_Width:
        return isBox ? PropertyID::Width : id;
    case PropertyID::Css_Height:
        return isBox ? PropertyID::Height : id;
    case PropertyID::X:
    case PropertyID::Y:
        return isBox || element->id() == ElementID::Use ? id : PropertyID::Unknown;
    case PropertyID::Cx:
    case PropertyID::Cy:
        return element->id() == ElementID::Circle || element->id() == ElementID::Ellipse ? id : PropertyID::Unknown;
    case PropertyID::R:
        return element->id() == ElementID::Circle ? id : PropertyID::Unknown;
    case PropertyID::Rx:
    case PropertyID::Ry:
        return element->id() == ElementID::Rect || element->id() == ElementID::Ellipse ? id : PropertyID::Unknown;
    case PropertyID::D: {
        if(element->id() != ElementID::Path)
            return PropertyID::Unknown;
        const auto start = value.find_first_of("\"'"); // path("…")
        const auto end = value.find_last_of("\"'");
        value = start < end && end != std::string::npos ? value.substr(start + 1, end - start - 1) : std::string();
        return id;
    }
    default:
        return id;
    }
}

bool SVGElement::setStyle(int specificity, PropertyID id, std::string value)
{
    const auto hasMath = id != PropertyID::Font_Family && id != PropertyID::D && value.find('(') != std::string::npos && !isPending(value);
    if(hasMath)
        simplifyMath(value);
    id = geometryProperty(this, id, value);
    return id != PropertyID::Unknown && setAttribute(specificity, id, value);
}

void SVGElement::replaceAttribute(PropertyID id, const std::string& value, bool isPresent)
{
    m_attributes.remove_if([id](const auto& attribute) { return attribute.id() == id; });
    parseAttribute(id, value);
    if(isPresent) {
        m_attributes.emplace_front(0x100, id, value);
    }
}

bool SVGElement::setAttribute(int specificity, PropertyID id, const std::string& value)
{
    if(isPending(value)) {
        m_attributes.remove_if([&](const auto& attribute) { return attribute.id() == id && attribute.specificity() <= specificity; });
        if(hasAttribute(id))
            return false;
        m_attributes.emplace_front(specificity, id, value);
        return true;
    }

    if(id == PropertyID::Animation)
        return setAnimation(this, specificity, value);
    if(id == PropertyID::Font)
        return setFont(this, specificity, value);
    if(id == PropertyID::Margin)
        return setSides(this, specificity, value, {PropertyID::Margin_Top, PropertyID::Margin_Right, PropertyID::Margin_Bottom, PropertyID::Margin_Left});
    if(id == PropertyID::Padding)
        return setSides(this, specificity, value, {PropertyID::Padding_Top, PropertyID::Padding_Right, PropertyID::Padding_Bottom, PropertyID::Padding_Left});
    if(id == PropertyID::Border) {
        for(auto side : {PropertyID::Border_Top, PropertyID::Border_Right, PropertyID::Border_Bottom, PropertyID::Border_Left})
            setAttribute(specificity, side, value);
        return true;
    }

    if(id == PropertyID::Inset)
        return setSides(this, specificity, value, {PropertyID::Css_Top, PropertyID::Css_Right, PropertyID::Css_Bottom, PropertyID::Css_Left});
    if(id == PropertyID::Background_Color && value.find("-gradient(") != std::string::npos)
        return setAttribute(specificity, PropertyID::Background_Image, value);
    if(id == PropertyID::Gap)
        return setPair(this, specificity, value, ' ', PropertyID::Row_Gap, PropertyID::Column_Gap);
    if(id == PropertyID::Marker) {
        setAttribute(specificity, PropertyID::Marker_Start, value);
        setAttribute(specificity, PropertyID::Marker_Mid, value);
        return setAttribute(specificity, PropertyID::Marker_End, value);
    }

    for(auto& attribute : m_attributes) {
        if(id == attribute.id()) {
            if(specificity < attribute.specificity())
                return false;
            parseAttribute(id, value);
            attribute = Attribute(specificity, id, value);
            return true;
        }
    }

    parseAttribute(id, value);
    m_attributes.emplace_front(specificity, id, value);
    return true;
}

void SVGElement::setAttributes(const AttributeList& attributes)
{
    for(const auto& attribute : attributes) {
        setAttribute(attribute);
    }
}

bool SVGElement::setAttribute(const Attribute& attribute)
{
    return setAttribute(attribute.specificity(), attribute.id(), attribute.value());
}

void SVGElement::parseAttribute(PropertyID id, const std::string& value)
{
    rootElement()->setNeedsLayout();
    if(auto property = getProperty(id)) {
        property->parse(value);
    }
}

SVGElement* SVGElement::previousElement() const
{
    auto parent = parentElement();
    if(parent == nullptr)
        return nullptr;
    const auto& children = parent->children();
    auto it = children.begin();
    auto end = children.end();
    SVGElement* element = nullptr;
    for(; it != end; ++it) {
        SVGNode* node = &**it;
        if(node->isTextNode())
            continue;
        if(node == this)
            return element;
        element = static_cast<SVGElement*>(node);
    }

    return nullptr;
}

SVGElement* SVGElement::nextElement() const
{
    auto parent = parentElement();
    if(parent == nullptr)
        return nullptr;
    const auto& children = parent->children();
    auto it = children.rbegin();
    auto end = children.rend();
    SVGElement* element = nullptr;
    for(; it != end; ++it) {
        SVGNode* node = &**it;
        if(node->isTextNode())
            continue;
        if(node == this)
            return element;
        element = static_cast<SVGElement*>(node);
    }

    return nullptr;
}

SVGNode* SVGElement::addChild(std::unique_ptr<SVGNode> child)
{
    child->setParentElement(this);
    m_children.push_back(std::move(child));
    return &*m_children.back();
}

SVGNode* SVGElement::insertChild(std::unique_ptr<SVGNode> child, const SVGNode* next)
{
    child->setParentElement(this);
    const auto place = std::find_if(m_children.begin(), m_children.end(), [&](const auto& other) { return next == nullptr || other.get() == next; });
    return m_children.insert(place, std::move(child))->get();
}

std::unique_ptr<SVGNode> SVGElement::replaceChild(const SVGNode* child, std::unique_ptr<SVGNode> other)
{
    const auto place = std::find_if(m_children.begin(), m_children.end(), [&](const auto& item) { return item.get() == child; });
    assert(place != m_children.end());
    other->setParentElement(this);
    return std::exchange(*place, std::move(other));
}

void SVGElement::removeChild(const SVGNode* child)
{
    m_children.remove_if([&](const auto& other) { return other.get() == child; });
}

const std::string* SVGElement::findOtherAttribute(std::string_view name) const
{
    for(const auto& [key, value] : m_otherAttributes) {
        if(key == name) {
            return &value;
        }
    }

    return nullptr;
}

SVGNode* SVGElement::firstChild() const
{
    if(m_children.empty())
        return nullptr;
    return &*m_children.front();
}

SVGNode* SVGElement::lastChild() const
{
    if(m_children.empty())
        return nullptr;
    return &*m_children.back();
}

static bool containsWord(const std::string_view& input, const std::string_view& word)
{
    return input.find(word) != std::string_view::npos;
}

Path SVGElement::clipShape(FillRule& fillRule) const
{
    Path path;
    fillRule = FillRule::NonZero;
    std::string_view input(m_clip_shape);
    // The box can go before or after the function.
    auto box = strokeBoundingBox();
    if(isGeometryElement()) {
        // Without the space for the corners and markers that the other one leaves.
        const auto geometry = static_cast<const SVGGeometryElement*>(this);
        box = fillBoundingBox();
        if(geometry->stroke().isRenderable()) {
            box.inflate(geometry->strokeData().lineWidth() / 2.f);
        }
    }

    if(containsWord(input, "fill-box") || containsWord(input, "content-box") || containsWord(input, "padding-box")) {
        box = fillBoundingBox();
    } else if(containsWord(input, "view-box")) {
        auto size = currentViewportSize();
        box = Rect(0.f, 0.f, size.w, size.h);
    }

    const auto open = input.find('(');
    const auto close = input.rfind(')');
    if(open == std::string_view::npos || close == std::string_view::npos || close < open)
        return path;
    auto name = input.substr(0, open);
    if(auto space = name.find_last_of(" \t\r\n"); space != std::string_view::npos)
        name.remove_prefix(space + 1);
    input = input.substr(open + 1, close - open - 1);
    if(name == "path") {
        if(auto comma = input.find(','); comma != std::string_view::npos && comma < input.find_first_of("'\"")) {
            fillRule = containsWord(input.substr(0, comma), "evenodd") ? FillRule::EvenOdd : FillRule::NonZero;
            input.remove_prefix(comma + 1);
        }

        stripLeadingAndTrailingSpaces(input);
        if(input.length() < 2)
            return path;
        Path shape;
        shape.parse(input.data() + 1, input.length() - 2);
        path.addPath(shape, Transform::translated(box.x, box.y));
        return path;
    }

    std::vector<std::string_view> words;
    while(skipSeparators(input)) {
        size_t count = 0;
        while(count < input.length() && input[count] != ',' && !IS_WS(input[count]))
            ++count;
        words.push_back(input.substr(0, count));
        input.remove_prefix(count);
    }

    LengthContext lengthContext(this);
    auto lengthOf = [&](std::string_view word, float extent) {
        Length length;
        if(word == "left" || word == "top" || !length.parse(word, LengthNegativeMode::Allow))
            return word == "center" ? extent / 2.f : word == "right" || word == "bottom" ? extent : 0.f;
        if(length.units() == LengthUnits::Percent)
            return length.value() * extent / 100.f;
        return lengthContext.valueForLength(length, LengthDirection::Diagonal);
    };

    if(name == "circle" || name == "ellipse") {
        auto at = std::find(words.begin(), words.end(), "at");
        std::vector<std::string_view> center(at == words.end() ? at : at + 1, words.end());
        words.erase(at, words.end());
        center.resize(2, "center");
        if(center[0] == "top" || center[0] == "bottom" || center[1] == "left" || center[1] == "right")
            std::swap(center[0], center[1]);
        const auto cx = lengthOf(center[0], box.w);
        const auto cy = lengthOf(center[1], box.h);
        auto radius = [&](size_t index, float extent, float nearest, float farthest) {
            if(index >= words.size() || words[index] == "closest-side")
                return nearest;
            return words[index] == "farthest-side" ? farthest : lengthOf(words[index], extent);
        };

        const auto nearX = std::min(std::fabs(cx), std::fabs(box.w - cx)), farX = std::max(std::fabs(cx), std::fabs(box.w - cx));
        const auto nearY = std::min(std::fabs(cy), std::fabs(box.h - cy)), farY = std::max(std::fabs(cy), std::fabs(box.h - cy));
        if(name == "circle") {
            const auto r = radius(0, std::sqrt((box.w * box.w + box.h * box.h) / 2.f), std::min(nearX, nearY), std::max(farX, farY));
            path.addEllipse(box.x + cx, box.y + cy, r, r);
        } else {
            path.addEllipse(box.x + cx, box.y + cy, radius(0, box.w, nearX, farX), radius(1, box.h, nearY, farY));
        }
    } else if(name == "inset") {
        auto round = std::find(words.begin(), words.end(), "round");
        const auto radius = round == words.end() || round + 1 == words.end() ? 0.f : lengthOf(*(round + 1), box.w);
        words.erase(round, words.end());
        if(words.empty())
            return path;
        // As the margins: the top, the right, the bottom and the left.
        const auto top = words[0];
        const auto right = words.size() > 1 ? words[1] : top;
        const auto bottom = words.size() > 2 ? words[2] : top;
        const auto left = words.size() > 3 ? words[3] : right;
        const auto x = lengthOf(left, box.w);
        const auto y = lengthOf(top, box.h);
        const auto w = std::max(0.f, box.w - x - lengthOf(right, box.w));
        const auto h = std::max(0.f, box.h - y - lengthOf(bottom, box.h));
        path.addRoundRect(box.x + x, box.y + y, w, h, std::min(radius, w / 2.f), std::min(radius, h / 2.f));
    } else if(name == "polygon") {
        if(!words.empty() && (words[0] == "evenodd" || words[0] == "nonzero")) {
            fillRule = words[0] == "evenodd" ? FillRule::EvenOdd : FillRule::NonZero;
            words.erase(words.begin());
        }

        for(size_t i = 0; i + 1 < words.size(); i += 2) {
            const auto x = box.x + lengthOf(words[i], box.w);
            const auto y = box.y + lengthOf(words[i + 1], box.h);
            i == 0 ? path.moveTo(x, y) : path.lineTo(x, y);
        }

        if(!path.isNull()) {
            path.close();
        }
    }

    return path;
}

Rect SVGElement::fillBoundingBox() const
{
    auto fillBoundingBox = Rect::Invalid;
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child); element && !element->isHiddenElement()) {
            const auto box = element->fillBoundingBox();
            if(box.x != 0.f || box.y != 0.f || box.w != 0.f || box.h != 0.f) { // the one of an empty group is nowhere
                fillBoundingBox.unite(element->localTransform().mapRect(box));
            }
        }
    }

    if(!fillBoundingBox.isValid())
        fillBoundingBox = Rect::Empty;
    return fillBoundingBox;
}

Rect SVGElement::strokeBoundingBox() const
{
    auto strokeBoundingBox = Rect::Invalid;
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child); element && !element->isHiddenElement()) {
            const auto box = element->filteredBoundingBox();
            if(box.x != 0.f || box.y != 0.f || box.w != 0.f || box.h != 0.f) { // the one of an empty group is nowhere
                strokeBoundingBox.unite(element->localTransform().mapRect(box));
            }
        }
    }

    if(!strokeBoundingBox.isValid())
        strokeBoundingBox = Rect::Empty;
    return strokeBoundingBox;
}

Rect SVGElement::filteredBoundingBox() const
{
    auto region = strokeBoundingBox();
    for(auto filter : m_filters)
        region = filter->filterRegion(this, region);
    return region;
}

Rect SVGElement::paintBoundingBox() const
{
    if(m_paintBoundingBox.isValid())
        return m_paintBoundingBox;
    m_paintBoundingBox = Rect::Empty;
    m_paintBoundingBox = filteredBoundingBox();
    assert(m_paintBoundingBox.isValid());
    if(m_clipper) m_paintBoundingBox.intersect(m_clipper->clipBoundingBox(this));
    if(m_masker) m_paintBoundingBox.intersect(m_masker->maskBoundingBox(this));
    return m_paintBoundingBox;
}

SVGMarkerElement* SVGElement::getMarker(const std::string_view& id) const
{
    auto element = rootElement()->getElementById(id);
    if(element && element->id() == ElementID::Marker)
        return static_cast<SVGMarkerElement*>(element);
    return nullptr;
}

SVGClipPathElement* SVGElement::getClipper(const std::string_view& id) const
{
    auto element = rootElement()->getElementById(id);
    if(element && element->id() == ElementID::ClipPath)
        return static_cast<SVGClipPathElement*>(element);
    return nullptr;
}

SVGMaskElement* SVGElement::getMasker(const std::string_view& id) const
{
    auto element = rootElement()->getElementById(id);
    if(element && element->id() == ElementID::Mask)
        return static_cast<SVGMaskElement*>(element);
    return nullptr;
}

SVGFilterElement* SVGElement::getFilter(const std::string_view& id) const
{
    auto element = rootElement()->getElementById(id);
    if(element && element->id() == ElementID::Filter)
        return static_cast<SVGFilterElement*>(element);
    return nullptr;
}

SVGPaintElement* SVGElement::getPainter(const std::string_view& id) const
{
    auto element = rootElement()->getElementById(id);
    if(element && element->isPaintElement())
        return static_cast<SVGPaintElement*>(element);
    return nullptr;
}

SVGElement* SVGElement::elementFromPoint(float x, float y)
{
    auto it = m_children.rbegin();
    auto end = m_children.rend();
    for(; it != end; ++it) {
        auto child = toSVGElement(*it);
        if(child && !child->isHiddenElement()) {
            if(auto element = child->elementFromPoint(x, y)) {
                return element;
            }
        }
    }

    if(isPointableElement()) {
        auto transform = localTransform();
        for(auto parent = parentElement(); parent; parent = parent->parentElement())
            transform.postMultiply(parent->localTransform());
        auto bbox = transform.mapRect(paintBoundingBox());
        if(bbox.contains(x, y)) {
            return this;
        }
    }

    return nullptr;
}

void SVGElement::addProperty(SVGProperty& value)
{
    m_properties.push_front(&value);
}

SVGProperty* SVGElement::getProperty(PropertyID id) const
{
    for(auto property : m_properties) {
        if(id == property->id()) {
            return property;
        }
    }

    return nullptr;
}

Font SVGElement::font() const
{
    std::function<Font(const SVGElement*, const SVGLayoutState&)> resolve;
    std::vector<const SVGElement*> elements;
    for(auto element = this; element; element = element->parentElement())
        elements.push_back(element);
    resolve = [&](const SVGElement* element, const SVGLayoutState& parent) {
        SVGLayoutState state(parent, element);
        elements.pop_back();
        return elements.empty() ? state.font() : resolve(elements.back(), state);
    };

    return resolve(elements.back(), SVGLayoutState());
}

Size SVGElement::currentViewportSize() const
{
    // The percentages of the <svg> elements around are multiplied until something gives a size.
    std::optional<float> width;
    std::optional<float> height;
    auto widthScale = 1.f;
    auto heightScale = 1.f;
    auto finish = [&](const Size& size) { return Size(width.value_or(size.w * widthScale), height.value_or(size.h * heightScale)); };
    for(auto element = this;; element = element->parentElement()) {
        const auto parent = element->parentElement();
        if(parent == nullptr) {
            const auto& viewBox = static_cast<const SVGSVGElement*>(element)->viewBox();
            return finish(viewBox.value().isValid() ? viewBox.value().size() : Size(300, 150));
        }

        if(parent->id() != ElementID::Svg)
            continue;
        const auto svg = static_cast<const SVGSVGElement*>(parent);
        if(svg->viewBox().value().isValid())
            return finish(svg->viewBox().value().size());
        LengthContext lengthContext(svg);
        auto resolve = [&](const SVGLength& length, std::optional<float>& value, float& scale) {
            if(value)
                return;
            if(length.value().units() == LengthUnits::Percent) {
                scale *= length.value().value() / 100.f;
            } else {
                value = lengthContext.valueForLength(length) * scale;
            }
        };

        resolve(svg->width(), width, widthScale);
        resolve(svg->height(), height, heightScale);
        if(width && height) {
            return Size(*width, *height);
        }
    }
}

void SVGElement::cloneChildren(SVGElement* parentElement) const
{
    for(const auto& child : m_children) {
        parentElement->addChild(child->clone(true));
    }
}

std::unique_ptr<SVGNode> SVGElement::clone(bool deep) const
{
    auto element = SVGElement::create(document(), m_id);
    element->setAttributes(m_attributes);
    element->m_name = m_name;
    element->m_otherAttributes = m_otherAttributes;
    if(document()->animations())
        document()->animations()->addClone(this, element.get());
    if(deep && m_id != ElementID::Use) // the copy makes its own shadow tree when it is built
        cloneChildren(element.get());
    return element;
}

// Languages of the user, the preferred one first.
static const std::vector<std::string>& preferredLanguages()
{
    static const std::vector<std::string> languages = [] {
        std::vector<std::string> result;
#ifdef _WIN32
        ULONG count = 0, length = 0;
        if(GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length) && length > 0) {
            std::vector<wchar_t> buffer(length);
            if(GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, buffer.data(), &length)) {
                for(auto name = buffer.data(); *name; name += wcslen(name) + 1) {
                    result.emplace_back(name, name + wcslen(name));
                }
            }
        }
#endif
        if(result.empty())
            result.emplace_back("en");
        return result;
    }();

    return languages;
}

static bool matchesLanguage(std::string_view input)
{
    while(skipSeparators(input)) {
        size_t count = 0;
        while(count < input.length() && input[count] != ',' && !IS_WS(input[count]))
            ++count;
        auto value = input.substr(0, count);
        input.remove_prefix(count);
        for(std::string_view language : preferredLanguages()) {
            auto length = std::min(value.length(), language.length());
            auto sameCase = [](char a, char b) { return (a | 0x20) == (b | 0x20); };
            if(length > 0 && std::equal(value.begin(), value.begin() + length, language.begin(), sameCase)
                && (value.length() == length || value[length] == '-') && (language.length() == length || language[length] == '-')) {
                return true;
            }
        }
    }

    return false;
}

static bool passesConditions(const SVGElement* element)
{
    if(auto attribute = element->findAttribute(PropertyID::SystemLanguage); attribute && !matchesLanguage(attribute->value()))
        return false;
    return !element->hasAttribute(PropertyID::RequiredExtensions) || element->getAttribute(PropertyID::RequiredExtensions).empty();
}

constexpr int kConditionSpecificity = 0x100000;

void SVGGElement::build()
{
    if(id() == ElementID::Switch) {
        // Only the first child that meets its conditions is drawn. The rest stay, because something can refer to them.
        auto found = false;
        for(const auto& child : children()) {
            auto element = toSVGElement(child);
            if(element == nullptr)
                continue;
            if(found || !passesConditions(element)) {
                element->setAttribute(kConditionSpecificity, PropertyID::Display, "none");
            } else {
                found = true;
            }
        }
    }

    SVGGraphicsElement::build();
}

void SVGElement::build()
{
    if(!isRootElement() && !passesConditions(this))
        setAttribute(kConditionSpecificity, PropertyID::Display, "none");
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child)) {
            element->build();
        }
    }
}

void SVGElement::layoutElement(const SVGLayoutState& state)
{
    m_paintBoundingBox = Rect::Invalid;
    m_clipper = getClipper(state.clip_path());
    m_clip_shape = state.clip_shape();
    m_mask_image = state.mask_image();
    m_masker = getMasker(state.mask());
    m_mask_mode = state.mask_mode();
    m_blend_mode = state.blend_mode();
    m_isolated = state.isolated();
    m_opacity = state.opacity();

    m_font_size = state.font_size();
    m_line_height = state.line_height();
    m_display = state.display();
    m_overflow = state.overflow();
    m_visibility = state.visibility();
    m_pointer_events = state.pointer_events();

    m_filters.clear();
    if(const auto filter = getFilter(state.filter()))
        m_filters.push_back(filter);
    if(state.filter_functions().empty() && m_filter_functions.empty())
        return;
    const auto isNew = m_filter_functions != state.filter_functions();
    if(isNew) {
        m_filter_functions = state.filter_functions();
        m_function_filters.clear();
    }

    // The functions that follow each other make a single filter.
    size_t index = 0;
    std::string functions;
    auto addFunctions = [&]() {
        if(functions.empty())
            return true;
        if(isNew)
            m_function_filters.push_back(SVGFilterElement::createFromFunctions(this, functions));
        functions.clear();
        const auto& filter = m_function_filters[index++];
        if(filter == nullptr)
            return false;
        SVGLayoutState parentState(state);
        filter->layout(parentState);
        m_filters.push_back(static_cast<const SVGFilterElement*>(filter.get()));
        return true;
    };

    auto isValid = true;
    for(auto part : splitCss(m_filter_functions)) {
        if(part.substr(0, 4) == "url(") {
            isValid &= addFunctions();
            if(const auto start = part.find('#'); start != std::string_view::npos && isValid) {
                const auto id = part.substr(start + 1);
                if(const auto filter = getFilter(id.substr(0, id.find_first_of("'\")")))) {
                    m_filters.push_back(filter);
                }
            }
        } else if(isValid) {
            functions += (functions.empty() ? "" : " ") + std::string(part);
        }
    }

    if(!isValid || !addFunctions()) {
        m_filters.clear();
    }
}

void SVGElement::layoutChildren(SVGLayoutState& state)
{
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child)) {
            element->layout(state);
        }
    }
}

void SVGElement::layout(SVGLayoutState& state)
{
    SVGLayoutState newState(state, this);
    layoutElement(newState);
    layoutChildren(newState);
}

void SVGElement::renderChildren(SVGRenderState& state) const
{
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child)) {
            element->render(state);
        }
    }
}

void SVGElement::render(SVGRenderState& state) const
{
}

bool SVGElement::isHiddenElement() const
{
    if(isDisplayNone())
        return true;
    switch(m_id) {
    case ElementID::Defs:
    case ElementID::Symbol:
    case ElementID::Marker:
    case ElementID::ClipPath:
    case ElementID::Mask:
    case ElementID::LinearGradient:
    case ElementID::RadialGradient:
    case ElementID::Pattern:
    case ElementID::Stop:
    case ElementID::Filter:
        return true;
    default:
        return false;
    }
}

bool SVGElement::isPointableElement() const
{
    if(m_pointer_events != PointerEvents::None
        && m_visibility != Visibility::Hidden
        && m_display != Display::None
        && m_opacity != 0.f) {
        switch(m_id) {
        case ElementID::Line:
        case ElementID::Rect:
        case ElementID::Ellipse:
        case ElementID::Circle:
        case ElementID::Polyline:
        case ElementID::Polygon:
        case ElementID::Path:
        case ElementID::Text:
        case ElementID::Image:
            return true;
        default:
            break;
        }
    }

    return false;
}

SVGStyleElement::SVGStyleElement(Document* document)
    : SVGElement(document, ElementID::Style)
{
}

SVGFitToViewBox::SVGFitToViewBox(SVGElement* element)
    : m_viewBox(PropertyID::ViewBox)
    , m_preserveAspectRatio(PropertyID::PreserveAspectRatio)
{
    element->addProperty(m_viewBox);
    element->addProperty(m_preserveAspectRatio);
}

Transform SVGFitToViewBox::viewBoxToViewTransform(const Size& viewportSize) const
{
    const auto& viewBoxRect = m_viewBox.value();
    if(viewBoxRect.isEmpty() || viewportSize.isEmpty())
        return Transform::Identity;
    return m_preserveAspectRatio.getTransform(viewBoxRect, viewportSize);
}

Rect SVGFitToViewBox::getClipRect(const Size& viewportSize) const
{
    const auto& viewBoxRect = m_viewBox.value();
    if(viewBoxRect.isEmpty() || viewportSize.isEmpty())
        return Rect(0, 0, viewportSize.w, viewportSize.h);
    return m_preserveAspectRatio.getClipRect(viewBoxRect, viewportSize);
}

SVGURIReference::SVGURIReference(SVGElement* element)
    : m_href(PropertyID::Href)
{
    element->addProperty(m_href);
}

SVGElement* SVGURIReference::getTargetElement(const Document* document) const
{
    std::string_view value(m_href.value());
    if(value.empty() || value.front() != '#')
        return nullptr;
    return document->rootElement()->getElementById(value.substr(1));
}

bool SVGPaintServer::applyPaint(SVGRenderState& state) const
{
    if(!isRenderable())
        return false;
    if(m_context != Context::None) {
        const SVGRenderState* current = &state;
        const SVGPaintServer* paint = nullptr;
        do {
            current = current->parent();
            if(current == nullptr || current->element() == nullptr)
                return false;
            if(current->element()->id() == ElementID::Marker) {
                current = current->parent();
                if(current == nullptr || current->element() == nullptr || !current->element()->isGeometryElement())
                    return false;
                const auto element = static_cast<const SVGGeometryElement*>(current->element());
                paint = m_context == Context::Fill ? &element->fill() : &element->stroke();
            } else if(current->element()->id() == ElementID::Use) {
                const auto element = static_cast<const SVGUseElement*>(current->element());
                paint = m_context == Context::Fill ? &element->fill() : &element->stroke();
            }
        } while(paint == nullptr);

        // Its gradient or its pattern is placed as in that element.
        SVGRenderState paintState(*current, state);
        return paint->applyPaint(paintState);
    }

    if(m_element && m_element->applyPaint(state, m_opacity))
        return true;
    if(m_color.alpha() == 0)
        return false;
    state->setColor(m_color.colorWithAlpha(m_opacity));
    return true;
}

SVGGraphicsElement::SVGGraphicsElement(Document* document, ElementID id)
    : SVGElement(document, id)
    , m_transform(PropertyID::Transform)
{
    addProperty(m_transform);
}

void SVGGraphicsElement::layoutElement(const SVGLayoutState& state)
{
    SVGElement::layoutElement(state);
    m_hasStyleTransform = hasAttribute(PropertyID::Css_Rotate) || hasAttribute(PropertyID::Css_Scale) || hasAttribute(PropertyID::Css_Translate);
    if(const auto transform = findAttribute(PropertyID::Transform); transform && transform->specificity() >= 0x10 && !m_hasStyleTransform) {
        // Most of them do not depend on anything.
        for(auto text : {"%", "em", "vw", "vh", "vm", "ex", "ch", "calc(", "min(", "max(", "clamp(", "3d", "rotateX", "rotateY", "perspective"}) {
            m_hasStyleTransform |= transform->value().find(text) != std::string::npos;
        }
    }

    m_hasTransformOrigin = m_hasStyleTransform || hasAttribute(PropertyID::Transform_Origin) || hasAttribute(PropertyID::Transform_Box);
    m_motion.reset();
    m_isOffset = false;
    if(const auto& motion = getAttribute(PropertyID::Motion); !motion.empty()) {
        m_motion.emplace();
        m_motion->parse(motion.data(), motion.length());
    } else if(const auto& offset = getAttribute(PropertyID::Offset_Path); offset.compare(0, 5, "path(") == 0) {
        const auto start = offset.find_first_of("\"'") + 1;
        const auto end = offset.find_last_of("\"'");
        Path path;
        if(start == 0 || end <= start || !path.parse(offset.data() + start, end - start))
            return;
        PathMeasure measure(path);
        Length distance;
        distance.parse(getAttribute(PropertyID::Offset_Distance), LengthNegativeMode::Allow);
        auto position = distance.units() == LengthUnits::Percent ? distance.value() * measure.length() / 100.f : LengthContext(this).valueForLength(distance, LengthDirection::Diagonal);
        Point point;
        auto angle = 0.f;
        measure.pointAt(std::clamp(position, 0.f, measure.length()), point, angle);
        // auto, reverse, an angle, or one of them and an angle.
        std::string_view rotate(getAttribute(PropertyID::Offset_Rotate));
        auto turn = 0.f;
        auto follows = rotate.empty();
        for(auto word : splitCss(rotate)) {
            follows |= word == "auto" || word == "reverse";
            if(word == "reverse")
                turn += 180.f;
            else
                parseNumber(word, turn);
        }

        m_motion = Transform::translated(point.x, point.y);
        m_motion->rotate(turn + (follows ? angle * 57.29578f : 0.f));
        m_isOffset = true;
    }
}

Transform SVGGraphicsElement::localTransform() const
{
    if(!m_hasTransformOrigin)
        return m_motion ? *m_motion * m_transform.value() : m_transform.value();
    std::string_view origin(getAttribute(PropertyID::Transform_Origin));
    std::string_view boxName(getAttribute(PropertyID::Transform_Box));
    if(boxName == "fill-box" || boxName == "content-box" || boxName == "stroke-box" || boxName == "border-box") {
        return transformAround(boxName == "stroke-box" || boxName == "border-box" ? strokeBoundingBox() : fillBoundingBox(), origin);
    }

    auto size = currentViewportSize();
    return transformAround(Rect(0.f, 0.f, size.w, size.h), origin);
}

Transform SVGElement::transformInBox(const Rect& box) const
{
    LengthContext lengthContext(this);
    auto lengthOf = [&](std::string_view word, float extent) {
        Length length;
        if(!length.parse(word, LengthNegativeMode::Allow))
            return 0.f;
        return length.resolve([&](const Length& part) { return part.units() == LengthUnits::Percent ? part.value() * extent / 100.f : lengthContext.valueForLength(part, LengthDirection::Diagonal); });
    };

    auto numberOf = [](std::string_view word) {
        auto number = 0.f;
        parseNumber(word, number);
        return word == "%" ? number / 100.f : number;
    };

    auto angleOf = [](std::string_view word) {
        SVGAngle angle(PropertyID::Unknown);
        angle.parse(word);
        return angle.value();
    };

    Transform transform;
    if(const auto words = splitCss(getAttribute(PropertyID::Css_Translate)); !words.empty() && words[0] != "none")
        transform.translate(lengthOf(words[0], box.w), words.size() > 1 ? lengthOf(words[1], box.h) : 0.f);
    if(const auto words = splitCss(getAttribute(PropertyID::Css_Rotate)); !words.empty() && words[0] != "none")
        transform.rotate(angleOf(words.back()));
    if(const auto words = splitCss(getAttribute(PropertyID::Css_Scale)); !words.empty() && words[0] != "none")
        transform.scale(numberOf(words[0]), numberOf(words[words.size() > 1 ? 1 : 0]));
    std::string_view input(getAttribute(PropertyID::Transform));
    while(skipSeparators(input)) {
        const auto open = input.find('(');
        const auto close = open == std::string_view::npos ? open : closingParenthesis(input, open);
        if(close == std::string_view::npos)
            break;
        auto name = input.substr(0, open);
        stripLeadingAndTrailingSpaces(name);
        const auto text = input.substr(open + 1, close - open - 1);
        input.remove_prefix(close + 1);
        auto arguments = splitCss(text, ',');
        if(arguments.size() == 1)
            arguments = splitCss(text);
        if(arguments.empty())
            return Transform::Identity;
        const auto first = arguments[0];
        const auto second = arguments.size() > 1 ? arguments[1] : std::string_view();
        constexpr float kRadians = PLUTOVG_PI / 180.f;
        if(name == "translate" || name == "translate3d")
            transform.translate(lengthOf(first, box.w), lengthOf(second, box.h));
        else if(name == "translateX")
            transform.translate(lengthOf(first, box.w), 0.f);
        else if(name == "translateY")
            transform.translate(0.f, lengthOf(first, box.h));
        else if(name == "scale" || name == "scale3d")
            transform.scale(numberOf(first), numberOf(second.empty() ? first : second));
        else if(name == "scaleX")
            transform.scale(numberOf(first), 1.f);
        else if(name == "scaleY")
            transform.scale(1.f, numberOf(first));
        else if(name == "rotate" && arguments.size() > 2)
            transform.multiply(Transform::rotated(angleOf(first), numberOf(second), numberOf(arguments[2])));
        else if(name == "rotate" || name == "rotateZ")
            transform.rotate(angleOf(first));
        else if(name == "rotateX") // without perspective it is only seen narrower
            transform.scale(1.f, std::cos(angleOf(first) * kRadians));
        else if(name == "rotateY")
            transform.scale(std::cos(angleOf(first) * kRadians), 1.f);
        else if(name == "skew" || name == "skewX")
            transform.multiply(Transform(1.f, name == "skew" && !second.empty() ? std::tan(angleOf(second) * kRadians) : 0.f, std::tan(angleOf(first) * kRadians), 1.f, 0.f, 0.f));
        else if(name == "skewY")
            transform.multiply(Transform(1.f, std::tan(angleOf(first) * kRadians), 0.f, 1.f, 0.f, 0.f));
        else if(name == "matrix" && arguments.size() == 6)
            transform.multiply(Transform(numberOf(first), numberOf(second), numberOf(arguments[2]), numberOf(arguments[3]), numberOf(arguments[4]), numberOf(arguments[5])));
        else if(name == "matrix3d" && arguments.size() == 16) {
            transform.multiply(Transform(numberOf(first), numberOf(second), numberOf(arguments[4]), numberOf(arguments[5]), numberOf(arguments[12]), numberOf(arguments[13])));
        }
    }

    return transform;
}

Point SVGElement::pointInBox(const Rect& box, std::string_view input) const
{
    // Up to two words: keywords, lengths or percentages. A keyword of the other axis swaps them.
    std::vector<std::string_view> words;
    while(skipSeparators(input) && words.size() < 2) {
        size_t count = 0;
        while(count < input.length() && input[count] != ',' && !IS_WS(input[count]))
            ++count;
        words.push_back(input.substr(0, count));
        input.remove_prefix(count);
    }

    auto isVertical = [](const std::string_view& word) { return word == "top" || word == "bottom"; };
    auto isHorizontal = [](const std::string_view& word) { return word == "left" || word == "right"; };
    if(words.size() == 1)
        words.push_back("center");
    if(words.size() == 2 && (isVertical(words[0]) || isHorizontal(words[1])))
        std::swap(words[0], words[1]);
    LengthContext lengthContext(this);
    auto offset = [&](const std::string_view& word, float extent) {
        if(word == "left" || word == "top")
            return 0.f;
        if(word == "center")
            return extent / 2.f;
        if(word == "right" || word == "bottom")
            return extent;
        Length length;
        if(!length.parse(word, LengthNegativeMode::Allow))
            return 0.f;
        if(length.units() == LengthUnits::Percent)
            return length.value() * extent / 100.f;
        return lengthContext.valueForLength(length, LengthDirection::Diagonal);
    };

    return Point(box.x + (words.empty() ? 0.f : offset(words[0], box.w)), box.y + (words.empty() ? 0.f : offset(words[1], box.h)));
}

Transform SVGGraphicsElement::transformAround(const Rect& box, std::string_view input) const
{
    const auto [x, y] = pointInBox(box, input);
    const auto transform = (m_isOffset ? Transform::Identity : Transform::translated(x, y)) * (m_hasStyleTransform ? transformInBox(box) : m_transform.value()) * Transform::translated(-x, -y);
    return m_motion ? *m_motion * transform : transform;
}

SVGPaintServer SVGGraphicsElement::getPaintServer(const Paint& paint, float opacity) const
{
    if(paint.id() == kContextFill)
        return SVGPaintServer(SVGPaintServer::Context::Fill, opacity);
    if(paint.id() == kContextStroke)
        return SVGPaintServer(SVGPaintServer::Context::Stroke, opacity);
    if(paint.isNone())
        return SVGPaintServer();
    if(auto element = getPainter(paint.id()))
        return SVGPaintServer(element, paint.color(), opacity);
    return SVGPaintServer(nullptr, paint.color(), opacity);
}

StrokeData SVGGraphicsElement::getStrokeData(const SVGLayoutState& state) const
{
    LengthContext lengthContext(this);
    StrokeData strokeData(lengthContext.valueForLength(state.stroke_width(), LengthDirection::Diagonal));
    strokeData.setMiterLimit(state.stroke_miterlimit());
    strokeData.setLineCap(state.stroke_linecap());
    strokeData.setLineJoin(state.stroke_linejoin());
    strokeData.setDashOffset(lengthContext.valueForLength(state.stroke_dashoffset(), LengthDirection::Diagonal));

    DashArray dashArray;
    for(const auto& dash : state.stroke_dasharray())
        dashArray.push_back(lengthContext.valueForLength(dash, LengthDirection::Diagonal));
    strokeData.setDashArray(std::move(dashArray));
    return strokeData;
}

SVGSVGElement::SVGSVGElement(Document* document)
    : SVGGraphicsElement(document, ElementID::Svg)
    , SVGFitToViewBox(this)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Forbid, 100.f, LengthUnits::Percent)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Forbid, 100.f, LengthUnits::Percent)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
}

Transform SVGSVGElement::localTransform() const
{
    LengthContext lengthContext(this);
    const Rect viewportRect = {
        lengthContext.valueForLength(m_x),
        lengthContext.valueForLength(m_y),
        lengthContext.valueForLength(m_width),
        lengthContext.valueForLength(m_height)
    };

    if(isRootElement()) {
        auto transform = viewBoxToViewTransform(viewportRect.size());
        if(!hasAttribute(PropertyID::Transform))
            return transform;
        std::string_view origin(getAttribute(PropertyID::Transform_Origin));
        return transformAround(Rect(0.f, 0.f, viewportRect.w, viewportRect.h), origin.empty() ? "center" : origin) * transform;
    }

    return SVGGraphicsElement::localTransform() * Transform::translated(viewportRect.x, viewportRect.y) * viewBoxToViewTransform(viewportRect.size());
}

void SVGSVGElement::setSize(const Size& size)
{
    m_width.parse(std::to_string(size.w));
    m_height.parse(std::to_string(size.h));
}

void SVGSVGElement::layoutElement(const SVGLayoutState& state)
{
    m_background_color = state.background_color();
    SVGGraphicsElement::layoutElement(state);
}

void SVGSVGElement::render(SVGRenderState& state) const
{
    if(isDisplayNone())
        return;
    LengthContext lengthContext(this);
    const Size viewportSize = {
        lengthContext.valueForLength(m_width),
        lengthContext.valueForLength(m_height)
    };

    if(viewportSize.isEmpty())
        return;
    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, localTransform());
    newState.beginGroup(blendInfo);
    if(isRootElement() && m_background_color.alpha() > 0) {
        Path path;
        path.addRect(newState->extents());
        newState->setColor(m_background_color);
        newState->fillPath(path, FillRule::NonZero, Transform::Identity);
    }

    if(isOverflowHidden())
        newState->clipRect(getClipRect(viewportSize), FillRule::NonZero, newState.currentTransform());
    renderChildren(newState);
    newState.endGroup(blendInfo);
}

SVGRootElement::SVGRootElement(Document* document)
    : SVGSVGElement(document)
{
}

SVGRootElement* SVGRootElement::layoutIfNeeded()
{
    if(needsLayout())
        forceLayout();
    return this;
}

SVGElement* SVGRootElement::getElementById(const std::string_view& id) const
{
    auto it = m_idCache.find(id);
    if(it == m_idCache.end())
        return nullptr;
    return it->second;
}

void SVGRootElement::addElementById(const std::string& id, SVGElement* element)
{
    m_idCache.emplace(id, element);
}

void SVGRootElement::layout(SVGLayoutState& state)
{
    SVGSVGElement::layout(state);

    LengthContext lengthContext(this);
    if(!width().isPercent()) {
        m_intrinsicWidth = lengthContext.valueForLength(width());
    } else {
        m_intrinsicWidth = 0.f;
    }

    if(!height().isPercent()) {
        m_intrinsicHeight = lengthContext.valueForLength(height());
    } else {
        m_intrinsicHeight = 0.f;
    }

    const auto& viewBoxRect = viewBox().value();
    if(!viewBoxRect.isEmpty() && (!m_intrinsicWidth || !m_intrinsicHeight)) {
        auto intrinsicRatio = viewBoxRect.w / viewBoxRect.h;
        if(!m_intrinsicWidth && m_intrinsicHeight)
            m_intrinsicWidth = m_intrinsicHeight * intrinsicRatio;
        else if(m_intrinsicWidth && !m_intrinsicHeight) {
            m_intrinsicHeight = m_intrinsicWidth / intrinsicRatio;
        }
    }

    if(viewBoxRect.isValid() && (!m_intrinsicWidth || !m_intrinsicHeight)) {
        m_intrinsicWidth = viewBoxRect.w;
        m_intrinsicHeight = viewBoxRect.h;
    }

    if(!m_intrinsicWidth || !m_intrinsicHeight) {
        auto boundingBox = paintBoundingBox();
        if(!m_intrinsicWidth)
            m_intrinsicWidth = boundingBox.right();
        if(!m_intrinsicHeight) {
            m_intrinsicHeight = boundingBox.bottom();
        }
    }
}

void SVGRootElement::forceLayout()
{
    SVGLayoutState state;
    layout(state);
}

SVGUseElement::SVGUseElement(Document* document)
    : SVGGraphicsElement(document, ElementID::Use)
    , SVGURIReference(this)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Forbid, 100.f, LengthUnits::Percent)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Forbid, 100.f, LengthUnits::Percent)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
}

Transform SVGUseElement::localTransform() const
{
    LengthContext lengthContext(this);
    const Point translation = {
        lengthContext.valueForLength(m_x),
        lengthContext.valueForLength(m_y)
    };

    return SVGGraphicsElement::localTransform() * Transform::translated(translation.x, translation.y);
}

void SVGUseElement::layoutElement(const SVGLayoutState& state)
{
    m_fill = getPaintServer(state.fill(), state.fill_opacity());
    m_stroke = getPaintServer(state.stroke(), state.stroke_opacity());
    SVGGraphicsElement::layoutElement(state);
}

void SVGUseElement::render(SVGRenderState& state) const
{
    if(isDisplayNone())
        return;
    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, localTransform());
    newState.beginGroup(blendInfo);
    renderChildren(newState);
    newState.endGroup(blendInfo);
}

void SVGUseElement::build()
{
    if(auto targetElement = getTargetElement(document())) {
        if(auto newElement = cloneTargetElement(targetElement)) {
            addChild(std::move(newElement));
        }
    }

    SVGGraphicsElement::build();
}

inline bool isDisallowedElement(const SVGElement* element)
{
    switch(element->id()) {
    case ElementID::Circle:
    case ElementID::Ellipse:
    case ElementID::G:
    case ElementID::Image:
    case ElementID::Line:
    case ElementID::Path:
    case ElementID::Polygon:
    case ElementID::Polyline:
    case ElementID::Rect:
    case ElementID::Svg:
    case ElementID::Switch:
    case ElementID::Symbol:
    case ElementID::Text:
    case ElementID::Tspan:
    case ElementID::Use:
        return false;
    default:
        return true;
    }
}

std::unique_ptr<SVGElement> SVGUseElement::cloneTargetElement(SVGElement* targetElement)
{
    if(targetElement == this || isDisallowedElement(targetElement))
        return nullptr;
    const auto& idAttr = targetElement->getAttribute(PropertyID::Id);
    auto parent = parentElement();
    while(parent) {
        auto attribute = parent->findAttribute(PropertyID::Id);
        if(attribute && idAttr == attribute->value())
            return nullptr;
        parent = parent->parentElement();
    }

    auto tagId = targetElement->id();
    if(tagId == ElementID::Symbol) {
        tagId = ElementID::Svg;
    }

    auto newElement = SVGElement::create(document(), tagId);
    newElement->setAttributes(targetElement->attributes());
    if(newElement->id() == ElementID::Svg) {
        for(const auto& attribute : attributes()) {
            if(attribute.id() == PropertyID::Width || attribute.id() == PropertyID::Height) {
                newElement->setAttribute(attribute);
            }
        }
    }

    if(document()->animations())
        document()->animations()->addClone(targetElement, newElement.get());
    if(newElement->id() != ElementID::Use)
        targetElement->cloneChildren(newElement.get());
    return newElement;
}

SVGImageElement::SVGImageElement(Document* document)
    : SVGGraphicsElement(document, ElementID::Image)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Forbid, 100.f, LengthUnits::Percent)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Forbid, 100.f, LengthUnits::Percent)
    , m_preserveAspectRatio(PropertyID::PreserveAspectRatio)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
    addProperty(m_preserveAspectRatio);
}

Rect SVGImageElement::fillBoundingBox() const
{
    LengthContext lengthContext(this);
    Rect viewportRect = {
        lengthContext.valueForLength(m_x),
        lengthContext.valueForLength(m_y),
        lengthContext.valueForLength(m_width),
        lengthContext.valueForLength(m_height)
    };

    // The size that is missing comes from the image.
    const auto hasWidth = hasAttribute(PropertyID::Width) && getAttribute(PropertyID::Width) != "auto";
    const auto hasHeight = hasAttribute(PropertyID::Height) && getAttribute(PropertyID::Height) != "auto";
    const auto size = imageSize();
    if(size.w > 0.f && size.h > 0.f && !(hasWidth && hasHeight)) {
        if(!hasWidth)
            viewportRect.w = hasHeight ? viewportRect.h * size.w / size.h : size.w;
        if(!hasHeight) {
            viewportRect.h = hasWidth ? viewportRect.w * size.h / size.w : size.h;
        }
    }

    return viewportRect;
}

Size SVGImageElement::imageSize() const
{
    if(m_document)
        return Size(m_document->width(), m_document->height());
    return Size(static_cast<float>(m_image.width()), static_cast<float>(m_image.height()));
}

Rect SVGImageElement::strokeBoundingBox() const
{
    return fillBoundingBox();
}

void SVGImageElement::render(SVGRenderState& state) const
{
    if((m_image.isNull() && !m_document) || isDisplayNone() || isVisibilityHidden())
        return;
    Rect dstRect(fillBoundingBox());
    Rect srcRect(0, 0, imageSize().w, imageSize().h);
    if(dstRect.isEmpty() || srcRect.isEmpty())
        return;
    m_preserveAspectRatio.transformRect(dstRect, srcRect);

    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, localTransform());
    newState.beginGroup(blendInfo);
    if(m_document) {
        auto transform = newState.currentTransform();
        newState->save();
        newState->clipRect(dstRect, FillRule::NonZero, transform);
        transform.translate(dstRect.x, dstRect.y);
        transform.scale(dstRect.w / srcRect.w, dstRect.h / srcRect.h);
        transform.translate(-srcRect.x, -srcRect.y);
        SVGRenderState imageState(nullptr, nullptr, transform, SVGRenderMode::Painting, newState.canvas());
        m_document->rootElement()->render(imageState);
        newState->restore();
    } else {
        newState->drawImage(m_image, dstRect, srcRect, newState.currentTransform());
    }

    newState.endGroup(blendInfo);
}

// The content of a data: address, in base64 or with percent signs.
std::string decodeDataResource(const std::string& href)
{
    auto comma = href.find(',');
    if(href.compare(0, 5, "data:") != 0 || comma == std::string::npos)
        return std::string();
    const auto type = href.substr(0, comma);
    std::string content;
    if(type.find(";base64") != std::string::npos) {
        uint32_t bits = 0;
        int count = 0;
        for(auto i = comma + 1; i < href.length() && href[i] != '='; ++i) {
            const auto c = href[i];
            int value = 0;
            if(c >= 'A' && c <= 'Z') value = c - 'A';
            else if(c >= 'a' && c <= 'z') value = c - 'a' + 26;
            else if(c >= '0' && c <= '9') value = c - '0' + 52;
            else if(c == '+' || c == '-') value = 62;
            else if(c == '/' || c == '_') value = 63;
            else continue;
            bits = (bits << 6) | value;
            count += 6;
            if(count >= 8) {
                count -= 8;
                content.push_back(static_cast<char>((bits >> count) & 0xFF));
            }
        }
    } else {
        auto digit = [](char c) { return IS_NUM(c) ? c - '0' : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1; };
        for(auto i = comma + 1; i < href.length(); ++i) {
            if(href[i] == '%' && i + 2 < href.length() && digit(href[i + 1]) >= 0 && digit(href[i + 2]) >= 0) {
                content.push_back(static_cast<char>(digit(href[i + 1]) * 16 + digit(href[i + 2])));
                i += 2;
            } else {
                content.push_back(href[i]);
            }
        }
    }

    return content;
}

std::unique_ptr<Document> loadDocumentResource(const std::string& href)
{
    if(href.compare(0, 5, "data:") != 0 || href.substr(0, href.find(',')).find("image/svg+xml") == std::string::npos)
        return nullptr;
    auto content = decodeDataResource(href);
    auto document = Document::loadFromData(content);
    if(document)
        document->updateLayout();
    return document;
}

static ImageLoader imageLoader = nullptr;
static void* imageLoaderClosure = nullptr;

void setImageLoader(ImageLoader loader, void* closure)
{
    imageLoader = loader;
    imageLoaderClosure = closure;
}

Bitmap loadImageResource(const std::string& href)
{
    const auto content = decodeDataResource(href);
    if(content.empty())
        return Bitmap();
    if(content.compare(0, 4, "RIFF") == 0 || (content.length() > 8 && content.compare(4, 4, "ftyp") == 0)) // WebP, AVIF
        return imageLoader ? imageLoader(imageLoaderClosure, content.data(), content.length()) : Bitmap();
    return plutovg_surface_load_from_image_data(content.data(), static_cast<int>(content.length()));
}

void SVGImageElement::parseAttribute(PropertyID id, const std::string& value)
{
    if(id == PropertyID::Href) {
        m_document = loadDocumentResource(value);
        m_image = m_document ? Bitmap() : loadImageResource(value);
    } else {
        SVGGraphicsElement::parseAttribute(id, value);
    }
}

SVGSymbolElement::SVGSymbolElement(Document* document)
    : SVGGraphicsElement(document, ElementID::Symbol)
    , SVGFitToViewBox(this)
{
}

SVGGElement::SVGGElement(Document* document, ElementID id)
    : SVGGraphicsElement(document, id)
{
}

void SVGGElement::render(SVGRenderState& state) const
{
    if(isDisplayNone())
        return;
    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, localTransform());
    newState.beginGroup(blendInfo);
    renderChildren(newState);
    newState.endGroup(blendInfo);
}

SVGDefsElement::SVGDefsElement(Document* document)
    : SVGGraphicsElement(document, ElementID::Defs)
{
}

SVGMarkerElement::SVGMarkerElement(Document* document)
    : SVGElement(document, ElementID::Marker)
    , SVGFitToViewBox(this)
    , m_refX(PropertyID::RefX, LengthDirection::Horizontal, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_refY(PropertyID::RefY, LengthDirection::Vertical, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
    , m_markerWidth(PropertyID::MarkerWidth, LengthDirection::Horizontal, LengthNegativeMode::Forbid, 3.f, LengthUnits::None)
    , m_markerHeight(PropertyID::MarkerHeight, LengthDirection::Vertical, LengthNegativeMode::Forbid, 3.f, LengthUnits::None)
    , m_markerUnits(PropertyID::MarkerUnits, MarkerUnits::StrokeWidth)
    , m_orient(PropertyID::Orient)
{
    addProperty(m_refX);
    addProperty(m_refY);
    addProperty(m_markerWidth);
    addProperty(m_markerHeight);
    addProperty(m_markerUnits);
    addProperty(m_orient);
}

Point SVGMarkerElement::refPoint() const
{
    LengthContext lengthContext(this);
    const Point refPoint = {
        lengthContext.valueForLength(m_refX),
        lengthContext.valueForLength(m_refY)
    };

    return refPoint;
}

Size SVGMarkerElement::markerSize() const
{
    LengthContext lengthContext(this);
    const Size markerSize = {
        lengthContext.valueForLength(m_markerWidth),
        lengthContext.valueForLength(m_markerHeight)
    };

    return markerSize;
}

Transform SVGMarkerElement::markerTransform(const Point& origin, float angle, float strokeWidth) const
{
    auto transform = Transform::translated(origin.x, origin.y);
    if(m_orient.orientType() == SVGAngle::OrientType::Angle) {
        transform.rotate(m_orient.value());
    } else {
        transform.rotate(angle);
    }

    auto viewTransform = viewBoxToViewTransform(markerSize());
    auto refOrigin = viewTransform.mapPoint(refPoint());
    if(m_markerUnits.value() == MarkerUnits::StrokeWidth)
        transform.scale(strokeWidth, strokeWidth);
    transform.translate(-refOrigin.x, -refOrigin.y);
    return transform * viewTransform;
}

Rect SVGMarkerElement::markerBoundingBox(const Point& origin, float angle, float strokeWidth) const
{
    return markerTransform(origin, angle, strokeWidth).mapRect(paintBoundingBox());
}

void SVGMarkerElement::renderMarker(SVGRenderState& state, const Point& origin, float angle, float strokeWidth) const
{
    if(state.hasCycleReference(this))
        return;
    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, markerTransform(origin, angle, strokeWidth));
    newState.beginGroup(blendInfo);
    if(isOverflowHidden())
        newState->clipRect(getClipRect(markerSize()), FillRule::NonZero, newState.currentTransform());
    renderChildren(newState);
    newState.endGroup(blendInfo);
}

Transform SVGMarkerElement::localTransform() const
{
    return viewBoxToViewTransform(markerSize());
}

SVGClipPathElement::SVGClipPathElement(Document* document)
    : SVGGraphicsElement(document, ElementID::ClipPath)
    , m_clipPathUnits(PropertyID::ClipPathUnits, Units::UserSpaceOnUse)
{
    addProperty(m_clipPathUnits);
}

Rect SVGClipPathElement::clipBoundingBox(const SVGElement* element) const
{
    auto clipBoundingBox = paintBoundingBox();
    if(m_clipPathUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = element->fillBoundingBox();
        clipBoundingBox.x = clipBoundingBox.x * bbox.w + bbox.x;
        clipBoundingBox.y = clipBoundingBox.y * bbox.h + bbox.y;
        clipBoundingBox.w = clipBoundingBox.w * bbox.w;
        clipBoundingBox.h = clipBoundingBox.h * bbox.h;
    }

    return localTransform().mapRect(clipBoundingBox);
}

void SVGClipPathElement::applyClipMask(SVGRenderState& state) const
{
    if(state.hasCycleReference(this))
        return;
    auto maskImage = Canvas::create(state->extents());
    auto currentTransform = state.currentTransform() * localTransform();
    if(m_clipPathUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = state.fillBoundingBox();
        currentTransform.translate(bbox.x, bbox.y);
        currentTransform.scale(bbox.w, bbox.h);
    }

    SVGRenderState newState(this, &state, currentTransform, SVGRenderMode::Clipping, maskImage);
    renderChildren(newState);
    if(clipper()) {
        clipper()->applyClipMask(newState);
    }

    state->blendCanvas(*maskImage, BlendMode::Dst_In, 1.f);
}

inline const SVGGeometryElement* toSVGGeometryElement(const SVGNode* node)
{
    if(node && node->isGeometryElement())
        return static_cast<const SVGGeometryElement*>(node);
    return nullptr;
}

void SVGClipPathElement::applyClipPath(SVGRenderState& state) const
{
    auto currentTransform = state.currentTransform() * localTransform();
    if(m_clipPathUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = state.fillBoundingBox();
        currentTransform.translate(bbox.x, bbox.y);
        currentTransform.scale(bbox.w, bbox.h);
    }

    for(const auto& child : children()) {
        auto element = toSVGElement(child);
        if(element == nullptr || element->isDisplayNone())
            continue;
        Transform clipTransform(currentTransform);
        auto shapeElement = toSVGGeometryElement(element);
        if(shapeElement == nullptr) {
            if(element->id() != ElementID::Use)
                continue;
            clipTransform.multiply(element->localTransform());
            shapeElement = toSVGGeometryElement(element->firstChild());
        }

        if(shapeElement == nullptr || !shapeElement->isRenderable())
            continue;
        state->clipPath(shapeElement->path(), shapeElement->clip_rule(), clipTransform * shapeElement->localTransform());
        return;
    }

    state->clipRect(Rect::Empty, FillRule::NonZero, Transform::Identity);
}

bool SVGClipPathElement::requiresMasking() const
{
    if(clipper())
        return true;
    const SVGGeometryElement* prevShapeElement = nullptr;
    for(const auto& child : children()) {
        auto element = toSVGElement(child);
        if(element == nullptr || element->isDisplayNone())
            continue;
        auto shapeElement = toSVGGeometryElement(element);
        if(shapeElement == nullptr) {
            if(element->isTextPositioningElement())
                return true;
            if(element->id() != ElementID::Use)
                continue;
            if(element->clipper())
                return true;
            shapeElement = toSVGGeometryElement(element->firstChild());
        }

        if(shapeElement == nullptr || !shapeElement->isRenderable())
            continue;
        if(prevShapeElement || shapeElement->clipper())
            return true;
        prevShapeElement = shapeElement;
    }

    return false;
}

SVGMaskElement::SVGMaskElement(Document* document)
    : SVGElement(document, ElementID::Mask)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow, -10.f, LengthUnits::Percent)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow, -10.f, LengthUnits::Percent)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Forbid, 120.f, LengthUnits::Percent)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Forbid, 120.f, LengthUnits::Percent)
    , m_maskUnits(PropertyID::MaskUnits, Units::ObjectBoundingBox)
    , m_maskContentUnits(PropertyID::MaskContentUnits, Units::UserSpaceOnUse)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
    addProperty(m_maskUnits);
    addProperty(m_maskContentUnits);
}

Rect SVGMaskElement::maskRect(const SVGElement* element) const
{
    LengthContext lengthContext(this, m_maskUnits.value());
    Rect maskRect = {
        lengthContext.valueForLength(m_x),
        lengthContext.valueForLength(m_y),
        lengthContext.valueForLength(m_width),
        lengthContext.valueForLength(m_height)
    };

    if(m_maskUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = element->fillBoundingBox();
        maskRect.x = maskRect.x * bbox.w + bbox.x;
        maskRect.y = maskRect.y * bbox.h + bbox.y;
        maskRect.w = maskRect.w * bbox.w;
        maskRect.h = maskRect.h * bbox.h;
    }

    return maskRect;
}

Rect SVGMaskElement::maskBoundingBox(const SVGElement* element) const
{
    auto maskBoundingBox = paintBoundingBox();
    if(m_maskContentUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = element->fillBoundingBox();
        maskBoundingBox.x = maskBoundingBox.x * bbox.w + bbox.x;
        maskBoundingBox.y = maskBoundingBox.y * bbox.h + bbox.y;
        maskBoundingBox.w = maskBoundingBox.w * bbox.w;
        maskBoundingBox.h = maskBoundingBox.h * bbox.h;
    }

    return maskBoundingBox.intersected(maskRect(element));
}

void SVGMaskElement::applyMask(SVGRenderState& state) const
{
    if(state.hasCycleReference(this))
        return;
    auto maskImage = Canvas::create(state->extents());
    maskImage->clipRect(maskRect(state.element()), FillRule::NonZero, state.currentTransform());

    auto currentTransform = state.currentTransform();
    if(m_maskContentUnits.value() == Units::ObjectBoundingBox) {
        auto bbox = state.fillBoundingBox();
        currentTransform.translate(bbox.x, bbox.y);
        currentTransform.scale(bbox.w, bbox.h);
    }

    SVGRenderState newState(this, &state, currentTransform, SVGRenderMode::Painting, maskImage);
    renderChildren(newState);
    if(clipper())
        clipper()->applyClipMask(newState);
    if(masker()) {
        masker()->applyMask(newState);
    }

    const auto mode = state.element()->maskMode();
    if(mode == MaskMode::Luminance || (mode == MaskMode::MatchSource && m_mask_type == MaskType::Luminance))
        maskImage->convertToLuminanceMask(m_isLinear);
    state->blendCanvas(*maskImage, BlendMode::Dst_In, 1.f);
}

void SVGMaskElement::layoutElement(const SVGLayoutState& state)
{
    m_mask_type = state.mask_type();
    m_isLinear = state.color_interpolation_linear();
    SVGElement::layoutElement(state);
}

} // namespace lunasvg
