#include "svgproperty.h"
#include "cssvalue.h"
#include "svgelement.h"
#include "svgparserutils.h"

#include <cassert>
#include <string>
#include <vector>

namespace lunasvg {

PropertyID propertyid(const std::string_view& name)
{
    static const struct {
        std::string_view name;
        PropertyID value;
    } table[] = {
        {"amplitude", PropertyID::Amplitude},
        {"azimuth", PropertyID::Azimuth},
        {"baseFrequency", PropertyID::BaseFrequency},
        {"bias", PropertyID::Bias},
        {"class", PropertyID::Class},
        {"clipPathUnits", PropertyID::ClipPathUnits},
        {"cx", PropertyID::Cx},
        {"cy", PropertyID::Cy},
        {"d", PropertyID::D},
        {"diffuseConstant", PropertyID::DiffuseConstant},
        {"divisor", PropertyID::Divisor},
        {"dx", PropertyID::Dx},
        {"dy", PropertyID::Dy},
        {"edgeMode", PropertyID::EdgeMode},
        {"elevation", PropertyID::Elevation},
        {"exponent", PropertyID::Exponent},
        {"filterUnits", PropertyID::FilterUnits},
        {"fr", PropertyID::Fr},
        {"fx", PropertyID::Fx},
        {"fy", PropertyID::Fy},
        {"gradientTransform", PropertyID::GradientTransform},
        {"gradientUnits", PropertyID::GradientUnits},
        {"height", PropertyID::Height},
        {"href", PropertyID::Href},
        {"id", PropertyID::Id},
        {"in", PropertyID::In},
        {"in2", PropertyID::In2},
        {"intercept", PropertyID::Intercept},
        {"k1", PropertyID::K1},
        {"k2", PropertyID::K2},
        {"k3", PropertyID::K3},
        {"k4", PropertyID::K4},
        {"kernelMatrix", PropertyID::KernelMatrix},
        {"lengthAdjust", PropertyID::LengthAdjust},
        {"limitingConeAngle", PropertyID::LimitingConeAngle},
        {"markerHeight", PropertyID::MarkerHeight},
        {"markerUnits", PropertyID::MarkerUnits},
        {"markerWidth", PropertyID::MarkerWidth},
        {"maskContentUnits", PropertyID::MaskContentUnits},
        {"maskUnits", PropertyID::MaskUnits},
        {"mode", PropertyID::Mode},
        {"numOctaves", PropertyID::NumOctaves},
        {"offset", PropertyID::Offset},
        {"operator", PropertyID::Operator},
        {"order", PropertyID::Order},
        {"orient", PropertyID::Orient},
        {"path", PropertyID::Path},
        {"pathLength", PropertyID::PathLength},
        {"patternContentUnits", PropertyID::PatternContentUnits},
        {"patternTransform", PropertyID::PatternTransform},
        {"patternUnits", PropertyID::PatternUnits},
        {"points", PropertyID::Points},
        {"pointsAtX", PropertyID::PointsAtX},
        {"pointsAtY", PropertyID::PointsAtY},
        {"pointsAtZ", PropertyID::PointsAtZ},
        {"preserveAlpha", PropertyID::PreserveAlpha},
        {"preserveAspectRatio", PropertyID::PreserveAspectRatio},
        {"primitiveUnits", PropertyID::PrimitiveUnits},
        {"r", PropertyID::R},
        {"radius", PropertyID::Radius},
        {"refX", PropertyID::RefX},
        {"refY", PropertyID::RefY},
        {"requiredExtensions", PropertyID::RequiredExtensions},
        {"result", PropertyID::Result},
        {"rotate", PropertyID::Rotate},
        {"rx", PropertyID::Rx},
        {"ry", PropertyID::Ry},
        {"scale", PropertyID::Scale},
        {"seed", PropertyID::Seed},
        {"side", PropertyID::Side},
        {"slope", PropertyID::Slope},
        {"specularConstant", PropertyID::SpecularConstant},
        {"specularExponent", PropertyID::SpecularExponent},
        {"spreadMethod", PropertyID::SpreadMethod},
        {"startOffset", PropertyID::StartOffset},
        {"stdDeviation", PropertyID::StdDeviation},
        {"stitchTiles", PropertyID::StitchTiles},
        {"style", PropertyID::Style},
        {"surfaceScale", PropertyID::SurfaceScale},
        {"systemLanguage", PropertyID::SystemLanguage},
        {"tableValues", PropertyID::TableValues},
        {"targetX", PropertyID::TargetX},
        {"targetY", PropertyID::TargetY},
        {"textLength", PropertyID::TextLength},
        {"transform", PropertyID::Transform},
        {"type", PropertyID::Type},
        {"values", PropertyID::Values},
        {"vector-effect", PropertyID::Vector_Effect},
        {"viewBox", PropertyID::ViewBox},
        {"width", PropertyID::Width},
        {"x", PropertyID::X},
        {"x1", PropertyID::X1},
        {"x2", PropertyID::X2},
        {"xChannelSelector", PropertyID::XChannelSelector},
        {"xlink:href", PropertyID::Href},
        {"xml:space", PropertyID::White_Space},
        {"y", PropertyID::Y},
        {"y1", PropertyID::Y1},
        {"y2", PropertyID::Y2},
        {"yChannelSelector", PropertyID::YChannelSelector},
        {"z", PropertyID::Z}
    };

    // The prefix of the XLink namespace is only a convention: some tools write x:href.
    if(name.length() > 5 && name.substr(name.length() - 5) == ":href")
        return PropertyID::Href;

    auto it = std::lower_bound(table, std::end(table), name, [](const auto& item, const auto& name) { return item.name < name; });
    if(it == std::end(table) || it->name != name)
        return csspropertyid(name);
    return it->value;
}

PropertyID csspropertyid(const std::string_view& name)
{
    static const struct {
        std::string_view name;
        PropertyID value;
    } table[] = {
        {"-webkit-backdrop-filter", PropertyID::Backdrop_Filter},
        {"-webkit-mask", PropertyID::Mask},
        {"-webkit-mask-image", PropertyID::Mask},
        {"align-items", PropertyID::Align_Items},
        {"align-self", PropertyID::Align_Self},
        {"alignment-baseline", PropertyID::Alignment_Baseline},
        {"animation", PropertyID::Animation},
        {"animation-delay", PropertyID::Animation_Delay},
        {"animation-direction", PropertyID::Animation_Direction},
        {"animation-duration", PropertyID::Animation_Duration},
        {"animation-fill-mode", PropertyID::Animation_Fill_Mode},
        {"animation-iteration-count", PropertyID::Animation_Iteration_Count},
        {"animation-name", PropertyID::Animation_Name},
        {"animation-play-state", PropertyID::Animation_Play_State},
        {"animation-timing-function", PropertyID::Animation_Timing_Function},
        {"backdrop-filter", PropertyID::Backdrop_Filter},
        {"background", PropertyID::Background_Color},
        {"background-color", PropertyID::Background_Color},
        {"background-image", PropertyID::Background_Image},
        {"baseline-shift", PropertyID::Baseline_Shift},
        {"border", PropertyID::Border},
        {"border-bottom", PropertyID::Border_Bottom},
        {"border-collapse", PropertyID::Border_Collapse},
        {"border-left", PropertyID::Border_Left},
        {"border-radius", PropertyID::Border_Radius},
        {"border-right", PropertyID::Border_Right},
        {"border-spacing", PropertyID::Border_Spacing},
        {"border-top", PropertyID::Border_Top},
        {"bottom", PropertyID::Css_Bottom},
        {"box-shadow", PropertyID::Box_Shadow},
        {"box-sizing", PropertyID::Box_Sizing},
        {"clip-path", PropertyID::Clip_Path},
        {"clip-rule", PropertyID::Clip_Rule},
        {"color", PropertyID::Color},
        {"color-interpolation", PropertyID::Color_Interpolation},
        {"color-interpolation-filters", PropertyID::Color_Interpolation_Filters},
        {"color-scheme", PropertyID::Color_Scheme},
        {"column-gap", PropertyID::Column_Gap},
        {"cx", PropertyID::Cx},
        {"cy", PropertyID::Cy},
        {"d", PropertyID::D},
        {"direction", PropertyID::Direction},
        {"display", PropertyID::Display},
        {"dominant-baseline", PropertyID::Dominant_Baseline},
        {"fill", PropertyID::Fill},
        {"fill-opacity", PropertyID::Fill_Opacity},
        {"fill-rule", PropertyID::Fill_Rule},
        {"filter", PropertyID::Filter},
        {"flex", PropertyID::Flex},
        {"flex-direction", PropertyID::Flex_Direction},
        {"flex-grow", PropertyID::Flex_Grow},
        {"flex-shrink", PropertyID::Flex_Shrink},
        {"flex-wrap", PropertyID::Flex_Wrap},
        {"flood-color", PropertyID::Flood_Color},
        {"flood-opacity", PropertyID::Flood_Opacity},
        {"font", PropertyID::Font},
        {"font-family", PropertyID::Font_Family},
        {"font-feature-settings", PropertyID::Font_Feature_Settings},
        {"font-kerning", PropertyID::Font_Kerning},
        {"font-size", PropertyID::Font_Size},
        {"font-style", PropertyID::Font_Style},
        {"font-variant", PropertyID::Font_Variant},
        {"font-variant-caps", PropertyID::Font_Variant_Caps},
        {"font-variant-ligatures", PropertyID::Font_Variant_Ligatures},
        {"font-variant-numeric", PropertyID::Font_Variant_Numeric},
        {"font-weight", PropertyID::Font_Weight},
        {"gap", PropertyID::Gap},
        {"grid-column-gap", PropertyID::Column_Gap},
        {"grid-column-start", PropertyID::Grid_Column_Start},
        {"grid-gap", PropertyID::Gap},
        {"grid-row-gap", PropertyID::Row_Gap},
        {"grid-row-start", PropertyID::Grid_Row_Start},
        {"height", PropertyID::Css_Height},
        {"inset", PropertyID::Inset},
        {"isolation", PropertyID::Isolation},
        {"justify-content", PropertyID::Justify_Content},
        {"left", PropertyID::Css_Left},
        {"letter-spacing", PropertyID::Letter_Spacing},
        {"lighting-color", PropertyID::Lighting_Color},
        {"line-height", PropertyID::Line_Height},
        {"list-style", PropertyID::List_Style},
        {"list-style-type", PropertyID::List_Style},
        {"margin", PropertyID::Margin},
        {"margin-bottom", PropertyID::Margin_Bottom},
        {"margin-left", PropertyID::Margin_Left},
        {"margin-right", PropertyID::Margin_Right},
        {"margin-top", PropertyID::Margin_Top},
        {"marker", PropertyID::Marker},
        {"marker-end", PropertyID::Marker_End},
        {"marker-mid", PropertyID::Marker_Mid},
        {"marker-start", PropertyID::Marker_Start},
        {"mask", PropertyID::Mask},
        {"mask-image", PropertyID::Mask},
        {"mask-mode", PropertyID::Mask_Mode},
        {"mask-type", PropertyID::Mask_Type},
        {"max-height", PropertyID::Css_Max_Height},
        {"max-width", PropertyID::Css_Max_Width},
        {"min-height", PropertyID::Css_Min_Height},
        {"min-width", PropertyID::Css_Min_Width},
        {"mix-blend-mode", PropertyID::Mix_Blend_Mode},
        {"offset-distance", PropertyID::Offset_Distance},
        {"offset-path", PropertyID::Offset_Path},
        {"offset-rotate", PropertyID::Offset_Rotate},
        {"opacity", PropertyID::Opacity},
        {"outline", PropertyID::Outline},
        {"outline-offset", PropertyID::Outline_Offset},
        {"overflow", PropertyID::Overflow},
        {"overflow-wrap", PropertyID::Overflow_Wrap},
        {"padding", PropertyID::Padding},
        {"padding-bottom", PropertyID::Padding_Bottom},
        {"padding-left", PropertyID::Padding_Left},
        {"padding-right", PropertyID::Padding_Right},
        {"padding-top", PropertyID::Padding_Top},
        {"paint-order", PropertyID::Paint_Order},
        {"pointer-events", PropertyID::Pointer_Events},
        {"position", PropertyID::Position},
        {"r", PropertyID::R},
        {"right", PropertyID::Css_Right},
        {"rotate", PropertyID::Css_Rotate},
        {"row-gap", PropertyID::Row_Gap},
        {"rx", PropertyID::Rx},
        {"ry", PropertyID::Ry},
        {"scale", PropertyID::Css_Scale},
        {"stop-color", PropertyID::Stop_Color},
        {"stop-opacity", PropertyID::Stop_Opacity},
        {"stroke", PropertyID::Stroke},
        {"stroke-dasharray", PropertyID::Stroke_Dasharray},
        {"stroke-dashoffset", PropertyID::Stroke_Dashoffset},
        {"stroke-linecap", PropertyID::Stroke_Linecap},
        {"stroke-linejoin", PropertyID::Stroke_Linejoin},
        {"stroke-miterlimit", PropertyID::Stroke_Miterlimit},
        {"stroke-opacity", PropertyID::Stroke_Opacity},
        {"stroke-width", PropertyID::Stroke_Width},
        {"text-align", PropertyID::Text_Align},
        {"text-anchor", PropertyID::Text_Anchor},
        {"text-decoration", PropertyID::Text_Decoration},
        {"text-decoration-line", PropertyID::Text_Decoration},
        {"text-decoration-style", PropertyID::Text_Decoration_Style},
        {"text-decoration-thickness", PropertyID::Text_Decoration_Thickness},
        {"text-orientation", PropertyID::Text_Orientation},
        {"text-overflow", PropertyID::Text_Overflow},
        {"text-shadow", PropertyID::Text_Shadow},
        {"text-transform", PropertyID::Text_Transform},
        {"top", PropertyID::Css_Top},
        {"transform", PropertyID::Transform},
        {"transform-box", PropertyID::Transform_Box},
        {"transform-origin", PropertyID::Transform_Origin},
        {"translate", PropertyID::Css_Translate},
        {"vector-effect", PropertyID::Vector_Effect},
        {"vertical-align", PropertyID::Vertical_Align},
        {"visibility", PropertyID::Visibility},
        {"white-space", PropertyID::White_Space},
        {"width", PropertyID::Css_Width},
        {"word-break", PropertyID::Overflow_Wrap},
        {"word-spacing", PropertyID::Word_Spacing},
        {"word-wrap", PropertyID::Overflow_Wrap},
        {"writing-mode", PropertyID::Writing_Mode},
        {"x", PropertyID::X},
        {"y", PropertyID::Y},
        {"z-index", PropertyID::Z_Index}
    };

    auto it = std::lower_bound(table, std::end(table), name, [](const auto& item, const auto& name) { return item.name < name; });
    if(it == std::end(table) || it->name != name)
        return PropertyID::Unknown;
    return it->value;
}

SVGProperty::SVGProperty(PropertyID id)
    : m_id(id)
{
}

bool SVGString::parse(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    m_value.assign(input);
    return true;
}

template<>
bool SVGEnumeration<SpreadMethod>::parse(std::string_view input)
{
    static const SVGEnumerationEntry<SpreadMethod> entries[] = {
        {SpreadMethod::Pad, "pad"},
        {SpreadMethod::Reflect, "reflect"},
        {SpreadMethod::Repeat, "repeat"}
    };

    return parseEnum(input, entries);
}

template<>
bool SVGEnumeration<Units>::parse(std::string_view input)
{
    static const SVGEnumerationEntry<Units> entries[] = {
        {Units::UserSpaceOnUse, "userSpaceOnUse"},
        {Units::ObjectBoundingBox, "objectBoundingBox"}
    };

    return parseEnum(input, entries);
}

template<>
bool SVGEnumeration<MarkerUnits>::parse(std::string_view input)
{
    static const SVGEnumerationEntry<MarkerUnits> entries[] = {
        {MarkerUnits::StrokeWidth, "strokeWidth"},
        {MarkerUnits::UserSpaceOnUse, "userSpaceOnUse"}
    };

    return parseEnum(input, entries);
}

template<>
bool SVGEnumeration<LengthAdjust>::parse(std::string_view input)
{
    static const SVGEnumerationEntry<LengthAdjust> entries[] = {
        {LengthAdjust::Spacing, "spacing"},
        {LengthAdjust::SpacingAndGlyphs, "spacingAndGlyphs"}
    };

    return parseEnum(input, entries);
}

template<typename Enum>
template<unsigned int N>
bool SVGEnumeration<Enum>::parseEnum(std::string_view input, const SVGEnumerationEntry<Enum>(&entries)[N])
{
    stripLeadingAndTrailingSpaces(input);
    for(const auto& entry : entries) {
        if(input == entry.second) {
            m_value = entry.first;
            return true;
        }
    }

    return false;
}

bool SVGAngle::parse(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    if(input == "auto") {
        m_value = 0.f;
        m_orientType = OrientType::Auto;
        return true;
    }

    if(input == "auto-start-reverse") {
        m_value = 0.f;
        m_orientType = OrientType::AutoStartReverse;
        return true;
    }

    float value = 0.f;
    if(!parseNumber(input, value))
        return false;
    if(!input.empty()) {
        if(input == "rad")
            value *= 180.f / PLUTOVG_PI;
        else if(input == "grad")
            value *= 360.f / 400.f;
        else if(input == "turn")
            value *= 360.f;
        else if(input != "deg") {
            return false;
        }
    }

    m_value = value;
    m_orientType = OrientType::Angle;
    return true;
}

bool Length::parse(std::string_view input, LengthNegativeMode mode)
{
    float value = 0.f;
    stripLeadingAndTrailingSpaces(input);
    if(!input.empty() && input.back() == ')') {
        const auto math = CssMath::parse(input);
        std::string text;
        if(math == nullptr)
            return false;
        if(math->toString(text)) {
            if(!parse(text, LengthNegativeMode::Allow))
                return false;
            m_value = mode == LengthNegativeMode::Forbid ? std::max(0.f, m_value) : m_value;
            return true;
        }

        m_value = 0.f;
        m_units = LengthUnits::Math;
        m_math = math;
        return true;
    }

    m_math.reset();
    if(!parseNumber(input, value))
        return false;
    if(value < 0.f && mode == LengthNegativeMode::Forbid)
        return false;
    if(input.empty()) {
        m_value = value;
        m_units = LengthUnits::None;
        return true;
    }

    constexpr auto dpi = 96.f;
    if(input == "rem" || input == "Q" || input == "q") {
        m_units = input == "rem" ? LengthUnits::Rem : LengthUnits::Px;
        m_value = input == "rem" ? value : value * dpi / 101.6f;
        return true;
    }

    static const std::pair<std::string_view, LengthUnits> names[] = {
        {"lh", LengthUnits::Lh}, {"rlh", LengthUnits::Rlh}, {"rex", LengthUnits::Rex}, {"ch", LengthUnits::Ch}, {"rch", LengthUnits::Rch}, {"ric", LengthUnits::Rem}, {"ic", LengthUnits::Em}, {"vw", LengthUnits::Vw}, {"vi", LengthUnits::Vw},
        {"vh", LengthUnits::Vh}, {"vb", LengthUnits::Vh}, {"vmin", LengthUnits::Vmin}, {"vmax", LengthUnits::Vmax}
    };

    for(const auto& [name, units] : names) {
        if(input == name) {
            m_value = value;
            m_units = units;
            return true;
        }
    }

    switch(input.front()) {
    case '%':
        m_value = value;
        m_units = LengthUnits::Percent;
        input.remove_prefix(1);
        break;
    case 'p':
        input.remove_prefix(1);
        if(input.empty())
            return false;
        else if(input.front() == 'x')
            m_value = value;
        else if(input.front() == 'c')
            m_value = value * dpi / 6.f;
        else if(input.front() == 't')
            m_value = value * dpi / 72.f;
        else
            return false;
        m_units = LengthUnits::Px;
        input.remove_prefix(1);
        break;
    case 'i':
        input.remove_prefix(1);
        if(input.empty())
            return false;
        else if(input.front() == 'n')
            m_value = value * dpi;
        else
            return false;
        m_units = LengthUnits::Px;
        input.remove_prefix(1);
        break;
    case 'c':
        input.remove_prefix(1);
        if(input.empty())
            return false;
        else if(input.front() == 'm')
            m_value = value * dpi / 2.54f;
        else
            return false;
        m_units = LengthUnits::Px;
        input.remove_prefix(1);
        break;
    case 'm':
        input.remove_prefix(1);
        if(input.empty())
            return false;
        else if(input.front() == 'm')
            m_value = value * dpi / 25.4f;
        else
            return false;
        m_units = LengthUnits::Px;
        input.remove_prefix(1);
        break;
    case 'e':
        input.remove_prefix(1);
        if(input.empty())
            return false;
        else if(input.front() == 'm')
            m_units = LengthUnits::Em;
        else if(input.front() == 'x')
            m_units = LengthUnits::Ex;
        else
            return false;
        m_value = value;
        input.remove_prefix(1);
        break;
    default:
        return false;
    }

    return input.empty();
}

float Length::resolve(const std::function<float(const Length&)>& function) const
{
    return m_math ? m_math->evaluate(function) : function(*this);
}

Length Length::convert(const std::function<float(const Length&)>& function) const
{
    auto convertLength = [&](const Length& length) { return length.units() == LengthUnits::Percent ? length : Length(function(length), LengthUnits::Px); };
    if(m_math == nullptr)
        return convertLength(*this);
    Length length(0.f, LengthUnits::Math);
    length.m_math = m_math->convert(convertLength);
    std::string text;
    if(length.m_math->toString(text)) {
        Length simple;
        if(simple.parse(text, LengthNegativeMode::Allow)) {
            return simple;
        }
    }

    return length;
}

float LengthContext::valueForLength(const Length& length, LengthDirection direction) const
{
    if(length.math())
        return length.resolve([&](const Length& part) { return valueForLength(part, direction); });
    if(length.units() == LengthUnits::Percent) {
        if(m_units == Units::UserSpaceOnUse)
            return length.value() * viewportDimension(direction) / 100.f;
        return length.value() / 100.f;
    }

    if(length.units() == LengthUnits::Rem)
        return length.value() * m_element->rootElement()->font_size();
    if(length.units() == LengthUnits::Lh || length.units() == LengthUnits::Rlh) {
        const auto element = length.units() == LengthUnits::Lh ? m_element : m_element->rootElement();
        return length.value() * (element->line_height() >= 0.f ? element->line_height() : element->font().normalLineHeight());
    }

    if(length.units() >= LengthUnits::Vw) {
        const auto root = m_element->rootElement();
        auto size = root->currentViewportSize();
        auto isKnown = [](const SVGLength& side) { return !side.isPercent() && side.value().units() < LengthUnits::Vw; };
        if(isKnown(root->width()))
            size.w = LengthContext(root).valueForLength(root->width());
        if(isKnown(root->height()))
            size.h = LengthContext(root).valueForLength(root->height());
        const auto side = length.units() == LengthUnits::Vw ? size.w : length.units() == LengthUnits::Vh ? size.h
            : length.units() == LengthUnits::Vmin ? std::min(size.w, size.h) : std::max(size.w, size.h);
        return length.value() * side / 100.f;
    }

    if(length.units() == LengthUnits::Rex)
        return length.value() * m_element->rootElement()->font().xHeight();
    if(length.units() == LengthUnits::Rch)
        return length.value() * m_element->rootElement()->font().digitWidth();
    if(length.units() == LengthUnits::Ch)
        return length.value() * m_element->font().digitWidth();
    if(length.units() == LengthUnits::Ex)
        return length.value() * m_element->font().xHeight();
    if(length.units() == LengthUnits::Em)
        return length.value() * m_element->font_size();
    return length.value();
}

float LengthContext::viewportDimension(LengthDirection direction) const
{
    auto viewportSize = m_element->currentViewportSize();
    switch(direction) {
    case LengthDirection::Horizontal:
        return viewportSize.w;
    case LengthDirection::Vertical:
        return viewportSize.h;
    default:
        return std::sqrt(viewportSize.w * viewportSize.w + viewportSize.h * viewportSize.h) / PLUTOVG_SQRT2;
    }
}

bool SVGLength::parse(std::string_view input)
{
    Length value;
    if(!value.parse(input, m_negativeMode))
        return false;
    m_value = value;
    return true;
}

bool SVGLengthList::parse(std::string_view input)
{
    m_values.clear();
    while(!input.empty()) {
        size_t count = 0;
        for(int depth = 0; count < input.length() && (depth > 0 || (input[count] != ',' && !IS_WS(input[count]))); ++count)
            depth += input[count] == '(' ? 1 : input[count] == ')' ? -1 : 0;
        if(count == 0)
            break;
        Length value(0, LengthUnits::None);
        if(!value.parse(input.substr(0, count), m_negativeMode)) {
            m_values.clear();
            return false;
        }
        input.remove_prefix(count);
        skipOptionalSpacesOrComma(input);
        m_values.push_back(value);
    }

    return true;
}

bool SVGNumber::parse(std::string_view input)
{
    float value = 0.f;
    stripLeadingAndTrailingSpaces(input);
    if(!parseNumber(input, value))
        return false;
    if(!input.empty())
        return false;
    m_value = value;
    return true;
}

bool SVGNumberPercentage::parse(std::string_view input)
{
    float value = 0.f;
    stripLeadingAndTrailingSpaces(input);
    if(!parseNumber(input, value))
        return false;
    if(!input.empty() && input.front() == '%') {
        value /= 100.f;
        input.remove_prefix(1);
    }

    if(!input.empty())
        return false;
    m_value = std::clamp(value, 0.f, 1.f);
    return true;
}

bool SVGNumberList::parse(std::string_view input)
{
    m_values.clear();
    stripLeadingSpaces(input);
    while(!input.empty()) {
        float value = 0.f;
        if(!parseNumber(input, value)) {
            m_values.clear();
            return false;
        }

        skipOptionalSpacesOrComma(input);
        m_values.push_back(value);
    }

    return true;
}

bool SVGPath::parse(std::string_view input)
{
    return m_value.parse(input.data(), input.length());
}

bool SVGPoint::parse(std::string_view input)
{
    Point value;
    stripLeadingAndTrailingSpaces(input);
    if(!parseNumber(input, value.x)
        || !skipOptionalSpaces(input)
        || !parseNumber(input, value.y)
        || !input.empty()) {
        return false;
    }

    m_value = value;
    return true;
}

bool SVGPointList::parse(std::string_view input)
{
    m_values.clear();
    stripLeadingSpaces(input);
    while(!input.empty()) {
        Point value;
        if(!parseNumber(input, value.x)
            || !skipOptionalSpacesOrComma(input)
            || !parseNumber(input, value.y)) {
            return false;
        }

        m_values.push_back(value);
        skipOptionalSpacesOrComma(input);
    }

    return true;
}

bool SVGRect::parse(std::string_view input)
{
    Rect value;
    stripLeadingAndTrailingSpaces(input);
    if(!parseNumber(input, value.x)
        || !skipOptionalSpacesOrComma(input)
        || !parseNumber(input, value.y)
        || !skipOptionalSpacesOrComma(input)
        || !parseNumber(input, value.w)
        || !skipOptionalSpacesOrComma(input)
        || !parseNumber(input, value.h)
        || !input.empty()) {
        return false;
    }

    if(value.w < 0.f || value.h < 0.f)
        return false;
    m_value = value;
    return true;
}

// Rewrites a transform in the syntax of CSS, with units and functions of a single axis, in the one of the attribute.
static bool convertTransform(std::string_view input, std::string& output)
{
    while(skipSeparators(input)) {
        std::string name;
        while(!input.empty() && (IS_ALPHA(input.front()) || IS_NUM(input.front()))) {
            name.push_back(input.front());
            input.remove_prefix(1);
        }

        skipOptionalSpaces(input);
        if(!skipDelimiter(input, '('))
            return false;
        auto end = input.find(')');
        if(end == std::string_view::npos)
            return false;
        auto arguments = input.substr(0, end);
        input.remove_prefix(end + 1);

        const auto isTranslate = name.compare(0, 9, "translate") == 0;
        const auto isAngle = name.compare(0, 6, "rotate") == 0 || name.compare(0, 4, "skew") == 0;
        std::vector<float> values;
        while(skipSeparators(arguments)) {
            size_t count = 0;
            while(count < arguments.length() && arguments[count] != ',' && !IS_WS(arguments[count]))
                ++count;
            auto argument = arguments.substr(0, count);
            arguments.remove_prefix(count);
            SVGAngle angle(PropertyID::Unknown);
            Length length;
            float number = 0.f;
            if(isAngle && angle.parse(argument)) {
                values.push_back(angle.value());
            } else if((isTranslate || name == "matrix") && length.parse(argument, LengthNegativeMode::Allow)) {
                values.push_back(length.units() == LengthUnits::Percent ? 0.f : length.units() == LengthUnits::Rem ? length.value() * 16.f : length.value());
            } else if(parseNumber(argument, number)) {
                values.push_back(argument == "%" ? number / 100.f : number);
            } else {
                return false;
            }
        }

        if(values.empty())
            return false;
        const auto isScale = name.compare(0, 5, "scale") == 0;
        const auto neutral = isScale ? 1.f : 0.f;
        if(name == "translateX" || name == "scaleX") {
            values = {values[0], neutral};
        } else if(name == "translateY" || name == "scaleY") {
            values = {neutral, values[0]};
        } else if(name == "translate3d" || name == "scale3d") {
            values.resize(2, neutral);
        } else if(name == "translateZ" || name == "scaleZ") {
            continue;
        } else if(name == "skew") {
            output += "skewX(" + std::to_string(values[0]) + ")";
            if(values.size() < 2)
                continue;
            name = "skewY";
            values = {values[1]};
        }

        output += isTranslate ? "translate" : isScale ? "scale" : name == "rotateZ" ? "rotate" : name;
        for(size_t i = 0; i < values.size(); ++i)
            output += (i == 0 ? "(" : ",") + std::to_string(values[i]);
        output += ")";
    }

    return true;
}

bool SVGTransform::parse(std::string_view input)
{
    stripLeadingAndTrailingSpaces(input);
    m_isSpecified = !input.empty() && input != "none";
    if(m_value.parse(input.data(), input.length()))
        return true;
    m_value = Transform::Identity;
    std::string converted;
    m_isSpecified &= convertTransform(input, converted) && m_value.parse(converted.data(), converted.length());
    return m_isSpecified || input == "none";
}

bool SVGPreserveAspectRatio::parse(std::string_view input)
{
    auto alignType = AlignType::xMidYMid;
    stripLeadingSpaces(input);
    if(skipString(input, "none"))
        alignType = AlignType::None;
    else if(skipString(input, "xMinYMin"))
        alignType = AlignType::xMinYMin;
    else if(skipString(input, "xMidYMin"))
        alignType = AlignType::xMidYMin;
    else if(skipString(input, "xMaxYMin"))
        alignType = AlignType::xMaxYMin;
    else if(skipString(input, "xMinYMid"))
        alignType = AlignType::xMinYMid;
    else if(skipString(input, "xMidYMid"))
        alignType = AlignType::xMidYMid;
    else if(skipString(input, "xMaxYMid"))
        alignType = AlignType::xMaxYMid;
    else if(skipString(input, "xMinYMax"))
        alignType = AlignType::xMinYMax;
    else if(skipString(input, "xMidYMax"))
        alignType = AlignType::xMidYMax;
    else if(skipString(input, "xMaxYMax"))
        alignType = AlignType::xMaxYMax;
    else {
        return false;
    }

    auto meetOrSlice = MeetOrSlice::Meet;
    skipOptionalSpaces(input);
    if(skipString(input, "meet")) {
        meetOrSlice = MeetOrSlice::Meet;
    } else if(skipString(input, "slice")) {
        meetOrSlice = MeetOrSlice::Slice;
    }

    if(alignType == AlignType::None)
        meetOrSlice = MeetOrSlice::Meet;
    skipOptionalSpaces(input);
    if(!input.empty())
        return false;
    m_alignType = alignType;
    m_meetOrSlice = meetOrSlice;
    return true;
}

Rect SVGPreserveAspectRatio::getClipRect(const Rect& viewBoxRect, const Size& viewportSize) const
{
    assert(!viewBoxRect.isEmpty() && !viewportSize.isEmpty());
    auto xScale = viewportSize.w / viewBoxRect.w;
    auto yScale = viewportSize.h / viewBoxRect.h;
    if(m_alignType == AlignType::None) {
        return Rect(viewBoxRect.x, viewBoxRect.y, viewportSize.w / xScale, viewportSize.h / yScale);
    }

    auto scale = (m_meetOrSlice == MeetOrSlice::Meet) ? std::min(xScale, yScale) : std::max(xScale, yScale);
    auto xOffset = -viewBoxRect.x * scale;
    auto yOffset = -viewBoxRect.y * scale;
    auto viewWidth = viewBoxRect.w * scale;
    auto viewHeight = viewBoxRect.h * scale;
    switch(m_alignType) {
    case AlignType::xMidYMin:
    case AlignType::xMidYMid:
    case AlignType::xMidYMax:
        xOffset += (viewportSize.w - viewWidth) * 0.5f;
        break;
    case AlignType::xMaxYMin:
    case AlignType::xMaxYMid:
    case AlignType::xMaxYMax:
        xOffset += (viewportSize.w - viewWidth);
        break;
    default:
        break;
    }

    switch(m_alignType) {
    case AlignType::xMinYMid:
    case AlignType::xMidYMid:
    case AlignType::xMaxYMid:
        yOffset += (viewportSize.h - viewHeight) * 0.5f;
        break;
    case AlignType::xMinYMax:
    case AlignType::xMidYMax:
    case AlignType::xMaxYMax:
        yOffset += (viewportSize.h - viewHeight);
        break;
    default:
        break;
    }

    return Rect(-xOffset / scale, -yOffset / scale, viewportSize.w / scale, viewportSize.h / scale);
}

Transform SVGPreserveAspectRatio::getTransform(const Rect& viewBoxRect, const Size& viewportSize) const
{
    assert(!viewBoxRect.isEmpty() && !viewportSize.isEmpty());
    auto xScale = viewportSize.w / viewBoxRect.w;
    auto yScale = viewportSize.h / viewBoxRect.h;
    if(m_alignType == AlignType::None) {
        return Transform(xScale, 0, 0, yScale, -viewBoxRect.x * xScale, -viewBoxRect.y * yScale);
    }

    auto scale = (m_meetOrSlice == MeetOrSlice::Meet) ? std::min(xScale, yScale) : std::max(xScale, yScale);
    auto xOffset = -viewBoxRect.x * scale;
    auto yOffset = -viewBoxRect.y * scale;
    auto viewWidth = viewBoxRect.w * scale;
    auto viewHeight = viewBoxRect.h * scale;
    switch(m_alignType) {
    case AlignType::xMidYMin:
    case AlignType::xMidYMid:
    case AlignType::xMidYMax:
        xOffset += (viewportSize.w - viewWidth) * 0.5f;
        break;
    case AlignType::xMaxYMin:
    case AlignType::xMaxYMid:
    case AlignType::xMaxYMax:
        xOffset += (viewportSize.w - viewWidth);
        break;
    default:
        break;
    }

    switch(m_alignType) {
    case AlignType::xMinYMid:
    case AlignType::xMidYMid:
    case AlignType::xMaxYMid:
        yOffset += (viewportSize.h - viewHeight) * 0.5f;
        break;
    case AlignType::xMinYMax:
    case AlignType::xMidYMax:
    case AlignType::xMaxYMax:
        yOffset += (viewportSize.h - viewHeight);
        break;
    default:
        break;
    }

    return Transform(scale, 0, 0, scale, xOffset, yOffset);
}

void SVGPreserveAspectRatio::transformRect(Rect& dstRect, Rect& srcRect) const
{
    if(m_alignType == AlignType::None)
        return;
    auto viewSize = dstRect.size();
    auto imageSize = srcRect.size();
    if(m_meetOrSlice == MeetOrSlice::Meet) {
        auto scale = imageSize.h / imageSize.w;
        if(viewSize.h > viewSize.w * scale) {
            dstRect.h = viewSize.w * scale;
            switch(m_alignType) {
            case AlignType::xMinYMid:
            case AlignType::xMidYMid:
            case AlignType::xMaxYMid:
                dstRect.y += (viewSize.h - dstRect.h) * 0.5f;
                break;
            case AlignType::xMinYMax:
            case AlignType::xMidYMax:
            case AlignType::xMaxYMax:
                dstRect.y += viewSize.h - dstRect.h;
                break;
            default:
                break;
            }
        }

        if(viewSize.w > viewSize.h / scale) {
            dstRect.w = viewSize.h / scale;
            switch(m_alignType) {
            case AlignType::xMidYMin:
            case AlignType::xMidYMid:
            case AlignType::xMidYMax:
                dstRect.x += (viewSize.w - dstRect.w) * 0.5f;
                break;
            case AlignType::xMaxYMin:
            case AlignType::xMaxYMid:
            case AlignType::xMaxYMax:
                dstRect.x += viewSize.w - dstRect.w;
                break;
            default:
                break;
            }
        }
    } else if(m_meetOrSlice == MeetOrSlice::Slice) {
        auto scale = imageSize.h / imageSize.w;
        if(viewSize.h < viewSize.w * scale) {
            srcRect.h = viewSize.h * (imageSize.w / viewSize.w);
            switch(m_alignType) {
            case AlignType::xMinYMid:
            case AlignType::xMidYMid:
            case AlignType::xMaxYMid:
                srcRect.y += (imageSize.h - srcRect.h) * 0.5f;
                break;
            case AlignType::xMinYMax:
            case AlignType::xMidYMax:
            case AlignType::xMaxYMax:
                srcRect.y += imageSize.h - srcRect.h;
                break;
            default:
                break;
            }
        }

        if(viewSize.w < viewSize.h / scale) {
            srcRect.w = viewSize.w * (imageSize.h / viewSize.h);
            switch(m_alignType) {
            case AlignType::xMidYMin:
            case AlignType::xMidYMid:
            case AlignType::xMidYMax:
                srcRect.x += (imageSize.w - srcRect.w) * 0.5f;
                break;
            case AlignType::xMaxYMin:
            case AlignType::xMaxYMid:
            case AlignType::xMaxYMax:
                srcRect.x += imageSize.w - srcRect.w;
                break;
            default:
                break;
            }
        }
    }
}

} // namespace lunasvg
