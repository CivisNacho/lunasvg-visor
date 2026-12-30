#include "svglayoutstate.h"
#include "cssvalue.h"
#include "cssfonts.h"
#include "htmlelement.h"
#include "svgelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace lunasvg {

static bool startsWithIgnoringCase(const std::string_view& input, const std::string_view& lowercase)
{
    if(input.length() < lowercase.length())
        return false;
    for(size_t i = 0; i < lowercase.length(); ++i) {
        auto c = input[i];
        if((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != lowercase[i]) {
            return false;
        }
    }

    return true;
}

static std::optional<Color> parseColorValue(std::string_view& input, const SVGLayoutState* state)
{
    return readCssColor(input, state ? std::optional(state->color()) : std::nullopt, state && state->is_dark());
}

static Color parseColor(std::string_view input, const SVGLayoutState* state, const Color& defaultValue)
{
    auto color = parseColorValue(input, state);
    if(!color || !input.empty())
        color = defaultValue;
    return color.value();
}

std::optional<Color> parseCssColor(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    if(startsWithIgnoringCase(input, "currentcolor"))
        return std::nullopt;
    auto color = parseColorValue(input, nullptr);
    return input.empty() ? color : std::nullopt;
}

Color parseCssColor(std::string_view input, const Color& currentColor)
{
    if(startsWithIgnoringCase(input, "currentcolor"))
        return currentColor;
    return parseColor(input, nullptr, currentColor);
}

static Color parseColorOrNone(std::string_view input, const SVGLayoutState* state, const Color& defaultValue)
{
    if(input.compare("none") == 0)
        return Color::Transparent;
    return parseColor(input, state, defaultValue);
}

static bool parseUrlValue(std::string_view& input, std::string& value)
{
    if(!skipString(input, "url")
        || !skipOptionalSpaces(input)
        || !skipDelimiter(input, '(')
        || !skipOptionalSpaces(input)) {
        return false;
    }

    switch(input.front()) {
    case '\'':
    case '\"': {
        auto delim = input.front();
        input.remove_prefix(1);
        skipOptionalSpaces(input);
        if(!skipDelimiter(input, '#'))
            return false;
        while(!input.empty() && input.front() != delim) {
            value += input.front();
            input.remove_prefix(1);
        }

        skipOptionalSpaces(input);
        if(!skipDelimiter(input, delim))
            return false;
        break;
    } case '#': {
        input.remove_prefix(1);
        while(!input.empty() && input.front() != ')') {
            value += input.front();
            input.remove_prefix(1);
        }

        while(!value.empty() && IS_WS(value.back()))
            value.pop_back();

        break;
    } default:
        return false;
    }

    return skipOptionalSpaces(input) && skipDelimiter(input, ')');
}

static std::string parseUrl(std::string_view input)
{
    std::string value;
    if(!parseUrlValue(input, value) || !input.empty())
        value.clear();
    return value;
}

static Paint parsePaint(std::string_view input, const SVGLayoutState* state, const Color& defaultValue)
{
    std::string id;
    if(input == "context-fill" || input == "context-stroke")
        return Paint(input == "context-fill" ? kContextFill : kContextStroke, Color::Transparent);
    if(!parseUrlValue(input, id))
        return Paint(parseColorOrNone(input, state, defaultValue));
    if(skipOptionalSpaces(input))
        return Paint(id, parseColorOrNone(input, state, defaultValue));
    return Paint(id, Color::Transparent);
}

static float parseNumberOrPercentage(std::string_view input, bool allowPercentage, float defaultValue)
{
    float value;
    if(!parseNumber(input, value))
        return defaultValue;
    if(allowPercentage) {
        if(skipDelimiter(input, '%'))
            value /= 100.f;
        value = std::clamp(value, 0.f, 1.f);
    }

    if(!input.empty())
        return defaultValue;
    return value;
}

static Length parseLength(const std::string_view& input, LengthNegativeMode mode, const Length& defaultValue)
{
    Length value;
    if(!value.parse(input, mode))
        value = defaultValue;
    return value;
}

static BaselineShift parseBaselineShift(const std::string_view& input)
{
    if(input.compare("baseline") == 0)
        return BaselineShift::Type::Baseline;
    if(input.compare("sub") == 0)
        return BaselineShift::Type::Sub;
    if(input.compare("super") == 0)
        return BaselineShift::Type::Super;
    return parseLength(input, LengthNegativeMode::Allow, Length(0.f, LengthUnits::None));
}

static LengthList parseDashArray(std::string_view input)
{
    if(input.compare("none") == 0)
        return LengthList();
    LengthList values;
    do {
        size_t count = 0;
        while(count < input.length() && input[count] != ',' && !IS_WS(input[count]))
            ++count;
        Length value(0, LengthUnits::None);
        if(!value.parse(input.substr(0, count), LengthNegativeMode::Forbid))
            return LengthList();
        input.remove_prefix(count);
        values.push_back(std::move(value));
    } while(skipOptionalSpacesOrComma(input));
    return values;
}

static Length parseLengthOrNormal(std::string_view input)
{
    if(input.compare("normal") == 0)
        return Length(0, LengthUnits::None);
    return parseLength(input, LengthNegativeMode::Allow, Length(0, LengthUnits::None));
}

// The mode of the first mask. Other words are for the shorthand; in the property they make it invalid.
static MaskMode parseMaskMode(std::string_view input, bool isShorthand)
{
    std::optional<MaskMode> mode;
    for(auto item : splitCss(input, ',')) {
        for(auto word : splitCss(item)) {
            const auto isMode = word == "alpha" || word == "luminance" || word == "match-source";
            if(!isMode && !isShorthand)
                return MaskMode::MatchSource;
            if(isMode && !mode) {
                mode = word == "alpha" ? MaskMode::Alpha : word == "luminance" ? MaskMode::Luminance : MaskMode::MatchSource;
            }
        }
    }

    return mode.value_or(MaskMode::MatchSource);
}

static float lineHeightOf(const SVGLayoutState& state)
{
    return state.line_height() >= 0.f ? state.line_height() : state.font().normalLineHeight();
}

// The units of the whole document in the font of the root, which can't depend on itself.
static float rootLength(const Length& length, const SVGLayoutState& state, float fontSize)
{
    if(length.units() == LengthUnits::Rem)
        return length.value() * fontSize;
    if(length.units() == LengthUnits::Rlh)
        return length.value() * lineHeightOf(state);
    if(length.units() == LengthUnits::Rex)
        return length.value() * state.font().xHeight();
    if(length.units() == LengthUnits::Rch)
        return length.value() * state.font().digitWidth();
    const auto root = state.element()->rootElement();
    for(const auto side : {&root->width(), &root->height()}) {
        const auto& value = side->value();
        if(value.math() || (value.units() != LengthUnits::None && value.units() != LengthUnits::Px && value.units() != LengthUnits::Percent)) {
            return state.font_size();
        }
    }

    return LengthContext(root).valueForLength(length, LengthDirection::Diagonal);
}

static float parseFontSize(std::string_view input, const SVGLayoutState* state)
{
    static const std::pair<std::string_view, float> names[] = {
        {"xx-small", 9.f}, {"x-small", 10.f}, {"small", 13.f}, {"medium", 16.f}, {"large", 18.f}, {"x-large", 24.f}, {"xx-large", 32.f}
    };

    for(const auto& [name, size] : names) {
        if(input == name) {
            return size;
        }
    }

    if(input == "smaller")
        return state->font_size() / 1.2f;
    if(input == "larger")
        return state->font_size() * 1.2f;
    auto length = parseLength(input, LengthNegativeMode::Forbid, Length(state->font_size(), LengthUnits::None));
    return length.resolve([&](const Length& part) {
        if(part.units() == LengthUnits::Percent)
            return part.value() * state->font_size() / 100.f;
        if(part.units() == LengthUnits::Ex)
            return part.value() * state->font().xHeight();
        if(part.units() == LengthUnits::Ch)
            return part.value() * state->font().digitWidth();
        if(part.units() == LengthUnits::Em)
            return part.value() * state->font_size();
        if(part.units() == LengthUnits::Lh)
            return part.value() * lineHeightOf(*state);
        if(part.units() >= LengthUnits::Rem && state->element()->isRootElement())
            return rootLength(part, *state, 16.f);
        if(part.units() >= LengthUnits::Rem)
            return LengthContext(state->element()).valueForLength(part, LengthDirection::Diagonal);
        return part.value();
    });
}

template<typename Enum, unsigned int N>
static Enum parseEnumValue(const std::string_view& input, const SVGEnumerationEntry<Enum>(&entries)[N], Enum defaultValue)
{
    for(const auto& entry : entries) {
        if(input == entry.second) {
            return entry.first;
        }
    }

    return defaultValue;
}

static Display parseDisplay(const std::string_view& input)
{
    static const SVGEnumerationEntry<Display> entries[] = {
        {Display::Inline, "inline"},
        {Display::None, "none"}
    };

    return parseEnumValue(input, entries, Display::Inline);
}

static Visibility parseVisibility(const std::string_view& input)
{
    static const SVGEnumerationEntry<Visibility> entries[] = {
        {Visibility::Visible, "visible"},
        {Visibility::Hidden, "hidden"},
        {Visibility::Collapse, "collapse"}
    };

    return parseEnumValue(input, entries, Visibility::Visible);
}

static Overflow parseOverflow(const std::string_view& input)
{
    static const SVGEnumerationEntry<Overflow> entries[] = {
        {Overflow::Visible, "visible"},
        {Overflow::Hidden, "hidden"},
        {Overflow::Hidden, "scroll"},
        {Overflow::Hidden, "clip"}
    };

    return parseEnumValue(input, entries, Overflow::Visible);
}

static PointerEvents parsePointerEvents(const std::string_view& input)
{
    static const SVGEnumerationEntry<PointerEvents> entries[] = {
        {PointerEvents::None,"none"},
        {PointerEvents::Auto,"auto"},
        {PointerEvents::Stroke,"stroke"},
        {PointerEvents::Fill,"fill"},
        {PointerEvents::Painted,"painted"},
        {PointerEvents::Visible,"visible"},
        {PointerEvents::VisibleStroke,"visibleStroke"},
        {PointerEvents::VisibleFill,"visibleFill"},
        {PointerEvents::VisiblePainted,"visiblePainted"},
        {PointerEvents::BoundingBox,"bounding-box"},
        {PointerEvents::All,"all"},
    };

    return parseEnumValue(input, entries, PointerEvents::Auto);
}

// Variable fonts allow any weight.
static float parseFontWeight(std::string_view input, float parent)
{
    if(input == "normal")
        return 400.f;
    if(input == "bold")
        return 700.f;
    if(input == "bolder")
        return parent < 350.f ? 400.f : parent < 550.f ? 700.f : std::max(parent, 900.f);
    if(input == "lighter")
        return parent < 550.f ? std::min(parent, 100.f) : parent < 750.f ? 400.f : 700.f;
    float value = 0.f;
    return parseNumber(input, value) && input.empty() && value >= 1.f && value <= 1000.f ? value : parent;
}

// The groups say what is changed; it is left as it was if something is not valid.
static int parseFontVariant(std::string_view input, int groups, int current)
{
    static const std::pair<std::string_view, int> names[] = {
        {"small-caps", FontVariantSmallCaps}, {"all-small-caps", FontVariantSmallCaps | FontVariantAllSmallCaps},
        {"lining-nums", FontVariantLining}, {"oldstyle-nums", FontVariantOldstyle}, {"proportional-nums", FontVariantProportional},
        {"tabular-nums", FontVariantTabular}, {"diagonal-fractions", FontVariantDiagonal}, {"stacked-fractions", FontVariantStacked},
        {"ordinal", FontVariantOrdinal}, {"slashed-zero", FontVariantSlashedZero}, {"none", FontVariantNoLigatures},
        {"no-common-ligatures", FontVariantNoLigatures}, {"discretionary-ligatures", FontVariantDiscretionary},
        {"common-ligatures", 0}, {"no-discretionary-ligatures", 0}, {"normal", 0}
    };

    auto variant = 0;
    for(auto word : splitCss(input)) {
        const auto it = std::find_if(std::begin(names), std::end(names), [&](const auto& name) { return name.first == word; });
        if(it == std::end(names) || (it->second & ~groups) || (it->second & variant))
            return current;
        variant |= it->second;
    }

    for(auto pair : {FontVariantLining | FontVariantOldstyle, FontVariantProportional | FontVariantTabular, FontVariantDiagonal | FontVariantStacked}) {
        if((variant & pair) == pair) {
            return current;
        }
    }

    return (current & ~groups) | variant;
}

static PaintOrder parsePaintOrder(std::string_view input)
{
    static const std::pair<std::string_view, PaintPhase> names[] = {
        {"fill", PaintPhase::Fill}, {"stroke", PaintPhase::Stroke}, {"markers", PaintPhase::Markers}
    };

    PaintOrder order = kDefaultPaintOrder;
    size_t count = 0;
    auto add = [&](PaintPhase phase) {
        if(std::find(order.begin(), order.begin() + count, phase) != order.begin() + count)
            return false;
        order[count++] = phase;
        return true;
    };

    while(skipOptionalSpaces(input)) {
        auto entry = std::find_if(std::begin(names), std::end(names), [&](const auto& name) { return skipString(input, name.first); });
        if(entry == std::end(names) || !add(entry->second))
            return kDefaultPaintOrder;
    }

    for(auto phase : kDefaultPaintOrder)
        add(phase);
    return order;
}

static int parseTextDecoration(std::string_view input)
{
    int lines = 0;
    while(skipOptionalSpaces(input)) {
        size_t count = 0;
        while(count < input.length() && !IS_WS(input[count]))
            ++count;
        auto word = input.substr(0, count);
        input.remove_prefix(count);
        if(word == "underline") {
            lines |= TextDecorationUnderline;
        } else if(word == "overline") {
            lines |= TextDecorationOverline;
        } else if(word == "line-through") {
            lines |= TextDecorationLineThrough;
        } else if(word.find(',') != std::string_view::npos || word.find("line") != std::string_view::npos) {
            return 0;
        }
    }

    return lines;
}

static bool endsWithCurrentColor(const std::string_view& input)
{
    return input.length() >= 12 && startsWithIgnoringCase(input.substr(input.length() - 12), "currentcolor");
}

static FontStyle parseFontStyle(const std::string_view& input)
{
    static const SVGEnumerationEntry<FontStyle> entries[] = {
        {FontStyle::Normal, "normal"},
        {FontStyle::Italic, "italic"},
        {FontStyle::Italic, "oblique"}
    };

    return parseEnumValue(input, entries, FontStyle::Normal);
}

static AlignmentBaseline parseAlignmentBaseline(const std::string_view& input)
{
    static const SVGEnumerationEntry<AlignmentBaseline> entries[] = {
        {AlignmentBaseline::Auto, "auto"},
        {AlignmentBaseline::Baseline, "baseline"},
        {AlignmentBaseline::BeforeEdge, "before-edge"},
        {AlignmentBaseline::TextBeforeEdge, "text-before-edge"},
        {AlignmentBaseline::Middle, "middle"},
        {AlignmentBaseline::Central, "central"},
        {AlignmentBaseline::AfterEdge, "after-edge"},
        {AlignmentBaseline::TextAfterEdge, "text-after-edge"},
        {AlignmentBaseline::Ideographic, "ideographic"},
        {AlignmentBaseline::Alphabetic, "alphabetic"},
        {AlignmentBaseline::Hanging, "hanging"},
        {AlignmentBaseline::Mathematical, "mathematical"}
    };

    return parseEnumValue(input, entries, AlignmentBaseline::Auto);
}

static DominantBaseline parseDominantBaseline(const std::string_view& input)
{
    static const SVGEnumerationEntry<DominantBaseline> entries[] = {
        {DominantBaseline::Auto, "auto"},
        {DominantBaseline::UseScript, "use-script"},
        {DominantBaseline::NoChange, "no-change"},
        {DominantBaseline::ResetSize, "reset-size"},
        {DominantBaseline::Ideographic, "ideographic"},
        {DominantBaseline::Alphabetic, "alphabetic"},
        {DominantBaseline::Hanging, "hanging"},
        {DominantBaseline::Mathematical, "mathematical"},
        {DominantBaseline::Central, "central"},
        {DominantBaseline::Middle, "middle"},
        {DominantBaseline::TextAfterEdge, "text-after-edge"},
        {DominantBaseline::TextBeforeEdge, "text-before-edge"}
    };

    return parseEnumValue(input, entries, DominantBaseline::Auto);
}

static Direction parseDirection(const std::string_view& input)
{
    static const SVGEnumerationEntry<Direction> entries[] = {
        {Direction::Ltr, "ltr"},
        {Direction::Rtl, "rtl"}
    };

    return parseEnumValue(input, entries, Direction::Ltr);
}

static WritingMode parseWritingMode(const std::string_view& input)
{
    static const SVGEnumerationEntry<WritingMode> entries[] = {
        {WritingMode::Horizontal, "horizontal-tb"},
        {WritingMode::Vertical, "vertical-rl"},
        {WritingMode::Vertical, "vertical-lr"},
        {WritingMode::Horizontal, "lr-tb"},
        {WritingMode::Horizontal, "lr"},
        {WritingMode::Horizontal, "rl-tb"},
        {WritingMode::Horizontal, "rl"},
        {WritingMode::Vertical, "tb-rl"},
        {WritingMode::Vertical, "tb"}
    };

    return parseEnumValue(input, entries, WritingMode::Horizontal);
}

static TextOrientation parseTextOrientation(const std::string_view& input)
{
    static const SVGEnumerationEntry<TextOrientation> entries[] = {
        {TextOrientation::Mixed, "mixed"},
        {TextOrientation::Upright, "upright"}
    };

    return parseEnumValue(input, entries, TextOrientation::Mixed);
}

static TextAnchor parseTextAnchor(const std::string_view& input)
{
    static const SVGEnumerationEntry<TextAnchor> entries[] = {
        {TextAnchor::Start, "start"},
        {TextAnchor::Middle, "middle"},
        {TextAnchor::End, "end"}
    };

    return parseEnumValue(input, entries, TextAnchor::Start);
}

static TextAlign parseTextAlign(const std::string_view& input)
{
    static const SVGEnumerationEntry<TextAlign> entries[] = {
        {TextAlign::Start, "start"},
        {TextAlign::End, "end"},
        {TextAlign::Left, "left"},
        {TextAlign::Justify, "justify"},
        {TextAlign::Center, "center"},
        {TextAlign::Center, "-webkit-center"},
        {TextAlign::Right, "right"}
    };

    return parseEnumValue(input, entries, TextAlign::Start);
}

static TextTransform parseTextTransform(const std::string_view& input)
{
    static const SVGEnumerationEntry<TextTransform> entries[] = {
        {TextTransform::None, "none"},
        {TextTransform::Uppercase, "uppercase"},
        {TextTransform::Lowercase, "lowercase"},
        {TextTransform::Capitalize, "capitalize"}
    };

    return parseEnumValue(input, entries, TextTransform::None);
}

static WhiteSpace parseWhiteSpace(const std::string_view& input)
{
    static const SVGEnumerationEntry<WhiteSpace> entries[] = {
        {WhiteSpace::Default, "default"},
        {WhiteSpace::Preserve, "preserve"},
        {WhiteSpace::Default, "normal"},
        {WhiteSpace::Default, "nowrap"},
        {WhiteSpace::Default, "pre-line"},
        {WhiteSpace::Preserve, "break-spaces"},
        {WhiteSpace::Preserve, "pre-wrap"},
        {WhiteSpace::Preserve, "pre"}
    };

    return parseEnumValue(input, entries, WhiteSpace::Default);
}

static MaskType parseMaskType(const std::string_view& input)
{
    static const SVGEnumerationEntry<MaskType> entries[] = {
        {MaskType::Luminance, "luminance"},
        {MaskType::Alpha, "alpha"}
    };

    return parseEnumValue(input, entries, MaskType::Luminance);
}

static FillRule parseFillRule(const std::string_view& input)
{
    static const SVGEnumerationEntry<FillRule> entries[] = {
        {FillRule::NonZero, "nonzero"},
        {FillRule::EvenOdd, "evenodd"}
    };

    return parseEnumValue(input, entries, FillRule::NonZero);
}

static LineCap parseLineCap(const std::string_view& input)
{
    static const SVGEnumerationEntry<LineCap> entries[] = {
        {LineCap::Butt, "butt"},
        {LineCap::Round, "round"},
        {LineCap::Square, "square"}
    };

    return parseEnumValue(input, entries, LineCap::Butt);
}

static LineJoin parseLineJoin(const std::string_view& input)
{
    static const SVGEnumerationEntry<LineJoin> entries[] = {
        {LineJoin::Miter, "miter"},
        {LineJoin::Round, "round"},
        {LineJoin::Bevel, "bevel"}
    };

    return parseEnumValue(input, entries, LineJoin::Miter);
}

SVGLayoutState::SVGLayoutState(const SVGLayoutState& parent, const SVGElement* element)
    : m_parent(&parent)
    , m_element(element)
    , m_fill(parent.fill())
    , m_stroke(parent.stroke())
    , m_fill_current(parent.m_fill_current)
    , m_stroke_current(parent.m_stroke_current)
    , m_paint_order(parent.paint_order())
    , m_text_decoration(parent.text_decoration())
    , m_color(parent.color())
    , m_fill_opacity(parent.fill_opacity())
    , m_stroke_opacity(parent.stroke_opacity())
    , m_stroke_miterlimit(parent.stroke_miterlimit())
    , m_font_size(parent.font_size())
    , m_letter_spacing(parent.letter_spacing())
    , m_word_spacing(parent.word_spacing())
    , m_stroke_width(parent.stroke_width())
    , m_stroke_dashoffset(parent.stroke_dashoffset())
    , m_stroke_dasharray(parent.stroke_dasharray())
    , m_stroke_linecap(parent.stroke_linecap())
    , m_stroke_linejoin(parent.stroke_linejoin())
    , m_fill_rule(parent.fill_rule())
    , m_clip_rule(parent.clip_rule())
    , m_font_weight(parent.m_font_weight)
    , m_font_variant(parent.font_variant())
    , m_font_kerning(parent.font_kerning())
    , m_font_feature_settings(parent.font_feature_settings())
    , m_font_style(parent.font_style())
    , m_dominant_baseline(parent.dominant_baseline())
    , m_text_anchor(parent.text_anchor())
    , m_white_space(parent.white_space())
    , m_breaks_lines(parent.breaks_lines())
    , m_keeps_newlines(parent.keeps_newlines())
    , m_breaks_words(parent.breaks_words())
    , m_text_align(parent.text_align())
    , m_text_transform(parent.text_transform())
    , m_line_height_number(parent.m_line_height_number)
    , m_line_height(parent.m_line_height)
    , m_list_style(parent.list_style())
    , m_writing_mode(parent.writing_mode())
    , m_text_orientation(parent.text_orientation())
    , m_direction(parent.direction())
    , m_visibility(parent.visibility())
    , m_overflow(element->isRootElement() || isHtmlElement(element->id()) ? Overflow::Visible : Overflow::Hidden)
    , m_pointer_events(parent.pointer_events())
    , m_color_interpolation_linear(parent.color_interpolation_linear())
    , m_color_interpolation_filters_linear(parent.color_interpolation_filters_linear())
    , m_marker_start(parent.marker_start())
    , m_marker_mid(parent.marker_mid())
    , m_marker_end(parent.marker_end())
    , m_font_family(parent.font_family())
    , m_is_dark(parent.is_dark())
{
    if(auto attribute = element->findAttribute(PropertyID::Color_Scheme)) {
        m_is_dark = attribute->value() == "dark";
        if(element->isRootElement() && m_is_dark) {
            m_color = Color::White;
        }
    }

    // The rest of the colors can refer to this one.
    if(auto attribute = element->findAttribute(PropertyID::Color)) {
        std::string_view input(attribute->value());
        stripLeadingAndTrailingSpaces(input);
        if(!input.empty() && input != "inherit") {
            m_color = parseColor(input, this, m_color);
        }
    }

    for(const auto& attribute : element->attributes()) {
        std::string_view input(attribute.value());
        stripLeadingAndTrailingSpaces(input);
        if(input.compare("inherit") == 0) {
            switch(attribute.id()) {
            case PropertyID::Stop_Color:
                m_stop_color = parent.stop_color();
                break;
            case PropertyID::Stop_Opacity:
                m_stop_opacity = parent.stop_opacity();
                break;
            case PropertyID::Flood_Color:
                m_flood_color = parent.flood_color();
                break;
            case PropertyID::Flood_Opacity:
                m_flood_opacity = parent.flood_opacity();
                break;
            case PropertyID::Opacity:
                m_opacity = parent.opacity();
                break;
            case PropertyID::Overflow:
                m_overflow = parent.overflow();
                break;
            case PropertyID::Alignment_Baseline:
                m_alignment_baseline = parent.alignment_baseline();
                break;
            case PropertyID::Baseline_Shift:
                m_baseline_shit = parent.baseline_shit();
                break;
            default:
                break;
            }

            continue;
        }

        if(input.empty())
            continue;
        switch(attribute.id()) {
        case PropertyID::Fill:
            m_fill = parsePaint(input, this, Color::Black);
            m_fill_current = endsWithCurrentColor(input);
            break;
        case PropertyID::Stroke:
            m_stroke = parsePaint(input, this, Color::Transparent);
            m_stroke_current = endsWithCurrentColor(input);
            break;
        case PropertyID::Background_Color:
            m_background_color = parseColorOrNone(input, this, Color::Transparent);
            break;
        case PropertyID::Mix_Blend_Mode:
            m_blend_mode = input == "normal" ? std::string_view() : input;
            break;
        case PropertyID::Isolation:
            m_isolated = input == "isolate";
            break;
        case PropertyID::Paint_Order:
            m_paint_order = parsePaintOrder(input);
            break;
        case PropertyID::Text_Decoration:
            m_own_text_decoration = parseTextDecoration(input);
            m_text_decoration |= m_own_text_decoration;
            break;
        case PropertyID::Stop_Color:
            m_stop_color = parseColor(input, this, Color::Black);
            break;
        case PropertyID::Flood_Color:
            m_flood_color = parseColor(input, this, Color::Black);
            break;
        case PropertyID::Flood_Opacity:
            m_flood_opacity = parseNumberOrPercentage(input, true, 1.f);
            break;
        case PropertyID::Lighting_Color:
            m_lighting_color = parseColor(input, this, Color::White);
            break;
        case PropertyID::Color_Interpolation:
            m_color_interpolation_linear = input == "linearRGB";
            break;
        case PropertyID::Color_Interpolation_Filters:
            m_color_interpolation_filters_linear = input.compare("sRGB") != 0;
            break;
        case PropertyID::Filter:
            if(std::string id, value(input); parseUrlValue(input, id) && input.empty()) {
                m_filter = id;
            } else if(value != "none") {
                m_filter_functions = value;
            }

            break;
        case PropertyID::Opacity:
            m_opacity = parseNumberOrPercentage(input, true, 1.f);
            break;
        case PropertyID::Fill_Opacity:
            m_fill_opacity = parseNumberOrPercentage(input, true, 1.f);
            break;
        case PropertyID::Stroke_Opacity:
            m_stroke_opacity = parseNumberOrPercentage(input, true, 1.f);
            break;
        case PropertyID::Stop_Opacity:
            m_stop_opacity = parseNumberOrPercentage(input, true, 1.f);
            break;
        case PropertyID::Stroke_Miterlimit:
            m_stroke_miterlimit = parseNumberOrPercentage(input, false, 4.f);
            break;
        case PropertyID::Font_Size:
            m_font_size = parseFontSize(input, this);
            break;
        case PropertyID::Letter_Spacing:
            m_letter_spacing = parseLengthOrNormal(input);
            break;
        case PropertyID::Word_Spacing:
            m_word_spacing = parseLengthOrNormal(input);
            break;
        case PropertyID::Baseline_Shift:
            m_baseline_shit = parseBaselineShift(input);
            break;
        case PropertyID::Stroke_Width:
            m_stroke_width = parseLength(input, LengthNegativeMode::Forbid, Length(1.f, LengthUnits::None));
            break;
        case PropertyID::Stroke_Dashoffset:
            m_stroke_dashoffset = parseLength(input, LengthNegativeMode::Allow, Length(0.f, LengthUnits::None));
            break;
        case PropertyID::Stroke_Dasharray:
            m_stroke_dasharray = parseDashArray(input);
            break;
        case PropertyID::Stroke_Linecap:
            m_stroke_linecap = parseLineCap(input);
            break;
        case PropertyID::Stroke_Linejoin:
            m_stroke_linejoin = parseLineJoin(input);
            break;
        case PropertyID::Fill_Rule:
            m_fill_rule = parseFillRule(input);
            break;
        case PropertyID::Clip_Rule:
            m_clip_rule = parseFillRule(input);
            break;
        case PropertyID::Font_Weight:
            m_font_weight = parseFontWeight(input, parent.m_font_weight);
            break;
        case PropertyID::Font_Variant:
            m_font_variant = parseFontVariant(input, FontVariantCaps | FontVariantNumeric | FontVariantLigatures, m_font_variant);
            break;
        case PropertyID::Font_Variant_Caps:
            m_font_variant = parseFontVariant(input, FontVariantCaps, m_font_variant);
            break;
        case PropertyID::Font_Variant_Numeric:
            m_font_variant = parseFontVariant(input, FontVariantNumeric, m_font_variant);
            break;
        case PropertyID::Font_Variant_Ligatures:
            m_font_variant = parseFontVariant(input, FontVariantLigatures, m_font_variant);
            break;
        case PropertyID::Font_Kerning:
            m_font_kerning = input != "none";
            break;
        case PropertyID::Font_Feature_Settings:
            if(input == "normal")
                m_font_feature_settings.clear();
            else
                m_font_feature_settings.assign(input);
            break;
        case PropertyID::Font_Style:
            m_font_style = parseFontStyle(input);
            break;
        case PropertyID::Alignment_Baseline:
            m_alignment_baseline = parseAlignmentBaseline(input);
            break;
        case PropertyID::Dominant_Baseline:
            if(input != "no-change")
                m_dominant_baseline = parseDominantBaseline(input);
            break;
        case PropertyID::Direction:
            m_direction = parseDirection(input);
            break;
        case PropertyID::Text_Anchor:
            m_text_anchor = parseTextAnchor(input);
            break;
        case PropertyID::White_Space:
            m_white_space = parseWhiteSpace(input);
            m_breaks_lines = input != "nowrap" && input != "pre";
            m_keeps_newlines = input == "pre" || input == "pre-wrap" || input == "pre-line" || input == "break-spaces";
            break;
        case PropertyID::Overflow_Wrap:
            m_breaks_words = input == "break-word" || input == "anywhere" || input == "break-all";
            break;
        case PropertyID::Text_Align:
            m_text_align = parseTextAlign(input);
            break;
        case PropertyID::Text_Transform:
            m_text_transform = parseTextTransform(input);
            break;
        case PropertyID::List_Style:
            m_list_style.assign(input);
            break;
        case PropertyID::Writing_Mode:
            m_writing_mode = parseWritingMode(input);
            break;
        case PropertyID::Text_Orientation:
            m_text_orientation = parseTextOrientation(input);
            break;
        case PropertyID::Display:
            m_display = parseDisplay(input);
            break;
        case PropertyID::Visibility:
            m_visibility = parseVisibility(input);
            break;
        case PropertyID::Overflow:
            m_overflow = input == "auto" && isHtmlElement(m_element->id()) ? Overflow::Hidden : parseOverflow(input);
            break;
        case PropertyID::Pointer_Events:
            m_pointer_events = parsePointerEvents(input);
            break;
        case PropertyID::Mask_Type:
            m_mask_type = parseMaskType(input);
            break;
        case PropertyID::Mask:
            m_mask = parseUrl(input);
            if(input.find("-gradient(") != std::string_view::npos)
                m_mask_image.assign(input);
            if(const auto mode = parseMaskMode(input.substr(input.rfind(')') + 1), true); mode != MaskMode::MatchSource)
                m_mask_mode = mode;
            break;
        case PropertyID::Mask_Mode:
            m_mask_mode = parseMaskMode(input, false);
            break;
        case PropertyID::Clip_Path:
            m_clip_path = parseUrl(input);
            for(auto name : {"circle(", "ellipse(", "inset(", "polygon(", "path("}) {
                if(m_clip_path.empty() && input.find(name) != std::string_view::npos) {
                    m_clip_shape.assign(input);
                }
            }

            break;
        case PropertyID::Marker_Start:
            m_marker_start = parseUrl(input);
            break;
        case PropertyID::Marker_Mid:
            m_marker_mid = parseUrl(input);
            break;
        case PropertyID::Marker_End:
            m_marker_end = parseUrl(input);
            break;
        case PropertyID::Font_Family:
            m_font_family.assign(input);
            break;
        default:
            break;
        }
    }

    // It depends on the size of the font.
    if(auto attribute = element->findAttribute(PropertyID::Line_Height)) {
        std::string_view input(attribute->value());
        stripLeadingAndTrailingSpaces(input);
        Length length;
        if(input == "normal") {
            m_line_height_number = m_line_height = -1.f;
        } else if(input != "inherit" && length.parse(input, LengthNegativeMode::Forbid)) {
            const auto isNumber = length.units() == LengthUnits::None;
            const auto isPlain = isNumber && input.find_first_not_of("+.0123456789") == std::string_view::npos;
            const auto inheritedHeight = lineHeightOf(*this);
            m_line_height_number = isPlain ? length.value() : -1.f;
            m_line_height = length.resolve([&](const Length& part) {
                if(part.units() == LengthUnits::Percent)
                    return part.value() * m_font_size / 100.f;
                if(part.units() == LengthUnits::Em)
                    return part.value() * m_font_size;
                if(part.units() == LengthUnits::Ex)
                    return part.value() * font().xHeight();
                if(part.units() == LengthUnits::Ch)
                    return part.value() * font().digitWidth();
                if(part.units() == LengthUnits::Lh || (part.units() == LengthUnits::Rlh && element->isRootElement()))
                    return part.value() * inheritedHeight;
                if(part.units() >= LengthUnits::Rem && element->isRootElement())
                    return rootLength(part, *this, m_font_size);
                if(part.units() >= LengthUnits::Rem)
                    return LengthContext(element).valueForLength(part, LengthDirection::Diagonal);
                return part.value();
            });
        }
    }

    if(m_fill_current)
        m_fill = Paint(m_fill.id(), m_color);
    if(m_stroke_current) {
        m_stroke = Paint(m_stroke.id(), m_color);
    }
}

Font SVGLayoutState::font() const
{
    const auto source = std::make_shared<FontSource>(FontSource{m_font_family, m_font_weight, m_font_style == FontStyle::Italic, m_element ? m_element->document()->fonts() : nullptr});
    return Font(source->findFace(), m_font_size, source);
}

} // namespace lunasvg
