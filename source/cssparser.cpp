#include "cssparser.h"
#include "cssvalue.h"
#include "htmlelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <tuple>
#include <unordered_map>

namespace lunasvg {

struct SimpleSelector;

using Selector = std::vector<SimpleSelector>;
using SelectorList = std::vector<Selector>;

struct AttributeSelector {
    enum class MatchType {
        None,
        Equals,
        Contains,
        Includes,
        StartsWith,
        EndsWith,
        DashEquals
    };

    MatchType matchType{MatchType::None};
    PropertyID id{PropertyID::Unknown};
    std::string name; // if it is not one of the known ones
    std::string value;
    bool ignoresCase = false;
};

struct PseudoClassSelector {
    enum class Type {
        Unknown,
        Empty,
        Root,
        Is,
        Where,
        Not,
        Has,
        Link,
        Checked,
        Disabled,
        Enabled,
        Language,
        NthChild,
        NthLastChild,
        NthOfType,
        NthLastOfType,
        FirstChild,
        LastChild,
        OnlyChild,
        FirstOfType,
        LastOfType,
        OnlyOfType
    };

    Type type{Type::Unknown};
    SelectorList subSelectors;
    int step = 0; // of the ones that count
    int offset = 0;
    std::string language;
};

struct SimpleSelector {
    enum class Combinator {
        None,
        Descendant,
        Child,
        DirectAdjacent,
        InDirectAdjacent
    };

    explicit SimpleSelector(Combinator combinator) : combinator(combinator) {}

    Combinator combinator{Combinator::Descendant};
    std::string name; // empty for any
    std::vector<AttributeSelector> attributeSelectors;
    std::vector<PseudoClassSelector> pseudoClassSelectors;
    bool hasPseudoElement = false; // none of them is drawn
};

struct Declaration {
    int specificity;
    PropertyID id = PropertyID::Unknown;
    std::string value;
    std::string variable; // its name, if it is a custom property
};

using DeclarationList = std::vector<Declaration>;

struct Rule {
    Selector selector;
    std::shared_ptr<const DeclarationList> declarations;
    int layer; // the rules outside of any layer win over the others
    size_t specificity;
    size_t position;
};

inline bool operator<(const Rule& a, const Rule& b) { return std::tie(a.layer, a.specificity, a.position) < std::tie(b.layer, b.specificity, b.position); }

constexpr bool equals(const std::string_view& value, const std::string_view& subvalue)
{
    return value.compare(subvalue) == 0;
}

constexpr bool contains(const std::string_view& value, const std::string_view& subvalue)
{
    return value.find(subvalue) != std::string_view::npos;
}

constexpr bool includes(const std::string_view& value, const std::string_view& subvalue)
{
    if(subvalue.empty() || subvalue.length() > value.length())
        return false;
    std::string_view input(value);
    while(!input.empty()) {
        skipOptionalSpaces(input);
        std::string_view start(input);
        while(!input.empty() && !IS_WS(input.front()))
            input.remove_prefix(1);
        if(subvalue == start.substr(0, start.length() - input.length())) {
            return true;
        }
    }

    return false;
}

constexpr bool startswith(const std::string_view& value, const std::string_view& subvalue)
{
    if(subvalue.empty() || subvalue.length() > value.length())
        return false;
    return subvalue == value.substr(0, subvalue.size());
}

constexpr bool endswith(const std::string_view& value, const std::string_view& subvalue)
{
    if(subvalue.empty() || subvalue.length() > value.length())
        return false;
    return subvalue == value.substr(value.size() - subvalue.size(), subvalue.size());
}

constexpr bool dashequals(const std::string_view& value, const std::string_view& subvalue)
{
    if(startswith(value, subvalue))
        return (value.length() == subvalue.length() || value.at(subvalue.length()) == '-');
    return false;
}

static bool matchAttributeSelector(const AttributeSelector& selector, const SVGElement* element)
{
    const std::string* found = nullptr;
    if(selector.name.empty()) {
        // What comes from a style is not an attribute of the document.
        constexpr int kStyleSpecificity = 0x10;
        const auto attribute = element->findAttribute(selector.id);
        if(attribute && attribute->specificity() < kStyleSpecificity) {
            found = &attribute->value();
        }
    } else {
        found = element->findOtherAttribute(selector.name);
    }

    if(found == nullptr)
        return false;
    std::string lowercase;
    if(selector.ignoresCase) {
        lowercase = *found;
        std::transform(lowercase.begin(), lowercase.end(), lowercase.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        found = &lowercase;
    }

    const auto& value = *found;
    if(selector.matchType == AttributeSelector::MatchType::None)
        return true;
    if(selector.matchType == AttributeSelector::MatchType::Equals)
        return equals(value, selector.value);
    if(selector.matchType == AttributeSelector::MatchType::Contains)
        return !selector.value.empty() && contains(value, selector.value);
    if(selector.matchType == AttributeSelector::MatchType::Includes)
        return includes(value, selector.value);
    if(selector.matchType == AttributeSelector::MatchType::StartsWith)
        return startswith(value, selector.value);
    if(selector.matchType == AttributeSelector::MatchType::EndsWith)
        return endswith(value, selector.value);
    if(selector.matchType == AttributeSelector::MatchType::DashEquals)
        return dashequals(value, selector.value);
    return false;
}

// Finds the elements that selectors choose. The document does not change meanwhile.
class SelectorMatcher {
public:
    bool match(const Selector& selector, const SVGElement* element) { return !selector.empty() && match(selector, selector.size() - 1, element, nullptr); }

private:
    struct Place {
        const std::vector<const SVGElement*>* siblings;
        size_t index;
    };

    Place placeOf(const SVGElement* element)
    {
        const auto parent = element->parentElement();
        const auto [it, isNew] = m_children.try_emplace(parent);
        if(isNew) {
            if(parent == nullptr) {
                it->second.push_back(element);
            } else {
                for(const auto& child : parent->children()) {
                    if(auto sibling = toSVGElement(child)) {
                        it->second.push_back(sibling);
                    }
                }
            }

            for(size_t i = 0; i < it->second.size(); ++i) {
                m_indices[it->second[i]] = i;
            }
        }

        return {&it->second, m_indices[element]};
    }

    // A malicious file could make this last for hours.
    bool isExhausted() { return m_steps <= 0 || --m_steps <= 0; }

    // The ones of the :has() of an element begin there.
    bool match(const Selector& selector, size_t index, const SVGElement* element, const SVGElement* anchor)
    {
        if(isExhausted() || !matchSimple(selector[index], element))
            return false;
        if(index == 0 && anchor == nullptr)
            return true;
        auto matchNext = [&](const SVGElement* next) { return index == 0 ? next == anchor : match(selector, index - 1, next, anchor); };
        switch(selector[index].combinator) {
        case SimpleSelector::Combinator::Child:
            return element->parentElement() && matchNext(element->parentElement());
        case SimpleSelector::Combinator::DirectAdjacent: {
            const auto place = placeOf(element);
            if(place.index == 0)
                return false;
            const auto previous = (*place.siblings)[place.index - 1];
            return previous->childIndex() + 1 == element->childIndex() && matchNext(previous);
        }
        case SimpleSelector::Combinator::InDirectAdjacent: {
            const auto place = placeOf(element);
            for(auto i = place.index; i > 0; --i) {
                if(isExhausted())
                    return false;
                if(matchNext((*place.siblings)[i - 1])) {
                    return true;
                }
            }

            return false;
        }
        default:
            for(auto parent = element->parentElement(); parent; parent = parent->parentElement()) {
                if(matchNext(parent)) {
                    return true;
                }
            }

            return false;
        }
    }

    bool matchInside(const Selector& selector, const SVGElement* element, const SVGElement* anchor)
    {
        if(match(selector, selector.size() - 1, element, anchor))
            return true;
        for(const auto& child : element->children()) {
            const auto inner = toSVGElement(child.get());
            if(inner && (isExhausted() || matchInside(selector, inner, anchor))) {
                return m_steps > 0;
            }
        }

        return false;
    }

    bool matchHas(const Selector& selector, const SVGElement* element)
    {
        const auto combinator = selector.front().combinator;
        if(combinator == SimpleSelector::Combinator::DirectAdjacent || combinator == SimpleSelector::Combinator::InDirectAdjacent) {
            const auto place = placeOf(element);
            for(auto i = place.index + 1; i < place.siblings->size(); ++i) {
                if(matchInside(selector, (*place.siblings)[i], element)) {
                    return true;
                }

                if(selector.size() == 1 && combinator == SimpleSelector::Combinator::DirectAdjacent) {
                    break;
                }
            }

            return false;
        }

        for(const auto& child : element->children()) {
            const auto inner = toSVGElement(child.get());
            if(inner && matchInside(selector, inner, element)) {
                return true;
            }
        }

        return false;
    }

    bool matchAny(const SelectorList& selectors, const SVGElement* element)
    {
        return std::any_of(selectors.begin(), selectors.end(), [&](const auto& selector) { return match(selector, element); });
    }

    // Whether its position, starting from one, is step * n + offset.
    bool matchPosition(const PseudoClassSelector& selector, const SVGElement* element, bool isFromEnd, bool isOfType)
    {
        const auto count = element->parentElement() ? element->parentElement()->childCount() : 1;
        auto position = isFromEnd ? count - element->childIndex() + 1 : element->childIndex();
        if(isOfType || !selector.subSelectors.empty()) {
            if(!isOfType && !matchAny(selector.subSelectors, element))
                return false;
            const auto place = placeOf(element);
            const auto& siblings = *place.siblings;
            position = 1;
            for(auto i = place.index; isFromEnd ? ++i < siblings.size() : i-- > 0;) {
                if(isExhausted())
                    return false;
                position += isOfType ? siblings[i]->isSameType(element) : matchAny(selector.subSelectors, siblings[i]);
            }
        }

        const auto difference = position - selector.offset;
        return selector.step == 0 ? difference == 0 : difference % selector.step == 0 && difference / selector.step >= 0;
    }

    bool matchPseudoClass(const PseudoClassSelector& selector, const SVGElement* element)
    {
        using Type = PseudoClassSelector::Type;
        const auto isInput = element->name() == "input" || element->name() == "button" || element->name() == "select" || element->name() == "textarea" || element->name() == "fieldset";
        switch(selector.type) {
        case Type::Empty:
            return element->children().empty() && element->childCount() == 0;
        case Type::Root:
            return element->isRootElement();
        case Type::Is:
        case Type::Where:
            return matchAny(selector.subSelectors, element);
        case Type::Not:
            return !matchAny(selector.subSelectors, element);
        case Type::Has:
            return std::any_of(selector.subSelectors.begin(), selector.subSelectors.end(), [&](const auto& subSelector) { return matchHas(subSelector, element); });
        case Type::Link:
            return element->isLink() && element->hasAttribute(PropertyID::Href);
        case Type::Checked:
            return element->findOtherAttribute("checked") || element->findOtherAttribute("selected");
        case Type::Disabled:
            return isInput && element->findOtherAttribute("disabled");
        case Type::Enabled:
            return isInput && !element->findOtherAttribute("disabled");
        case Type::Language:
            for(auto current = element; current; current = current->parentElement()) {
                auto language = current->findOtherAttribute("lang");
                if(language == nullptr)
                    language = current->findOtherAttribute("xml:lang");
                if(language)
                    return dashequals(*language, selector.language);
            }

            return false;
        case Type::FirstChild:
            return element->childIndex() == 1;
        case Type::LastChild:
        case Type::OnlyChild: {
            const auto count = element->parentElement() ? element->parentElement()->childCount() : 1;
            return element->childIndex() == count && (selector.type == Type::LastChild || count == 1);
        }
        case Type::NthChild:
        case Type::NthLastChild:
            return matchPosition(selector, element, selector.type == Type::NthLastChild, false);
        case Type::NthOfType:
        case Type::NthLastOfType:
            return matchPosition(selector, element, selector.type == Type::NthLastOfType, true);
        case Type::FirstOfType:
        case Type::LastOfType:
        case Type::OnlyOfType: {
            PseudoClassSelector first;
            first.offset = 1;
            return (selector.type == Type::LastOfType || matchPosition(first, element, false, true)) && (selector.type == Type::FirstOfType || matchPosition(first, element, true, true));
        }
        default:
            return false;
        }
    }

    bool matchSimple(const SimpleSelector& selector, const SVGElement* element)
    {
        if(!selector.name.empty() && selector.name != element->name())
            return false;
        return std::all_of(selector.attributeSelectors.begin(), selector.attributeSelectors.end(), [&](const auto& item) { return matchAttributeSelector(item, element); })
            && std::all_of(selector.pseudoClassSelectors.begin(), selector.pseudoClassSelectors.end(), [&](const auto& item) { return matchPseudoClass(item, element); });
    }

    std::unordered_map<const SVGElement*, std::vector<const SVGElement*>> m_children;
    std::unordered_map<const SVGElement*, size_t> m_indices;
    int64_t m_steps = 100000000;
};

constexpr bool IS_CSS_STARTNAMECHAR(int c) { return IS_ALPHA(c) || c == '_' || c == '-' || c == '\\' || (c & 0x80); }
constexpr bool IS_CSS_NAMECHAR(int c) { return IS_CSS_STARTNAMECHAR(c) || IS_NUM(c); }

inline bool readCSSIdentifier(std::string_view& input, std::string& output)
{
    if(input.empty() || !IS_CSS_STARTNAMECHAR(input.front()))
        return false;
    output.clear();
    do {
        if(input.front() != '\\') {
            output.push_back(input.front());
            input.remove_prefix(1);
        } else if(!readCssEscape(input, output)) {
            return false;
        }
    } while(!input.empty() && IS_CSS_NAMECHAR(input.front()));
    return true;
}

static std::string toLowercase(std::string_view input)
{
    std::string output(input);
    std::transform(output.begin(), output.end(), output.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return output;
}

static bool parseTagSelector(std::string_view& input, SimpleSelector& simpleSelector)
{
    std::string name;
    if(skipDelimiter(input, '*'))
        return true;
    if(!readCSSIdentifier(input, name))
        return false;
    simpleSelector.name = name;
    return true;
}

static bool parseIdSelector(std::string_view& input, SimpleSelector& simpleSelector)
{
    AttributeSelector a;
    a.id = PropertyID::Id;
    a.matchType = AttributeSelector::MatchType::Equals;
    if(!readCSSIdentifier(input, a.value))
        return false;
    simpleSelector.attributeSelectors.push_back(std::move(a));
    return true;
}

static bool parseClassSelector(std::string_view& input, SimpleSelector& simpleSelector)
{
    AttributeSelector a;
    a.id = PropertyID::Class;
    a.matchType = AttributeSelector::MatchType::Includes;
    if(!readCSSIdentifier(input, a.value))
        return false;
    simpleSelector.attributeSelectors.push_back(std::move(a));
    return true;
}

static bool parseAttributeSelector(std::string_view& input, SimpleSelector& simpleSelector)
{
    std::string name;
    skipOptionalSpaces(input);
    if(!readCSSIdentifier(input, name))
        return false;
    AttributeSelector a;
    a.id = propertyid(name);
    if(a.id == PropertyID::Unknown || isHtmlProperty(a.id))
        a.name = name;
    a.matchType = AttributeSelector::MatchType::None;
    skipOptionalSpaces(input);
    if(skipDelimiter(input, '='))
        a.matchType = AttributeSelector::MatchType::Equals;
    else if(skipString(input, "*="))
        a.matchType = AttributeSelector::MatchType::Contains;
    else if(skipString(input, "~="))
        a.matchType = AttributeSelector::MatchType::Includes;
    else if(skipString(input, "^="))
        a.matchType = AttributeSelector::MatchType::StartsWith;
    else if(skipString(input, "$="))
        a.matchType = AttributeSelector::MatchType::EndsWith;
    else if(skipString(input, "|="))
        a.matchType = AttributeSelector::MatchType::DashEquals;
    if(a.matchType != AttributeSelector::MatchType::None) {
        skipOptionalSpaces(input);
        if(!readCSSIdentifier(input, a.value)) {
            if(input.empty() || !(input.front() == '\"' || input.front() == '\''))
                return false;
            auto quote = input.front();
            input.remove_prefix(1);
            auto n = input.find(quote);
            if(n == std::string_view::npos)
                return false;
            a.value.assign(input.substr(0, n));
            input.remove_prefix(n + 1);
        }
    }

    skipOptionalSpaces(input);
    if(skipDelimiter(input, 'i') || skipDelimiter(input, 'I')) {
        a.ignoresCase = true;
        a.value = toLowercase(a.value);
    } else if(!skipDelimiter(input, 's')) {
        skipDelimiter(input, 'S');
    }

    skipOptionalSpaces(input);
    if(!skipDelimiter(input, ']'))
        return false;
    simpleSelector.attributeSelectors.push_back(std::move(a));
    return true;
}

static bool parseSelector(std::string_view& input, Selector& selector);
static bool parseSelectors(std::string_view& input, SelectorList& selectors);

// 2n+1, odd, -n+3 of .a
static bool parsePosition(std::string_view input, PseudoClassSelector& selector)
{
    stripLeadingAndTrailingSpaces(input);
    if(const auto of = input.find(" of "); of != std::string_view::npos) {
        auto rest = input.substr(of + 4);
        skipOptionalSpaces(rest);
        if(!parseSelectors(rest, selector.subSelectors) || !rest.empty())
            return false;
        input = input.substr(0, of);
    }

    std::string text;
    for(auto c : input) {
        if(!IS_WS(c)) {
            text.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c);
        }
    }

    if(text == "odd" || text == "even") {
        selector.step = 2;
        selector.offset = text == "odd" ? 1 : 0;
        return true;
    }

    std::string_view rest(text);
    if(const auto n = rest.find('n'); n != std::string_view::npos) {
        auto step = rest.substr(0, n);
        if(step.empty() || step == "+")
            selector.step = 1;
        else if(step == "-")
            selector.step = -1;
        else if(!parseInteger(step, selector.step) || !step.empty())
            return false;
        rest.remove_prefix(n + 1);
        if(rest.empty()) {
            return true;
        }
    }

    return parseInteger(rest, selector.offset) && rest.empty();
}

static bool parsePseudoClassSelector(std::string_view& input, SimpleSelector& simpleSelector)
{
    using Type = PseudoClassSelector::Type;
    static const std::pair<std::string_view, Type> types[] = {
        {"empty", Type::Empty}, {"root", Type::Root}, {"scope", Type::Root}, {"is", Type::Is}, {"matches", Type::Is}, {"-webkit-any", Type::Is}, {"where", Type::Where}, {"not", Type::Not},
        {"has", Type::Has}, {"link", Type::Link}, {"any-link", Type::Link}, {"checked", Type::Checked}, {"disabled", Type::Disabled}, {"enabled", Type::Enabled}, {"lang", Type::Language},
        {"first-child", Type::FirstChild}, {"last-child", Type::LastChild}, {"only-child", Type::OnlyChild}, {"first-of-type", Type::FirstOfType}, {"last-of-type", Type::LastOfType},
        {"only-of-type", Type::OnlyOfType}, {"nth-child", Type::NthChild}, {"nth-last-child", Type::NthLastChild}, {"nth-of-type", Type::NthOfType}, {"nth-last-of-type", Type::NthLastOfType}
    };

    std::string name;
    const auto isElement = skipDelimiter(input, ':');
    if(!readCSSIdentifier(input, name))
        return false;
    name = toLowercase(name);
    std::string_view arguments;
    if(!input.empty() && input.front() == '(') {
        const auto end = closingParenthesis(input, 0);
        if(end == std::string_view::npos)
            return false;
        arguments = input.substr(1, end - 1);
        input.remove_prefix(end + 1);
    }

    if(isElement || name == "before" || name == "after" || name == "first-letter" || name == "first-line") {
        simpleSelector.hasPseudoElement = true;
        return true;
    }

    PseudoClassSelector selector;
    for(const auto& [typeName, type] : types) {
        if(name == typeName) {
            selector.type = type;
        }
    }

    switch(selector.type) {
    case Type::Is:
    case Type::Where:
    case Type::Has:
        // The ones that are not understood are ignored, without losing the rest.
        for(auto part : splitCss(arguments, ',')) {
            auto combinator = SimpleSelector::Combinator::Descendant;
            if(selector.type == Type::Has && (part.front() == '>' || part.front() == '+' || part.front() == '~')) {
                combinator = part.front() == '>' ? SimpleSelector::Combinator::Child : part.front() == '+' ? SimpleSelector::Combinator::DirectAdjacent : SimpleSelector::Combinator::InDirectAdjacent;
                part.remove_prefix(1);
                skipOptionalSpaces(part);
            }

            Selector subSelector;
            if(parseSelector(part, subSelector) && part.empty() && !subSelector.empty()) {
                subSelector.front().combinator = combinator;
                selector.subSelectors.push_back(std::move(subSelector));
            }
        }

        break;
    case Type::Not:
        skipOptionalSpaces(arguments);
        if(!parseSelectors(arguments, selector.subSelectors) || !arguments.empty())
            return false;
        break;
    case Type::Language:
        stripLeadingAndTrailingSpaces(arguments);
        selector.language.assign(arguments);
        break;
    case Type::NthChild:
    case Type::NthLastChild:
    case Type::NthOfType:
    case Type::NthLastOfType:
        if(!parsePosition(arguments, selector))
            return false;
        break;
    default:
        break;
    }

    simpleSelector.pseudoClassSelectors.push_back(std::move(selector));
    return true;
}

static bool parseSimpleSelector(std::string_view& input, SimpleSelector& simpleSelector, bool& failed)
{
    auto consumed = parseTagSelector(input, simpleSelector);
    do {
        if(skipDelimiter(input, '#'))
            failed = !parseIdSelector(input, simpleSelector);
        else if(skipDelimiter(input, '.'))
            failed = !parseClassSelector(input, simpleSelector);
        else if(skipDelimiter(input, '['))
            failed = !parseAttributeSelector(input, simpleSelector);
        else if(skipDelimiter(input, ':'))
            failed = !parsePseudoClassSelector(input, simpleSelector);
        else
            break;
        consumed = true;
    } while(!failed);
    return consumed && !failed;
}

static bool parseCombinator(std::string_view& input, SimpleSelector::Combinator& combinator)
{
    combinator = SimpleSelector::Combinator::None;
    while(!input.empty() && IS_WS(input.front())) {
        combinator = SimpleSelector::Combinator::Descendant;
        input.remove_prefix(1);
    }

    if(skipDelimiterAndOptionalSpaces(input, '>'))
        combinator = SimpleSelector::Combinator::Child;
    else if(skipDelimiterAndOptionalSpaces(input, '+'))
        combinator = SimpleSelector::Combinator::DirectAdjacent;
    else if(skipDelimiterAndOptionalSpaces(input, '~'))
        combinator = SimpleSelector::Combinator::InDirectAdjacent;
    return combinator != SimpleSelector::Combinator::None;
}

static bool parseSelector(std::string_view& input, Selector& selector)
{
    auto combinator = SimpleSelector::Combinator::None;
    do {
        bool failed = false;
        SimpleSelector simpleSelector(combinator);
        if(!parseSimpleSelector(input, simpleSelector, failed))
            return !failed && (combinator == SimpleSelector::Combinator::Descendant);
        selector.push_back(std::move(simpleSelector));
    } while(parseCombinator(input, combinator));
    return true;
}

static bool parseSelectors(std::string_view& input, SelectorList& selectors)
{
    do {
        Selector selector;
        if(!parseSelector(input, selector))
            return false;
        selectors.push_back(std::move(selector));
    } while(skipDelimiterAndOptionalSpaces(input, ','));
    return true;
}

// The length of a value: up to a semicolon or the end of the block that is not inside quotes or parentheses.
static size_t valueLength(const std::string_view& input)
{
    int depth = 0;
    char quote = 0;
    for(size_t i = 0; i < input.length(); ++i) {
        const auto c = input[i];
        if(quote) {
            if(c == quote)
                quote = 0;
        } else if(c == '"' || c == '\'') {
            quote = c;
        } else if(c == '(') {
            ++depth;
        } else if(c == ')') {
            --depth;
        } else if(depth <= 0 && (c == ';' || c == '}')) {
            return i;
        }
    }

    return input.length();
}

// Takes the !important out of a value.
static bool removeImportant(std::string_view& value)
{
    stripLeadingAndTrailingSpaces(value);
    const auto n = value.rfind('!');
    if(n == std::string_view::npos)
        return false;
    auto word = value.substr(n + 1);
    stripLeadingAndTrailingSpaces(word);
    if(word != "important")
        return false;
    value = value.substr(0, n);
    stripTrailingSpaces(value);
    return true;
}

inline bool isVariableName(const std::string_view& name) { return name.length() > 2 && name.compare(0, 2, "--") == 0; }

static bool parseDeclaration(std::string_view text, Declaration& declaration)
{
    std::string name;
    skipOptionalSpaces(text);
    if(!readCSSIdentifier(text, name) || (skipOptionalSpaces(text), !skipDelimiter(text, ':')))
        return false;
    declaration.specificity = removeImportant(text) ? 0x1000 : 0x10;
    if(isVariableName(name))
        declaration.variable = name;
    else
        declaration.id = csspropertyid(toLowercase(name));
    declaration.value.assign(text);
    return declaration.id != PropertyID::Unknown || !declaration.variable.empty();
}

static bool parseDeclarations(std::string_view& input, DeclarationList& declarations)
{
    if(!skipDelimiter(input, '{'))
        return false;
    skipOptionalSpacesOrDelimiter(input, ';');
    while(!input.empty() && input.front() != '}') {
        // What is not understood is skipped, without losing the rest.
        auto value = input.substr(0, valueLength(input));
        input.remove_prefix(value.length());
        Declaration declaration;
        if(parseDeclaration(value, declaration))
            declarations.push_back(std::move(declaration));
        skipOptionalSpacesOrDelimiter(input, ';');
        while(skipDelimiter(input, ';')) {
            skipOptionalSpaces(input);
        }
    }

    return skipDelimiter(input, '}');
}

// What comes after @keyframes. The ones that are not well written are left in the input.
static bool parseKeyframes(std::string_view& input, std::string& name, std::vector<KeyframeRule>& rules)
{
    skipOptionalSpaces(input);
    const auto open = input.find('{');
    if(open == std::string_view::npos)
        return false;
    auto word = input.substr(0, open);
    stripLeadingAndTrailingSpaces(word);
    if(word.length() > 1 && (word.front() == '"' || word.front() == '\''))
        word = word.substr(1, word.length() - 2);
    name.assign(word);
    input.remove_prefix(open + 1);
    while(skipOptionalSpaces(input) && input.front() != '}') {
        const auto start = input.find('{');
        if(start == std::string_view::npos)
            return false;
        KeyframeRule rule;
        for(auto offset : splitCss(input.substr(0, start), ',')) {
            float value = 0.f;
            if(offset == "to")
                rule.offsets.push_back(1.f);
            else if(offset == "from" || (parseNumber(offset, value) && offset == "%" && value >= 0.f && value <= 100.f)) {
                rule.offsets.push_back(value / 100.f);
            }
        }

        input.remove_prefix(start);
        DeclarationList declarations;
        if(!parseDeclarations(input, declarations))
            return false;
        for(auto& declaration : declarations) {
            if(declaration.variable.empty()) {
                rule.declarations.emplace_back(declaration.id, std::move(declaration.value));
            }
        }

        rules.push_back(std::move(rule));
    }

    return skipDelimiter(input, '}');
}

struct CssStyleSheet {
    CssMedia media;
    std::vector<Rule> rules;
    std::map<std::string, int> layers;
    std::vector<std::map<std::string, std::string>> fontFaces;
    std::map<std::string, std::vector<KeyframeRule>> keyframes;
    DeclarationList initialValues; // of the custom properties that have one

    void parseRules(std::string_view input, const std::string& parent, const std::string& layer, int depth);
    void parseBlock(std::string_view input, const std::string& selectors, const std::string& layer, int depth);
    void parseAtRule(std::string_view& input, const std::string& parent, const std::string& layer, int depth);
    void addRule(const std::string& selectors, DeclarationList& declarations, const std::string& layer);
    int layerIndex(const std::string& layer) { return layer.empty() ? std::numeric_limits<int>::max() : layers.try_emplace(layer, static_cast<int>(layers.size())).first->second; }
};

// The position of the first of some characters that is not inside quotes, parentheses or brackets.
static size_t findOutside(std::string_view input, std::string_view characters)
{
    int depth = 0;
    char quote = 0;
    for(size_t i = 0; i < input.length(); ++i) {
        const auto c = input[i];
        if(c == '\\') {
            ++i;
        } else if(quote) {
            if(c == quote)
                quote = 0;
        } else if(depth <= 0 && characters.find(c) != std::string_view::npos) {
            return i;
        } else if(c == '"' || c == '\'') {
            quote = c;
        } else if(c == '(' || c == '[') {
            ++depth;
        } else if(c == ')' || c == ']') {
            --depth;
        }
    }

    return input.length();
}

// Takes what is between a brace that is open and the one that closes it, or all that is left if there is none.
static std::string_view takeBlock(std::string_view& input)
{
    int depth = 1;
    auto rest = input;
    while(!rest.empty()) {
        const auto position = findOutside(rest, "{}");
        if(position == rest.length())
            break;
        depth += rest[position] == '{' ? 1 : -1;
        rest.remove_prefix(position + 1);
        if(depth == 0) {
            const auto block = input.substr(0, input.length() - rest.length() - 1);
            input = rest;
            return block;
        }
    }

    return std::exchange(input, std::string_view());
}

static size_t selectorSpecificity(const Selector& selector);

static size_t simpleSpecificity(const SimpleSelector& selector)
{
    size_t specificity = selector.name.empty() ? 0x0 : 0x1;
    if(selector.hasPseudoElement)
        ++specificity;
    for(const auto& attribute : selector.attributeSelectors)
        specificity += attribute.id == PropertyID::Id ? 0x10000 : 0x100;
    for(const auto& pseudoClass : selector.pseudoClassSelectors) {
        using Type = PseudoClassSelector::Type;
        const auto isList = pseudoClass.type == Type::Is || pseudoClass.type == Type::Not || pseudoClass.type == Type::Has;
        if(!isList && pseudoClass.type != Type::Where)
            specificity += 0x100;
        if(pseudoClass.type == Type::Where)
            continue;
        size_t highest = 0;
        for(const auto& subSelector : pseudoClass.subSelectors)
            highest = std::max(highest, selectorSpecificity(subSelector));
        specificity += highest;
    }

    return specificity;
}

static size_t selectorSpecificity(const Selector& selector)
{
    size_t specificity = 0;
    for(const auto& simpleSelector : selector)
        specificity += simpleSpecificity(simpleSelector);
    return specificity;
}

void CssStyleSheet::addRule(const std::string& text, DeclarationList& declarations, const std::string& layer)
{
    constexpr size_t kMaxRules = 1 << 18;
    if(declarations.empty())
        return;
    std::string_view input(text);
    SelectorList selectors;
    skipOptionalSpaces(input);
    const auto isValid = parseSelectors(input, selectors) && !skipOptionalSpaces(input);
    const auto shared = std::make_shared<const DeclarationList>(std::move(declarations));
    declarations.clear();
    if(!isValid) // only this one is lost, as browsers do
        return;
    for(auto& selector : selectors) {
        const auto specificity = selectorSpecificity(selector);
        if(!selector.empty() && rules.size() < kMaxRules) {
            rules.push_back({std::move(selector), shared, layerIndex(layer), specificity, rules.size()});
        }
    }
}

// The selector of a rule inside another one, with & for the one outside.
static std::string nestedSelector(std::string_view input, const std::string& parent)
{
    if(parent.empty())
        return std::string(input);
    std::string output;
    for(auto part : splitCss(input, ',')) {
        if(!output.empty())
            output += ',';
        std::string selector;
        auto hasParent = false;
        while(!part.empty()) {
            const auto position = std::min(part.find('&'), part.length());
            selector.append(part.substr(0, position));
            part.remove_prefix(position);
            if(skipDelimiter(part, '&')) {
                hasParent = true;
                // The name of an element goes first.
                size_t length = 0;
                while(length < part.length() && (IS_ALPHA(part[length]) || IS_NUM(part[length])))
                    ++length;
                selector.append(part.substr(0, length)).append(":is(" + parent + ")");
                part.remove_prefix(length);
            }
        }

        output += hasParent ? selector : ":is(" + parent + ") " + selector;
    }

    return output;
}

// The width of @media, in a style made of numbers.
static std::optional<float> parseMediaValue(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    std::string text(input);
    simplifyMath(text);
    input = text;
    float value = 0.f;
    if(auto rest = input; parseNumber(rest, value)) {
        skipOptionalSpaces(rest);
        if(skipDelimiter(rest, '/')) {
            float divisor = 0.f;
            skipOptionalSpaces(rest);
            if(!parseNumber(rest, divisor) || !rest.empty() || divisor == 0.f)
                return std::nullopt;
            return value / divisor;
        }

        if(rest == "dppx" || rest == "x" || rest.empty())
            return value;
        if(rest == "dpi")
            return value / 96.f;
        if(rest == "em" || rest == "rem") {
            return value * 16.f;
        }
    }

    Length length;
    if(!length.parse(input, LengthNegativeMode::Allow) || length.units() != LengthUnits::Px)
        return std::nullopt;
    return length.value();
}

static std::optional<bool> matchMediaFeature(std::string_view input, const CssMedia& media)
{
    stripLeadingAndTrailingSpaces(input);
    const auto text = toLowercase(input);
    input = text;
    auto valueOf = [&](std::string_view name) -> std::optional<float> {
        if(name == "width" || name == "device-width" || name == "inline-size")
            return media.width;
        if(name == "height" || name == "device-height" || name == "block-size")
            return media.height;
        if(name == "aspect-ratio" || name == "device-aspect-ratio")
            return media.height > 0.f ? media.width / media.height : 0.f;
        if(name == "resolution" || name == "-webkit-device-pixel-ratio")
            return 1.f;
        if(name == "color")
            return 8.f;
        if(name == "monochrome" || name == "color-index" || name == "grid")
            return 0.f;
        return std::nullopt;
    };

    if(input.find_first_of("<>=") != std::string_view::npos) {
        // 100px <= width < 300px
        std::vector<std::string_view> operands;
        std::vector<std::string_view> operators;
        while(true) {
            const auto position = std::min(input.find_first_of("<>="), input.length());
            auto operand = input.substr(0, position);
            stripLeadingAndTrailingSpaces(operand);
            operands.push_back(operand);
            input.remove_prefix(position);
            if(input.empty())
                break;
            const size_t length = input.length() > 1 && input[1] == '=' ? 2 : 1;
            operators.push_back(input.substr(0, length));
            input.remove_prefix(length);
        }

        for(size_t i = 0; i < operators.size(); ++i) {
            const auto first = valueOf(operands[i]) ? valueOf(operands[i]) : parseMediaValue(operands[i]);
            const auto second = valueOf(operands[i + 1]) ? valueOf(operands[i + 1]) : parseMediaValue(operands[i + 1]);
            if(!first || !second)
                return std::nullopt;
            const auto op = operators[i];
            if(!(op == "<" ? *first < *second : op == "<=" ? *first <= *second : op == ">" ? *first > *second : op == ">=" ? *first >= *second : *first == *second)) {
                return false;
            }
        }

        return true;
    }

    const auto colon = input.find(':');
    auto name = input.substr(0, colon);
    stripLeadingAndTrailingSpaces(name);
    if(colon == std::string_view::npos) {
        if(const auto value = valueOf(name))
            return *value != 0.f;
        static const std::string_view present[] = {"prefers-color-scheme", "orientation", "hover", "any-hover", "pointer", "any-pointer", "color-gamut", "scan", "update", "overflow-block", "dynamic-range", "scripting"};
        return std::find(std::begin(present), std::end(present), name) != std::end(present);
    }

    auto value = input.substr(colon + 1);
    stripLeadingAndTrailingSpaces(value);
    static const std::pair<std::string_view, std::string_view> fixed[] = {
        {"prefers-reduced-motion", "no-preference"}, {"prefers-contrast", "no-preference"}, {"prefers-reduced-transparency", "no-preference"}, {"prefers-reduced-data", "no-preference"},
        {"forced-colors", "none"}, {"inverted-colors", "none"}, {"hover", "hover"}, {"any-hover", "hover"}, {"pointer", "fine"}, {"any-pointer", "fine"}, {"color-gamut", "srgb"},
        {"display-mode", "browser"}, {"scan", "progressive"}, {"update", "fast"}, {"dynamic-range", "standard"}, {"scripting", "none"}, {"overflow-block", "scroll"}
    };

    if(name == "prefers-color-scheme")
        return value == (media.isDark ? "dark" : "light");
    if(name == "orientation")
        return value == (media.width > media.height ? "landscape" : "portrait");
    for(const auto& [feature, word] : fixed) {
        if(name == feature) {
            return value == word;
        }
    }

    const auto number = parseMediaValue(value);
    for(std::string_view prefix : {"min-", "max-", ""}) {
        if(name.substr(0, prefix.length()) != prefix)
            continue;
        const auto current = valueOf(name.substr(prefix.length()));
        if(current && number)
            return prefix == "min-" ? *current >= *number : prefix == "max-" ? *current <= *number : std::abs(*current - *number) < 1e-3f;
    }

    return std::nullopt;
}

// A condition of @media, @supports or @container, with "and", "or" and "not". What is not known is neither true nor false.
template<typename Match>
static std::optional<bool> matchCondition(std::string_view input, const Match& match, int depth = 0)
{
    constexpr int kMaxDepth = 32;
    if(depth > kMaxDepth)
        return std::nullopt;
    std::optional<bool> result;
    auto isFirst = true, isNegated = false, isOr = false;
    while(skipOptionalSpaces(input)) {
        size_t length = 0;
        while(length < input.length() && IS_CSS_NAMECHAR(input[length]))
            ++length;
        const auto word = toLowercase(input.substr(0, length));
        if(length > 0 && (length == input.length() || input[length] != '(' || word == "and" || word == "or" || word == "not")) {
            input.remove_prefix(length);
            if(word == "not")
                isNegated = !isNegated;
            else if(word == "or")
                isOr = true;
            else if(word != "and" && word != "only") {
                const auto type = word == "all" || word == "screen";
                result = isFirst ? type : result.value_or(false) && type;
                if(isNegated && isFirst) {
                    // "not" is for the whole of the query.
                    const auto rest = matchCondition(input, match, depth + 1);
                    return !(type && (!skipOptionalSpaces(input) || rest.value_or(false)));
                }

                isFirst = false;
            }

            continue;
        }

        if(input[length] != '(')
            return std::nullopt;
        const auto end = closingParenthesis(input, length);
        if(end == std::string_view::npos)
            return std::nullopt;
        auto inside = input.substr(length + 1, end - length - 1);
        input.remove_prefix(end + 1);
        skipOptionalSpaces(inside);
        const auto isGroup = length == 0 && !inside.empty() && (inside.front() == '(' || toLowercase(inside.substr(0, 4)) == "not ");
        auto value = isGroup ? matchCondition(inside, match, depth + 1) : match(word, inside);
        if(isNegated && value)
            value = !*value;
        isNegated = false;
        if(isFirst)
            result = value;
        else if(isOr)
            result = result.value_or(false) || value.value_or(false);
        else
            result = result.value_or(false) && value.value_or(false);
        isFirst = false;
    }

    return result;
}

static bool matchMedia(std::string_view input, const CssMedia& media)
{
    stripLeadingAndTrailingSpaces(input);
    if(input.empty())
        return true;
    for(auto query : splitCss(input, ',')) {
        if(matchCondition(query, [&](std::string_view, std::string_view feature) { return matchMediaFeature(feature, media); }).value_or(false)) {
            return true;
        }
    }

    return false;
}

static bool matchSupports(std::string_view input)
{
    return matchCondition(input, [](std::string_view function, std::string_view inside) -> std::optional<bool> {
        if(function == "selector") {
            SelectorList selectors;
            return parseSelectors(inside, selectors) && inside.empty();
        }

        Declaration declaration;
        return function.empty() && parseDeclaration(inside, declaration);
    }).value_or(false);
}

void CssStyleSheet::parseAtRule(std::string_view& input, const std::string& parent, const std::string& layer, int depth)
{
    auto rest = input;
    std::string name;
    readCSSIdentifier(rest, name);
    name = toLowercase(name);
    if(name == "keyframes" || name == "-webkit-keyframes") {
        std::string animation;
        std::vector<KeyframeRule> frames;
        if(parseKeyframes(rest, animation, frames)) {
            keyframes[animation] = std::move(frames);
            input = rest;
            return;
        }
    }

    const auto end = findOutside(rest, "{;}");
    auto prelude = rest.substr(0, end);
    stripLeadingAndTrailingSpaces(prelude);
    rest.remove_prefix(end);
    const auto innerLayer = [&](std::string_view layerName) { return layer.empty() ? std::string(layerName) : layer + '.' + std::string(layerName); };
    if(!skipDelimiter(rest, '{')) {
        skipDelimiter(rest, ';');
        input = rest;
        if(name == "layer") {
            for(auto item : splitCss(prelude, ','))
                layerIndex(innerLayer(item));
        }

        return;
    }

    const auto block = takeBlock(rest);
    input = rest;
    auto parseInside = [&](const std::string& selectors, const std::string& insideLayer) {
        if(parent.empty())
            parseRules(block, selectors, insideLayer, depth + 1);
        else {
            parseBlock(block, parent, insideLayer, depth + 1);
        }
    };

    if(name == "media") {
        if(matchMedia(prelude, media))
            parseInside(parent, layer);
    } else if(name == "supports") {
        if(matchSupports(prelude))
            parseInside(parent, layer);
    } else if(name == "layer") {
        const auto inner = innerLayer(prelude.empty() ? "." + std::to_string(layers.size()) : std::string(prelude));
        layerIndex(inner);
        parseInside(parent, inner);
    } else if(name == "scope" && parent.empty()) {
        const auto close = prelude.empty() || prelude.front() != '(' ? std::string_view::npos : closingParenthesis(prelude, 0);
        parseRules(block, close == std::string_view::npos ? std::string(":root") : std::string(prelude.substr(1, close - 1)), layer, depth + 1);
    } else if(name == "font-face" || name == "property") {
        std::map<std::string, std::string> descriptors;
        auto inside = block;
        while(skipOptionalSpaces(inside)) {
            const auto length = findOutside(inside, ";");
            auto item = inside.substr(0, length);
            inside.remove_prefix(std::min(length + 1, inside.length()));
            std::string descriptor;
            if(readCSSIdentifier(item, descriptor) && (skipOptionalSpaces(item), skipDelimiter(item, ':'))) {
                stripLeadingAndTrailingSpaces(item);
                descriptors[toLowercase(descriptor)].assign(item);
            }
        }

        if(name == "font-face") {
            fontFaces.push_back(std::move(descriptors));
        } else if(auto it = descriptors.find("initial-value"); it != descriptors.end() && isVariableName(prelude)) {
            Declaration declaration;
            declaration.specificity = 0;
            declaration.variable.assign(prelude);
            declaration.value = it->second;
            initialValues.push_back(std::move(declaration));
        }
    }
}

// What is inside the braces of a rule: declarations and other rules.
void CssStyleSheet::parseBlock(std::string_view input, const std::string& selectors, const std::string& layer, int depth)
{
    constexpr int kMaxDepth = 24;
    constexpr size_t kMaxSelector = 1 << 14; // the ones inside others can grow without end
    if(depth > kMaxDepth || selectors.length() > kMaxSelector)
        return;
    DeclarationList declarations;
    while(skipOptionalSpaces(input)) {
        if(skipDelimiter(input, ';'))
            continue;
        if(skipDelimiter(input, '@')) {
            addRule(selectors, declarations, layer);
            parseAtRule(input, selectors, layer, depth);
            continue;
        }

        const auto end = findOutside(input, ";{}");
        const auto item = input.substr(0, end);
        const auto isRule = end < input.length() && input[end] == '{' && item.substr(0, 2) != "--";
        if(isRule) {
            addRule(selectors, declarations, layer);
            input.remove_prefix(end + 1);
            parseBlock(takeBlock(input), nestedSelector(item, selectors), layer, depth + 1);
            continue;
        }

        const auto length = std::max<size_t>(1, valueLength(input));
        Declaration declaration;
        if(parseDeclaration(input.substr(0, length), declaration))
            declarations.push_back(std::move(declaration));
        input.remove_prefix(length);
    }

    addRule(selectors, declarations, layer);
}

void CssStyleSheet::parseRules(std::string_view input, const std::string& parent, const std::string& layer, int depth)
{
    constexpr int kMaxDepth = 24;
    if(depth > kMaxDepth)
        return;
    while(skipOptionalSpaces(input)) {
        if(skipDelimiter(input, '@')) {
            parseAtRule(input, parent, layer, depth);
            continue;
        }

        if(skipString(input, "<!--") || skipString(input, "-->") || skipDelimiter(input, '}') || skipDelimiter(input, ';'))
            continue;
        const auto end = findOutside(input, "{");
        if(end == input.length())
            break;
        const auto selectors = input.substr(0, end);
        input.remove_prefix(end + 1);
        parseBlock(takeBlock(input), nestedSelector(selectors, parent), layer, depth + 1);
    }
}

CssParser::CssParser(const CssMedia& media)
    : m_sheet(std::make_unique<CssStyleSheet>())
{
    m_sheet->media = media;
}

CssParser::~CssParser() = default;

const std::vector<std::map<std::string, std::string>>& CssParser::fontFaces() const
{
    return m_sheet->fontFaces;
}

std::map<std::string, std::vector<KeyframeRule>>& CssParser::keyframes()
{
    return m_sheet->keyframes;
}

void CssParser::parse(std::string_view input)
{
    m_sheet->parseRules(input, std::string(), std::string(), 0);
}

static void applyDeclarations(const DeclarationList& declarations, SVGElement* element)
{
    for(const auto& declaration : declarations) {
        if(declaration.variable.empty())
            element->setStyle(declaration.specificity, declaration.id, declaration.value);
        else {
            element->setVariable(declaration.specificity, declaration.variable, declaration.value);
        }
    }
}

void CssParser::apply(SVGElement* root) const
{
    applyDeclarations(m_sheet->initialValues, root);
    auto rules = m_sheet->rules;
    std::sort(rules.begin(), rules.end());
    // First all are found and then changed, because the styles are kept with the attributes, which can be chosen by their value.
    SelectorMatcher matcher;
    std::vector<std::pair<SVGElement*, const Rule*>> matches;
    root->transverse([&](SVGElement* element) {
        for(const auto& rule : rules) {
            if(!rule.selector.back().hasPseudoElement && matcher.match(rule.selector, element)) {
                matches.emplace_back(element, &rule);
            }
        }
    });

    for(const auto& [element, rule] : matches) {
        applyDeclarations(*rule->declarations, element);
    }
}

std::vector<SVGElement*> querySelectors(SVGElement* root, std::string_view input)
{
    SelectorList selectors;
    std::vector<SVGElement*> elements;
    stripLeadingAndTrailingSpaces(input);
    if(!parseSelectors(input, selectors) || !input.empty())
        return elements;
    SelectorMatcher matcher;
    root->transverse([&](SVGElement* element) {
        if(std::any_of(selectors.begin(), selectors.end(), [&](const auto& selector) { return matcher.match(selector, element); })) {
            elements.push_back(element);
        }
    });

    return elements;
}

void parseInlineStyle(std::string_view input, SVGElement* element, int baseSpecificity)
{
    std::string name;
    skipOptionalSpaces(input);
    while(!input.empty()) {
        auto value = input.substr(0, valueLength(input));
        input.remove_prefix(value.length());
        if(readCSSIdentifier(value, name) && (skipOptionalSpaces(value), skipDelimiter(value, ':'))) {
            const auto specificity = removeImportant(value) ? 0x1000 : baseSpecificity;
            const auto id = csspropertyid(toLowercase(name));
            if(isVariableName(name))
                element->setVariable(specificity, name, std::string(value));
            else if(id != PropertyID::Unknown) {
                element->setStyle(specificity, id, std::string(value));
            }
        }

        if(!input.empty())
            input.remove_prefix(1);
        skipOptionalSpaces(input);
    }
}

void removeStyleComments(std::string& value)
{
    auto start = value.find("/*");
    while(start != std::string::npos) {
        auto end = value.find("*/", start + 2);
        value.erase(start, end == std::string::npos ? end : end - start + 2);
        start = value.find("/*");
    }
}

} // namespace lunasvg
