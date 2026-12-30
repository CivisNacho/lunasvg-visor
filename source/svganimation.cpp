#include "svganimation.h"
#include "cssvalue.h"
#include "htmlelement.h"
#include "svggeometryelement.h"
#include "svglayoutstate.h"
#include "svgparserutils.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace lunasvg {

constexpr double kIndefinite = std::numeric_limits<double>::infinity();

// Seconds, from 1.5s, 200ms, 02:30 or 1h.
static std::optional<double> parseClock(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    const auto isNegative = !input.empty() && input.front() == '-';
    if(isNegative || (!input.empty() && input.front() == '+'))
        input.remove_prefix(1);
    skipOptionalSpaces(input);
    double time = 0.0;
    do {
        double value = 0.0;
        if(!parseNumber(input, value))
            return std::nullopt;
        time = time * 60.0 + value;
    } while(skipDelimiter(input, ':'));
    if(input == "ms")
        time /= 1000.0;
    else if(input == "min")
        time *= 60.0;
    else if(input == "h")
        time *= 3600.0;
    else if(!input.empty() && input != "s")
        return std::nullopt;
    return isNegative ? -time : time;
}

AnimationEasing AnimationEasing::parse(std::string_view input)
{
    static const struct {
        std::string_view name;
        AnimationEasing easing;
    } names[] = {
        {"linear", {}},
        {"ease-in", {Type::Cubic, {0.42f, 0.f, 1.f, 1.f}}},
        {"ease-out", {Type::Cubic, {0.f, 0.f, 0.58f, 1.f}}},
        {"ease-in-out", {Type::Cubic, {0.42f, 0.f, 0.58f, 1.f}}},
        {"step-start", {Type::Steps, {1.f, 1.f, 0.f}}},
        {"step-end", {Type::Hold, {}}}
    };

    for(const auto& item : names) {
        if(item.name == input) {
            return item.easing;
        }
    }

    AnimationEasing easing{Type::Cubic, {0.25f, 0.1f, 0.25f, 1.f}}; // ease
    if(skipString(input, "cubic-bezier(")) {
        for(auto& value : easing.values) {
            skipSeparators(input);
            parseNumber(input, value);
        }

        easing.values[0] = std::clamp(easing.values[0], 0.f, 1.f);
        easing.values[2] = std::clamp(easing.values[2], 0.f, 1.f);
    } else if(skipString(input, "steps(")) {
        easing = {Type::Steps, {1.f, 0.f, 1.f}};
        skipOptionalSpaces(input);
        parseNumber(input, easing.values[0]);
        easing.values[0] = std::max(1.f, std::floor(easing.values[0]));
        const auto has = [&](std::string_view word) { return input.find(word) != std::string_view::npos; };
        easing.values[1] = has("start") || has("both") ? 1.f : 0.f;
        easing.values[2] = has("start") || has("none") ? 0.f : 1.f;
    } else if(skipString(input, "linear(")) {
        easing = {};
    }

    return easing;
}

float AnimationEasing::at(float time) const
{
    if(type == Type::Linear)
        return time;
    if(type == Type::Hold)
        return time < 1.f ? 0.f : 1.f;
    if(type == Type::Steps) {
        const auto count = std::max(1.f, values[0] - 1.f + values[1] + values[2]);
        return std::min(count, std::floor(time * values[0]) + values[1]) / count;
    }

    if(time <= 0.f || time >= 1.f)
        return time;
    const auto curve = [](float a, float b, float t) { return ((1.f + 3.f * a - 3.f * b) * t + 3.f * b - 6.f * a) * t * t + 3.f * a * t; };
    auto low = 0.f;
    auto high = 1.f;
    for(int i = 0; i < 24; ++i) {
        const auto middle = (low + high) / 2.f;
        (curve(values[0], values[2], middle) < time ? low : high) = middle;
    }

    return curve(values[1], values[3], low);
}

// The values are combined as text, number by number, so that it works for all: lengths, lists, paths, transforms…
struct ValueToken {
    std::string text; // the unit, if it is a number
    float number = 0.f;
    bool isNumber = false;
    bool isFlag = false; // of an arc
};

static std::vector<ValueToken> splitValue(std::string_view input, PropertyID id)
{
    std::vector<ValueToken> tokens;
    const auto isPath = id == PropertyID::D;
    char command = 0;
    int argument = 0;
    while(skipSeparators(input)) {
        ValueToken token;
        const auto first = input.front();
        auto rest = input;
        if(isPath && (command == 'a' || command == 'A') && (argument % 7 == 3 || argument % 7 == 4) && IS_NUM(first)) {
            token.number = first == '0' ? 0.f : 1.f;
            token.isNumber = token.isFlag = true;
            input.remove_prefix(1);
            ++argument;
        } else if(parseNumber(rest, token.number)) {
            input = rest;
            token.isNumber = true;
            ++argument;
            while(!isPath && !input.empty() && (IS_ALPHA(input.front()) || input.front() == '%')) {
                token.text += input.front();
                input.remove_prefix(1);
            }

            const auto degrees = token.text == "turn" ? 360.f : token.text == "rad" ? 57.29578f : token.text == "grad" ? 0.9f : 0.f;
            if(degrees > 0.f) {
                token.number *= degrees;
                token.text = "deg";
            }
        } else {
            size_t count = 1;
            if(isPath) {
                command = first;
                argument = 0;
            } else if(first == '"' || first == '\'') {
                count = input.find(first, 1);
            } else if(input.compare(0, 4, "url(") == 0) {
                count = input.find(')');
            } else if(IS_ALPHA(first) || first == '#' || first == '-') {
                while(count < input.length() && (IS_ALPHA(input[count]) || IS_NUM(input[count]) || input[count] == '-' || input[count] == '_'))
                    ++count;
                if(count == input.length() || input[count] != '(') {
                    --count;
                }
            } else {
                count = 0;
            }

            count = count < input.length() ? count + 1 : input.length();
            if(isPath)
                count = 1;
            token.text.assign(input.substr(0, count));
            input.remove_prefix(count);
        }

        tokens.push_back(std::move(token));
    }

    return tokens;
}

static std::string joinValue(const std::vector<ValueToken>& tokens)
{
    std::string output;
    for(const auto& token : tokens) {
        if(!output.empty())
            output += ' ';
        if(token.isNumber) {
            char buffer[64];
            const auto number = std::isfinite(token.number) ? token.number : 0.f;
            output.append(buffer, std::snprintf(buffer, sizeof(buffer), "%.*f", token.isFlag ? 0 : 5, token.isFlag && number > 0.f ? 1.f : number));
        }

        output += token.text;
    }

    return output;
}

// The same functions or numbers, with the values that do nothing.
static std::vector<ValueToken> neutralValue(std::vector<ValueToken> tokens)
{
    std::string_view function;
    int argument = 0;
    for(auto& token : tokens) {
        if(!token.isNumber) {
            function = token.text;
            argument = 0;
            continue;
        }

        const auto isScale = function.compare(0, 5, "scale") == 0 || function == "brightness(" || function == "contrast(" || function == "saturate(" || function == "opacity(";
        token.number = isScale || (function == "matrix(" && argument % 3 == 0 && argument < 4) ? token.text == "%" ? 100.f : 1.f : 0.f;
        ++argument;
    }

    return tokens;
}

// Leaves in both the same units, if they can be combined.
static bool matchValues(std::vector<ValueToken>& a, std::vector<ValueToken>& b)
{
    if(a.size() != b.size())
        return false;
    for(size_t i = 0; i < a.size(); ++i) {
        if(a[i].isNumber != b[i].isNumber)
            return false;
        if(a[i].text == b[i].text)
            continue;
        if(!a[i].isNumber)
            return false;
        if(a[i].number == 0.f || (a[i].text.empty() && b[i].text == "px"))
            a[i].text = b[i].text;
        else if(b[i].number == 0.f || (b[i].text.empty() && a[i].text == "px"))
            b[i].text = a[i].text;
        else {
            return false;
        }
    }

    return true;
}

constexpr bool isTransformProperty(PropertyID id)
{
    return id == PropertyID::Transform || id == PropertyID::GradientTransform || id == PropertyID::PatternTransform || id == PropertyID::Motion;
}

constexpr bool isColorProperty(PropertyID id)
{
    return id == PropertyID::Fill || id == PropertyID::Stroke || id == PropertyID::Color || id == PropertyID::Stop_Color || id == PropertyID::Flood_Color
        || id == PropertyID::Lighting_Color || id == PropertyID::Background_Color;
}

struct TransformParts {
    float x, y, angle, skew, scaleX, scaleY;
};

static TransformParts splitTransform(std::string_view input)
{
    SVGTransform property(PropertyID::Transform);
    property.parse(input);
    const auto& m = property.value().matrix();
    TransformParts parts{m.e, m.f, std::atan2(m.b, m.a), 0.f, std::hypot(m.a, m.b), 0.f};
    const auto c = std::cos(parts.angle);
    const auto s = std::sin(parts.angle);
    parts.scaleY = m.d * c - m.c * s;
    parts.skew = parts.scaleY == 0.f ? 0.f : (m.c * c + m.d * s) / parts.scaleY;
    return parts;
}

// a * x + b * y. Returns false if they have nothing in common, and then only one of them can be used.
static bool combineValues(PropertyID id, const std::string& a, const std::string& b, float x, float y, const Color& currentColor, std::string& output)
{
    if(a == b && x + y == 1.f) {
        output = a;
        return true;
    }

    if(isColorProperty(id)) {
        const auto first = parseCssColor(a);
        const auto second = parseCssColor(b);
        const auto isCurrent = [](const std::string& value) { return value == "currentColor" || value == "currentcolor"; };
        if((!first && !isCurrent(a)) || (!second && !isCurrent(b)))
            return false;
        const auto from = first.value_or(currentColor);
        const auto to = second.value_or(currentColor);
        const auto alpha = std::clamp(from.alphaF() * x + to.alphaF() * y, 0.f, 1.f);
        const auto mix = [&](float u, float v) {
            const auto value = alpha > 0.f ? (u * from.alphaF() * x + v * to.alphaF() * y) / alpha : 0.f;
            return static_cast<int>(std::clamp(value, 0.f, 1.f) * 255.f + 0.5f);
        };

        char buffer[64];
        output.assign(buffer, std::snprintf(buffer, sizeof(buffer), "rgba(%d,%d,%d,%.4f)", mix(from.redF(), to.redF()), mix(from.greenF(), to.greenF()), mix(from.blueF(), to.blueF()), alpha));
        return true;
    }

    auto first = splitValue(a, id);
    auto second = splitValue(b, id);
    const auto hasFunctions = isTransformProperty(id) || id == PropertyID::Filter;
    const auto isNeutral = [&](const std::vector<ValueToken>& tokens) { return tokens.empty() || (hasFunctions && tokens.size() == 1 && tokens[0].text == "none"); };
    if(isNeutral(first))
        first = neutralValue(second);
    else if(isNeutral(second))
        second = neutralValue(first);
    if(matchValues(first, second)) {
        for(size_t i = 0; i < first.size(); ++i)
            first[i].number = first[i].number * x + second[i].number * y;
        output = joinValue(first);
        return true;
    }

    if(!isTransformProperty(id))
        return false;
    const auto from = splitTransform(a);
    const auto to = splitTransform(b);
    const auto turn = std::remainder(to.angle - from.angle, 6.2831853f);
    const auto angle = from.angle * (x + y) + turn * y;
    const auto mix = [&](float u, float v) { return u * x + v * y; };
    const auto c = std::cos(angle);
    const auto s = std::sin(angle);
    const auto skew = mix(from.skew, to.skew);
    const auto scaleX = mix(from.scaleX, to.scaleX);
    const auto scaleY = mix(from.scaleY, to.scaleY);
    char buffer[256];
    output.assign(buffer, std::snprintf(buffer, sizeof(buffer), "matrix(%.6g %.6g %.6g %.6g %.6g %.6g)", c * scaleX, s * scaleX, (skew * c - s) * scaleY, (skew * s + c) * scaleY, mix(from.x, to.x), mix(from.y, to.y)));
    return true;
}

// How far a value is from another, for the ones that change at a constant speed.
static float valueDistance(PropertyID id, const std::string& a, const std::string& b)
{
    if(isColorProperty(id)) {
        const auto from = parseCssColor(a).value_or(Color::Black);
        const auto to = parseCssColor(b).value_or(Color::Black);
        return std::hypot(from.redF() - to.redF(), from.greenF() - to.greenF(), from.blueF() - to.blueF());
    }

    auto first = splitValue(a, id);
    auto second = splitValue(b, id);
    if(!matchValues(first, second))
        return 0.f;
    auto sum = 0.f;
    for(size_t i = 0; i < first.size(); ++i) {
        const auto difference = second[i].number - first[i].number;
        sum += difference * difference;
        if(first[i].isNumber && i > 0 && first[i - 1].text == "rotate(") {
            break;
        }
    }

    return std::sqrt(sum);
}

static bool isInheritedProperty(PropertyID id)
{
    switch(id) {
    case PropertyID::Clip_Rule:
    case PropertyID::Color:
    case PropertyID::Fill:
    case PropertyID::Fill_Opacity:
    case PropertyID::Fill_Rule:
    case PropertyID::Font_Size:
    case PropertyID::Letter_Spacing:
    case PropertyID::Stroke:
    case PropertyID::Stroke_Dasharray:
    case PropertyID::Stroke_Dashoffset:
    case PropertyID::Stroke_Linecap:
    case PropertyID::Stroke_Linejoin:
    case PropertyID::Stroke_Miterlimit:
    case PropertyID::Stroke_Opacity:
    case PropertyID::Stroke_Width:
    case PropertyID::Visibility:
    case PropertyID::Word_Spacing:
        return true;
    default:
        return false;
    }
}

// The one that a property has if nothing gives it.
static std::string initialValue(const SVGElement* element, PropertyID id)
{
    switch(id) {
    case PropertyID::Color:
    case PropertyID::Fill:
    case PropertyID::Flood_Color:
    case PropertyID::Stop_Color:
        return "black";
    case PropertyID::Lighting_Color:
        return "white";
    case PropertyID::Background_Color:
        return "transparent";
    case PropertyID::Stroke:
    case PropertyID::Stroke_Dasharray:
    case PropertyID::Filter:
        return "none";
    case PropertyID::Fill_Opacity:
    case PropertyID::Flood_Opacity:
    case PropertyID::Opacity:
    case PropertyID::Stop_Opacity:
    case PropertyID::Stroke_Opacity:
    case PropertyID::Stroke_Width:
        return "1";
    case PropertyID::Font_Size:
        return "16";
    case PropertyID::Width:
    case PropertyID::Height:
        return element->id() == ElementID::Svg ? "100%" : "0";
    case PropertyID::Visibility:
        return "visible";
    case PropertyID::Display:
        return "inline";
    default:
        return emptyString;
    }
}

static std::string inheritedValue(const SVGElement* element, PropertyID id)
{
    if(isInheritedProperty(id)) {
        for(auto parent = element->parentElement(); parent; parent = parent->parentElement()) {
            if(auto attribute = parent->findAttribute(id); attribute && attribute->value() != "inherit") {
                return attribute->value();
            }
        }
    }

    return initialValue(element, id);
}

SVGAnimations::SVGAnimations(SVGRootElement* rootElement)
    : m_rootElement(rootElement)
{
}

SVGAnimations::~SVGAnimations()
{
    for(auto node : m_nodes) {
        delete node;
    }
}

AnimationNode* SVGAnimations::addNode(std::string_view name, SVGElement* parent)
{
    if(name == "mpath") {
        // It is inside an <animateMotion>, which is the last one.
        return m_nodes.empty() || m_nodes.back()->name != "animateMotion" ? nullptr : m_nodes.back();
    }

    m_nodes.push_back(new AnimationNode{std::string(name), parent, {}});
    return m_nodes.back();
}

void SVGAnimations::setKeyframes(const std::string& name, std::vector<KeyframeRule> rules)
{
    m_keyframes[name] = std::move(rules);
}

void SVGAnimations::add(SVGElement* element, PropertyID id, Animation animation)
{
    const auto [it, isNew] = m_slotOf.emplace(std::make_pair(element, id), m_slots.size());
    if(isNew)
        m_slots.push_back({id, {}, {}});
    auto& slot = m_slots[it->second];
    if(isNew) {
        auto base = element->findAttribute(id);
        slot.targets.push_back({element, base ? std::optional(*base) : std::nullopt, std::nullopt});
    }

    slot.animations.push_back(static_cast<int>(m_animations.size()));
    m_animations.push_back(std::move(animation));
}

void SVGAnimations::addClone(const SVGElement* element, SVGElement* clone)
{
    std::vector<std::pair<PropertyID, size_t>> slots;
    for(auto it = m_slotOf.lower_bound({element, PropertyID::Unknown}); it != m_slotOf.end() && it->first.first == element; ++it)
        slots.emplace_back(it->first.second, it->second);
    for(const auto& [id, index] : slots) {
        auto base = clone->findAttribute(id);
        m_slots[index].targets.push_back({clone, base ? std::optional(*base) : std::nullopt, std::nullopt});
        m_slotOf.emplace(std::make_pair(clone, id), index);
    }
}

void SVGAnimations::addFromStyle(SVGElement* element, const SVGVariables& variables, bool isDark)
{
    const auto names = splitCss(element->getAttribute(PropertyID::Animation_Name), ',');
    for(size_t i = 0; i < names.size(); ++i) {
        auto it = m_keyframes.find(names[i]);
        if(it == m_keyframes.end())
            continue;
        const auto option = [&](PropertyID id) {
            const auto values = splitCss(element->getAttribute(id), ',');
            return values.empty() ? std::string_view() : values[i % values.size()];
        };

        Animation model;
        const auto easing = AnimationEasing::parse(option(PropertyID::Animation_Timing_Function));
        model.isStyle = true;
        model.duration = std::max(0.0, parseClock(option(PropertyID::Animation_Duration)).value_or(0.0));
        const auto delay = parseClock(option(PropertyID::Animation_Delay)).value_or(0.0);
        model.begins.push_back({delay, -1, false});
        auto count = 1.0;
        auto countOption = option(PropertyID::Animation_Iteration_Count);
        if(countOption == "infinite")
            count = kIndefinite;
        else
            parseNumber(countOption, count);
        model.activeDuration = model.duration > 0.0 ? model.duration * std::max(0.0, count) : 0.0;
        const auto direction = option(PropertyID::Animation_Direction);
        model.isReversed = direction == "reverse" || direction == "alternate-reverse";
        model.isAlternate = direction == "alternate" || direction == "alternate-reverse";
        const auto fill = option(PropertyID::Animation_Fill_Mode);
        model.staysBefore = fill == "backwards" || fill == "both";
        model.staysAfter = fill == "forwards" || fill == "both";
        model.isPaused = option(PropertyID::Animation_Play_State) == "paused";

        std::map<PropertyID, std::vector<Keyframe>> properties;
        for(const auto& rule : it->second) {
            auto ruleEasing = easing;
            for(const auto& [id, value] : rule.declarations) {
                if(id == PropertyID::Animation_Timing_Function) {
                    ruleEasing = AnimationEasing::parse(value);
                }
            }

            for(const auto& [name, declared] : rule.declarations) {
                auto value = declared;
                if(name == PropertyID::Animation_Timing_Function || (value.find("var(--") != std::string::npos && !resolveVariables(value, variables)))
                    continue;
                resolveSchemes(value, isDark);
                simplifyMath(value);
                const auto id = geometryProperty(element, name, value);
                for(auto offset : rule.offsets) {
                    properties[id].push_back({offset, value, ruleEasing});
                }
            }
        }

        for(auto& [id, frames] : properties) {
            std::stable_sort(frames.begin(), frames.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
            for(size_t n = 1; n < frames.size();) {
                if(frames[n - 1].offset == frames[n].offset)
                    frames.erase(frames.begin() + n - 1); // the last one wins
                else {
                    ++n;
                }
            }

            if(frames.front().offset > 0.f)
                frames.insert(frames.begin(), {0.f, emptyString, easing});
            if(frames.back().offset < 1.f)
                frames.push_back({1.f, emptyString, easing});
            auto animation = model;
            animation.frames = std::move(frames);
            add(element, id, std::move(animation));
        }
    }
}

std::vector<SVGAnimations::Trigger> SVGAnimations::parseTriggers(std::string_view input, const std::map<std::string, int, std::less<>>& ids, const SVGElement* element) const
{
    std::vector<Trigger> triggers;
    for(auto item : splitCss(input, ';')) {
        if(auto offset = parseClock(item)) {
            triggers.push_back({*offset, -1, false});
            continue;
        }

        // The start or the end of another one, and perhaps some time more or less.
        for(auto isEnd : {false, true}) {
            const std::string_view event(isEnd ? ".end" : ".begin");
            const auto position = item.rfind(event);
            if(position == std::string_view::npos)
                continue;
            auto rest = item.substr(position + event.length());
            const auto offset = skipOptionalSpaces(rest) ? parseClock(rest) : 0.0;
            if(auto it = ids.find(item.substr(0, position)); it != ids.end() && offset) {
                triggers.push_back({*offset, it->second, isEnd});
            }
        }

        // A click is all that can be done here, and it counts as the rest of what a mouse does, like a finger on a screen.
        static const std::string_view events[] = {"click", "mousedown", "mouseup", "mouseover", "mouseenter", "mousemove", "focus", "focusin", "activate", "DOMActivate", "mouseout", "mouseleave", "blur", "focusout"};
        for(const auto& event : events) {
            const auto position = item.rfind(event);
            if(position == std::string_view::npos || (position > 0 && item[position - 1] != '.'))
                continue;
            auto rest = item.substr(position + event.length());
            const auto offset = skipOptionalSpaces(rest) ? parseClock(rest) : 0.0;
            const auto source = position == 0 ? element : m_rootElement->getElementById(item.substr(0, position - 1));
            if(source && offset) {
                triggers.push_back({*offset, -1, false, source, &event >= std::end(events) - 4});
            }
        }
    }

    return triggers;
}

void SVGAnimations::addFromNodes()
{
    struct Source {
        SVGElement* element;
        PropertyID id;
        const AnimationNode* node;
    };

    std::vector<Source> sources;
    std::map<std::string, int, std::less<>> ids;
    const auto first = static_cast<int>(m_animations.size());
    for(auto node : m_nodes) {
        const auto option = [&](std::string_view name) -> const std::string& {
            auto it = node->attributes.find(name);
            return it == node->attributes.end() ? emptyString : it->second;
        };

        auto element = node->parent;
        const std::string_view href(option("href"));
        if(!href.empty())
            element = href.front() == '#' ? m_rootElement->getElementById(href.substr(1)) : nullptr;
        if(element == nullptr)
            continue;
        const auto isMotion = node->name == "animateMotion";
        const auto isTransform = node->name == "animateTransform";
        const auto isSet = node->name == "set";
        std::string_view name(option("attributeName"));
        stripLeadingAndTrailingSpaces(name);
        const auto id = isMotion ? PropertyID::Motion : propertyid(name);
        if(id == PropertyID::Unknown || id == PropertyID::Id || id == PropertyID::Class || id == PropertyID::Style || (isTransformProperty(id) && !isMotion && !isTransform && !isSet))
            continue;

        std::vector<std::string> values;
        Animation animation;
        for(auto value : splitCss(option("values"), ';'))
            values.emplace_back(value);
        const auto& from = option("from");
        const auto& to = option("to");
        const auto& by = option("by");
        animation.isTransform = isTransform;
        animation.isAdditive = option("additive") == "sum";
        if(isSet) {
            values = {to};
        } else if(values.empty()) {
            if(!to.empty()) {
                values = {from, to};
            } else if(!by.empty()) {
                animation.isAdditive |= from.empty();
                values = {from, by};
            } else if(!isMotion || (option("path").empty() && option("mpath").empty())) {
                continue;
            }
        }

        const auto isBy = !isSet && option("values").empty() && to.empty() && !by.empty() && !from.empty();
        if(isTransform) {
            const auto& type = option("type").empty() ? std::string("translate") : option("type");
            const auto isScale = type == "scale";
            const size_t count = type == "rotate" ? 3 : type == "translate" || isScale ? 2 : 1;
            for(auto& value : values) {
                auto numbers = splitValue(value, id);
                ValueToken missing;
                missing.isNumber = true;
                missing.number = isScale && !numbers.empty() ? numbers[0].number : isScale ? 1.f : 0.f;
                numbers.resize(count, missing);
                value = type + "( " + joinValue(numbers) + " )";
            }
        }

        if(isBy)
            combineValues(isMotion ? PropertyID::Points : id, values[0], values[1], 1.f, 1.f, Color::Black, values[1]);

        // What each value lasts.
        auto mode = option("calcMode");
        if(mode.empty())
            mode = isMotion ? "paced" : "linear";
        std::vector<float> offsets;
        for(auto item : splitCss(option("keyTimes"), ';')) {
            float offset = 0.f;
            parseNumber(item, offset);
            offsets.push_back(offset);
        }

        if(isMotion) {
            Path path;
            const auto& target = option("mpath");
            const auto isPath = !target.empty() || !option("path").empty();
            std::vector<float> points;
            for(auto item : splitCss(option("keyPoints"), ';')) {
                float point = 0.f;
                parseNumber(item, point);
                points.push_back(point);
            }

            if(!target.empty()) {
                auto shape = target.front() == '#' ? m_rootElement->getElementById(std::string_view(target).substr(1)) : nullptr;
                if(shape == nullptr || !shape->isGeometryElement())
                    continue;
                static_cast<SVGGeometryElement*>(shape)->updateShape(path);
            } else if(isPath) {
                path.parse(option("path").data(), option("path").length());
            } else {
                std::string data;
                for(const auto& value : values)
                    data += (data.empty() ? "M" : "L") + (value.empty() ? std::string("0,0") : value);
                if(points.empty() && mode != "paced") {
                    // Each point is one of the values.
                    auto length = 0.f;
                    points.push_back(0.f);
                    for(size_t i = 1; i < values.size(); ++i)
                        points.push_back(length += valueDistance(PropertyID::Points, values[i - 1].empty() ? "0,0" : values[i - 1], values[i]));
                    for(auto& point : points) {
                        point = length > 0.f ? point / length : 0.f;
                    }
                }

                path.parse(data.data(), data.length());
            }

            if(path.isNull())
                continue;
            animation.path = std::make_shared<PathMeasure>(path);
            const auto& rotate = option("rotate");
            animation.followsPath = rotate.compare(0, 4, "auto") == 0;
            if(animation.followsPath)
                animation.rotation = rotate == "auto-reverse" ? 180.f : 0.f;
            else if(std::string_view input(rotate); !input.empty())
                parseNumber(input, animation.rotation);
            if(points.empty() || mode == "paced") {
                points = {0.f, 1.f};
                offsets.clear();
            }

            values.clear();
            for(auto point : points) {
                values.push_back(std::to_string(point));
            }
        }

        const auto valueId = isMotion ? PropertyID::Offset : id;
        const auto count = values.size();
        std::string unused;
        for(size_t i = 1; i < count && mode != "discrete"; ++i) {
            if(!values[i - 1].empty() && !combineValues(valueId, values[i - 1], values[i], 0.5f, 0.5f, Color::Black, unused)) {
                mode = "discrete";
            }
        }

        if(mode == "paced" && count > 2) {
            offsets.assign(1, 0.f);
            for(size_t i = 1; i < count; ++i)
                offsets.push_back(offsets.back() + valueDistance(valueId, values[i - 1], values[i]));
            const auto length = offsets.back();
            for(size_t i = 0; i < count; ++i) {
                offsets[i] = length > 0.f ? offsets[i] / length : i / (count - 1.f);
            }
        } else if(offsets.empty() || mode == "paced") {
            offsets.clear();
            for(size_t i = 0; i < count; ++i) {
                offsets.push_back(mode == "discrete" ? static_cast<float>(i) / count : count > 1 ? i / (count - 1.f) : 0.f);
            }
        }

        if(offsets.size() != count || !std::is_sorted(offsets.begin(), offsets.end()))
            continue;
        const auto splines = splitCss(option("keySplines"), ';');
        for(size_t i = 0; i < count; ++i) {
            AnimationEasing easing;
            if(mode == "discrete" || isSet) {
                easing.type = AnimationEasing::Type::Hold;
            } else if(mode == "spline" && i < splines.size()) {
                easing = AnimationEasing::parse("cubic-bezier(" + std::string(splines[i]) + ")");
            }

            animation.frames.push_back({offsets[i], values[i], easing});
        }

        const auto duration = parseClock(option("dur")).value_or(0.0);
        animation.duration = duration > 0.0 ? duration : kIndefinite;
        animation.activeDuration = animation.duration;
        const auto repeatDuration = parseClock(option("repeatDur"));
        double repeats = 0.0;
        std::string_view repeatCount(option("repeatCount"));
        stripLeadingAndTrailingSpaces(repeatCount);
        if(repeatCount == "indefinite")
            repeats = kIndefinite;
        else
            parseNumber(repeatCount, repeats);
        if(repeats > 0.0)
            animation.activeDuration = animation.duration * repeats;
        else if(repeatDuration || option("repeatDur") == "indefinite")
            animation.activeDuration = kIndefinite;
        if(repeatDuration && *repeatDuration > 0.0)
            animation.activeDuration = std::min(animation.activeDuration, *repeatDuration);
        animation.staysAfter = option("fill") == "freeze";
        animation.isCumulative = option("accumulate") == "sum";
        animation.restarts = option("restart") != "never";
        animation.restartsWhileActive = option("restart") != "whenNotActive";
        if(const auto& nodeId = option("id"); !nodeId.empty())
            ids.emplace(nodeId, static_cast<int>(m_animations.size()));
        sources.push_back({element, id, node});
        add(element, id, std::move(animation));
    }

    for(size_t i = 0; i < sources.size(); ++i) {
        const auto index = first + static_cast<int>(i);
        auto& attributes = sources[i].node->attributes;
        auto begin = attributes.find("begin");
        auto end = attributes.find("end");
        auto& animation = m_animations[index];
        animation.begins = parseTriggers(begin == attributes.end() ? "0" : std::string_view(begin->second), ids, sources[i].element);
        if(end != attributes.end())
            animation.ends = parseTriggers(end->second, ids, sources[i].element);
        for(const auto* triggers : {&animation.begins, &animation.ends}) {
            for(const auto& trigger : *triggers) {
                if(trigger.source >= 0) {
                    m_animations[trigger.source].dependents.push_back(index);
                }
            }
        }
    }
}

void SVGAnimations::restart()
{
    m_events.clear();
    for(size_t i = 0; i < m_animations.size(); ++i) {
        auto& animation = m_animations[i];
        animation.hasStarted = false;
        for(const auto& trigger : animation.begins) {
            if(trigger.source < 0 && !trigger.element) {
                m_events.insert({trigger.offset, true, static_cast<int>(i)});
            }
        }
    }

    m_events.insert(m_clicks.begin(), m_clicks.end());
}

// Something that others wait for is going to happen.
void SVGAnimations::schedule(int source, bool isEnd, double time)
{
    if(!std::isfinite(time))
        return;
    for(auto index : m_animations[source].dependents) {
        const auto& animation = m_animations[index];
        for(auto isBegin : {true, false}) {
            for(const auto& trigger : isBegin ? animation.begins : animation.ends) {
                if(trigger.source == source && trigger.isAfterEnd == isEnd) {
                    m_events.insert({time + trigger.offset, isBegin, index});
                }
            }
        }
    }
}

void SVGAnimations::process(const Event& event)
{
    auto& animation = m_animations[event.animation];
    const auto isActive = animation.hasStarted && event.time < animation.end;
    if(!event.isBegin) {
        if(isActive && event.time >= animation.begin) {
            animation.end = event.time;
            schedule(event.animation, true, event.time);
        }

        return;
    }

    if(animation.hasStarted && (event.time <= animation.begin || !animation.restarts || (isActive && !animation.restartsWhileActive)))
        return;
    animation.hasStarted = true;
    animation.begin = event.time;
    animation.end = event.time + animation.activeDuration;
    for(const auto& trigger : animation.ends) {
        if(trigger.source < 0 && !trigger.element && trigger.offset > animation.begin) {
            animation.end = std::min(animation.end, trigger.offset);
        }
    }

    schedule(event.animation, false, animation.begin);
    schedule(event.animation, true, animation.end);
}

// Puts in the value what the animation does to it. Returns false if it does nothing at this time.
bool SVGAnimations::apply(const Animation& animation, const Target& target, PropertyID id, std::string& value) const
{
    const auto now = animation.isPaused ? 0.0 : m_time;
    const auto begin = animation.isStyle ? animation.begins[0].offset : animation.begin;
    const auto end = animation.isStyle ? begin + animation.activeDuration : animation.end;
    if(animation.isStyle ? now < begin && !animation.staysBefore : !animation.hasStarted)
        return false;
    if(now >= end && !animation.staysAfter)
        return false;
    const auto time = std::clamp(now, begin, end) - begin;
    double iteration = 0.0;
    auto progress = 0.f;
    if(animation.duration == 0.0) {
        progress = now < begin ? 0.f : 1.f;
    } else if(std::isfinite(animation.duration)) {
        iteration = std::floor(time / animation.duration);
        progress = static_cast<float>(time / animation.duration - iteration);
        if(now >= end && iteration > 0.0 && progress < 1e-6f) {
            iteration -= 1.0;
            progress = 1.f;
        }
    }

    if(animation.isReversed != (animation.isAlternate && std::fmod(iteration, 2.0) >= 1.0))
        progress = 1.f - progress;
    const auto& frames = animation.frames;
    size_t index = 0;
    while(index + 1 < frames.size() && frames[index + 1].offset <= progress)
        ++index;
    if(index + 1 == frames.size() && index > 0 && frames[index].offset == 1.f)
        --index;
    const auto& from = frames[index];
    const auto& to = frames[std::min(index + 1, frames.size() - 1)];
    const auto part = to.offset > from.offset ? from.easing.at(std::min(1.f, (progress - from.offset) / (to.offset - from.offset))) : 0.f;

    std::string result;
    if(animation.path) {
        std::string_view first(from.value), last(to.value);
        auto start = 0.f, stop = 0.f;
        parseNumber(first, start);
        parseNumber(last, stop);
        const auto length = animation.path->length();
        Point point;
        auto angle = 0.f;
        animation.path->pointAt(std::clamp(start + (stop - start) * part, 0.f, 1.f) * length, point, angle);
        if(animation.isCumulative && iteration > 0.0) {
            Point last;
            auto unused = 0.f;
            animation.path->pointAt(length, last, unused);
            point.x += last.x * static_cast<float>(iteration);
            point.y += last.y * static_cast<float>(iteration);
        }

        char buffer[128];
        const auto rotation = animation.rotation + (animation.followsPath ? angle * 57.29578f : 0.f);
        result.assign(buffer, std::snprintf(buffer, sizeof(buffer), "translate(%.5f %.5f) rotate(%.5f)", point.x, point.y, rotation));
    } else {
        // The ones without a value are the one below.
        const auto& neutral = animation.isAdditive ? emptyString : value;
        const auto& first = from.value.empty() ? neutral : from.value;
        const auto& last = to.value.empty() ? neutral : to.value;
        std::string_view colorValue(target.element->getAttribute(PropertyID::Color));
        const auto inheritedColor = isColorProperty(id) && colorValue.empty() ? inheritedValue(target.element, PropertyID::Color) : std::string(colorValue);
        const auto currentColor = parseCssColor(inheritedColor).value_or(Color::Black);
        if(!combineValues(id, first, last, 1.f - part, part, currentColor, result))
            result = part < 0.5f ? first : last;
        if(animation.isCumulative && iteration > 0.0)
            combineValues(id, result, frames.back().value, 1.f, static_cast<float>(iteration), currentColor, result);
        if(animation.isAdditive && !animation.isTransform && !value.empty()) {
            combineValues(id, value, result, 1.f, 1.f, currentColor, result);
        }
    }

    if(animation.isAdditive && isTransformProperty(id) && !value.empty() && value != "none")
        value += ' ' + result;
    else
        value = std::move(result);
    return true;
}

static std::string computedValue(const SVGElement* element, PropertyID id)
{
    const auto attribute = element->findAttribute(id);
    return attribute && attribute->value() != "inherit" ? attribute->value() : inheritedValue(element, id);
}

// Whether a shape has a fill or a stroke. It can be clicked even if it is transparent.
static bool isPainted(const SVGElement* element, PropertyID id)
{
    const auto paint = computedValue(element, id);
    return paint.empty() ? id == PropertyID::Fill : paint != "none";
}

// The one on the top of the ones that are drawn in a place.
static const SVGElement* elementAt(const SVGElement* element, const Transform& parentTransform, const Point& point)
{
    if(element->isHiddenElement())
        return nullptr;
    const auto transform = parentTransform * element->localTransform();
    const auto& children = element->children();
    for(auto child = children.rbegin(); child != children.rend(); ++child) {
        if(const auto inner = toSVGElement(*child)) {
            if(const auto found = elementAt(inner, transform, point)) {
                return found;
            }
        }
    }

    const auto events = computedValue(element, PropertyID::Pointer_Events);
    if(events == "none" || element->isVisibilityHidden())
        return nullptr;
    if(element->isGeometryElement()) {
        // It is drawn in a single dot.
        const auto shape = static_cast<const SVGGeometryElement*>(element);
        const auto dot = Canvas::create(point.x - 0.5f, point.y - 0.5f, 1.f, 1.f);
        const auto isAll = events == "all" || events == "bounding-box";
        dot->setColor(Color::White);
        if(!shape->path().isNull() && (isAll || events == "fill" || events == "visibleFill" || isPainted(element, PropertyID::Fill)))
            dot->fillPath(shape->path(), shape->fill_rule(), transform);
        if(!shape->path().isNull() && (isAll || events == "stroke" || events == "visibleStroke" || isPainted(element, PropertyID::Stroke))) {
            auto strokeData = shape->strokeData();
            strokeData.setDashArray({}); // the gaps count too
            shape->strokeShape(*dot, transform, strokeData);
        }
        const auto pixel = plutovg_surface_get_data(dot->surface());
        return pixel && pixel[3] >= 128 ? element : nullptr;
    }

    const auto isBox = element->id() == ElementID::Text || element->id() == ElementID::Image || element->id() == ElementID::ForeignObject;
    return isBox && transform.mapRect(element->fillBoundingBox()).contains(point.x, point.y) ? element : nullptr;
}

bool SVGAnimations::isClickable() const
{
    auto waits = [](const auto& trigger) { return trigger.element != nullptr; };
    return std::any_of(m_animations.begin(), m_animations.end(), [&](const auto& animation) {
        return std::any_of(animation.begins.begin(), animation.begins.end(), waits) || std::any_of(animation.ends.begin(), animation.ends.end(), waits);
    });
}

void SVGAnimations::click(const Point& point)
{
    // What is inside another element counts as it, and so do the copies made by a <use>.
    auto isInside = [](const SVGElement* element, const SVGElement* target) {
        const auto& id = target->getAttribute(PropertyID::Id);
        while(element && element != target && (id.empty() || element->getAttribute(PropertyID::Id) != id))
            element = element->parentElement();
        return element != nullptr;
    };

    const auto clicked = elementAt(m_rootElement, Transform::Identity, point);
    for(size_t i = 0; i < m_animations.size(); ++i) {
        const auto& animation = m_animations[i];
        for(auto isBegin : {true, false}) {
            for(const auto& trigger : isBegin ? animation.begins : animation.ends) {
                if(trigger.element == nullptr)
                    continue;
                const auto isNow = isInside(clicked, trigger.element);
                if(trigger.isLeaving ? !isNow && isInside(m_clicked, trigger.element) : isNow) {
                    m_clicks.push_back({m_time + trigger.offset, isBegin, static_cast<int>(i)});
                    m_events.insert(m_clicks.back());
                }
            }
        }
    }

    m_clicked = clicked;
}

void SVGAnimations::forgetClicks()
{
    m_clicks.clear();
    m_clicked = nullptr;
    m_time = -1.0;
}

bool SVGAnimations::setTime(double time)
{
    constexpr int kMaxEvents = 100000; // the ones that start each other without lasting anything would never end
    if(m_time < 0.0 || time < m_time)
        restart();
    m_time = std::max(0.0, time);
    for(int count = 0; count < kMaxEvents && !m_events.empty() && m_events.begin()->time <= m_time; ++count) {
        const auto event = *m_events.begin();
        m_events.erase(m_events.begin());
        process(event);
    }

    auto isChanging = !m_events.empty();
    for(const auto& animation : m_animations) {
        const auto lasts = animation.isStyle ? !animation.isPaused && m_time < animation.begins[0].offset + animation.activeDuration : animation.hasStarted && m_time < animation.end;
        isChanging |= lasts && (std::isfinite(animation.duration) || std::isfinite(animation.end));
    }

    for(auto& slot : m_slots) {
        // The ones of the styles go last, and then the ones that have started later.
        auto order = slot.animations;
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const auto& first = m_animations[a];
            const auto& second = m_animations[b];
            return first.isStyle != second.isStyle ? second.isStyle : !first.isStyle && first.begin < second.begin;
        });

        for(auto& target : slot.targets) {
            constexpr int kImportant = 0x1000;
            if(target.base && target.base->specificity() >= kImportant)
                continue;
            auto value = target.base ? target.base->value() : inheritedValue(target.element, slot.id);
            auto isAnimated = false;
            for(auto index : order)
                isAnimated |= apply(m_animations[index], target, slot.id, value);
            if(isAnimated ? target.current == value : !target.current)
                continue;
            if(isAnimated) {
                target.current = value;
                target.element->replaceAttribute(slot.id, value, true);
            } else {
                target.current.reset();
                if(target.base)
                    value = target.base->value();
                else if(value = initialValue(target.element, slot.id); value.empty() && slot.id != PropertyID::D && slot.id != PropertyID::Points)
                    value = isTransformProperty(slot.id) ? "none" : "0";
                target.element->replaceAttribute(slot.id, value, target.base.has_value());
            }
        }
    }

    return isChanging;
}

} // namespace lunasvg
