#ifndef LUNASVG_SVGPROPERTY_H
#define LUNASVG_SVGPROPERTY_H

#include <functional>
#include <memory>
#include "graphics.h"

#include <array>

#include <string>

namespace lunasvg {

enum class PropertyID : uint16_t {
    Unknown = 0,
    Alignment_Baseline,
    Amplitude,
    Azimuth,
    Background_Color,
    BaseFrequency,
    Baseline_Shift,
    Bias,
    Class,
    Clip_Path,
    ClipPathUnits,
    Clip_Rule,
    Color,
    Color_Interpolation,
    Color_Interpolation_Filters,
    Cx,
    Cy,
    D,
    DiffuseConstant,
    Direction,
    Display,
    Divisor,
    Dominant_Baseline,
    Dx,
    Dy,
    EdgeMode,
    Elevation,
    Exponent,
    Fill,
    Fill_Opacity,
    Fill_Rule,
    Filter,
    FilterUnits,
    Flood_Color,
    Flood_Opacity,
    Font,
    Font_Family,
    Font_Size,
    Font_Style,
    Font_Variant,
    Font_Weight,
    Fr,
    Fx,
    Fy,
    GradientTransform,
    GradientUnits,
    Height,
    Href,
    Id,
    In,
    In2,
    Intercept,
    Isolation,
    K1,
    K2,
    K3,
    K4,
    KernelMatrix,
    LengthAdjust,
    Letter_Spacing,
    Lighting_Color,
    LimitingConeAngle,
    Marker,
    Marker_End,
    MarkerHeight,
    Marker_Mid,
    Marker_Start,
    MarkerUnits,
    MarkerWidth,
    Mask,
    MaskContentUnits,
    Mask_Type,
    MaskUnits,
    Mix_Blend_Mode,
    Mode,
    NumOctaves,
    Offset,
    Opacity,
    Operator,
    Order,
    Orient,
    Overflow,
    Paint_Order,
    Path,
    PathLength,
    PatternContentUnits,
    PatternTransform,
    PatternUnits,
    Pointer_Events,
    Points,
    PointsAtX,
    PointsAtY,
    PointsAtZ,
    PreserveAlpha,
    PreserveAspectRatio,
    PrimitiveUnits,
    R,
    Radius,
    RefX,
    RefY,
    RequiredExtensions,
    Result,
    Rotate,
    Rx,
    Ry,
    Scale,
    Seed,
    Side,
    Slope,
    SpecularConstant,
    SpecularExponent,
    SpreadMethod,
    StartOffset,
    StdDeviation,
    StitchTiles,
    Stop_Color,
    Stop_Opacity,
    Stroke,
    Stroke_Dasharray,
    Stroke_Dashoffset,
    Stroke_Linecap,
    Stroke_Linejoin,
    Stroke_Miterlimit,
    Stroke_Opacity,
    Stroke_Width,
    Style,
    SurfaceScale,
    SystemLanguage,
    TableValues,
    TargetX,
    TargetY,
    Text_Anchor,
    Text_Decoration,
    TextLength,
    Text_Orientation,
    Transform,
    Transform_Box,
    Transform_Origin,
    Type,
    Values,
    Vector_Effect,
    ViewBox,
    Visibility,
    White_Space,
    Width,
    Word_Spacing,
    Writing_Mode,
    X,
    X1,
    X2,
    XChannelSelector,
    Y,
    Y1,
    Y2,
    YChannelSelector,
    Z,

    Align_Items, // the first one of the layout of HTML, which are only for CSS
    Border,
    Border_Bottom,
    Border_Left,
    Border_Radius,
    Border_Right,
    Border_Top,
    Border_Collapse,
    Border_Spacing,
    Box_Sizing,
    Css_Height,
    Css_Max_Width,
    Css_Min_Height,
    Css_Min_Width,
    Css_Width,
    Flex,
    Flex_Direction,
    Flex_Grow,
    Flex_Shrink,
    Backdrop_Filter,
    Background_Image,
    Outline,
    Outline_Offset,
    Text_Overflow,
    Flex_Wrap,
    Gap,
    Justify_Content,
    Line_Height,
    List_Style,
    Margin,
    Margin_Bottom,
    Margin_Left,
    Margin_Right,
    Margin_Top,
    Overflow_Wrap,
    Padding,
    Padding_Bottom,
    Padding_Left,
    Padding_Right,
    Padding_Top,
    Text_Align,
    Text_Transform,
    Vertical_Align,
    Align_Self,
    Css_Bottom,
    Box_Shadow,
    Column_Gap,
    Grid_Column_Start,
    Row_Gap,
    Grid_Row_Start,
    Inset,
    Css_Left,
    Css_Max_Height,
    Position,
    Css_Right,
    Text_Decoration_Style,
    Text_Decoration_Thickness,
    Text_Shadow,
    Css_Top,
    Z_Index,
    Animation,
    Animation_Delay,
    Animation_Direction,
    Animation_Duration,
    Animation_Fill_Mode,
    Animation_Iteration_Count,
    Animation_Name,
    Animation_Play_State,
    Animation_Timing_Function,
    Motion, // where an animation leaves an element
    Offset_Distance,
    Offset_Path,
    Mask_Mode,
    Font_Feature_Settings,
    Font_Kerning,
    Font_Variant_Caps,
    Font_Variant_Ligatures,
    Font_Variant_Numeric,
    Offset_Rotate,
    Color_Scheme,
    Css_Rotate,
    Css_Scale,
    Css_Translate
};

PropertyID propertyid(const std::string_view& name);
PropertyID csspropertyid(const std::string_view& name);

constexpr bool isHtmlProperty(PropertyID id) { return id >= PropertyID::Align_Items; }

class SVGElement;

class SVGProperty {
public:
    SVGProperty(PropertyID id);
    virtual ~SVGProperty() = default;
    PropertyID id() const { return m_id; }

    virtual bool parse(std::string_view input) = 0;

private:
    SVGProperty(const SVGProperty&) = delete;
    SVGProperty& operator=(const SVGProperty&) = delete;
    PropertyID m_id;
};

class SVGString final : public SVGProperty {
public:
    explicit SVGString(PropertyID id)
        : SVGProperty(id)
    {}

    const std::string& value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    std::string m_value;
};

class Paint {
public:
    Paint() = default;
    explicit Paint(const Color& color) : m_color(color) {}
    Paint(const std::string& id, const Color& color)
        : m_id(id), m_color(color)
    {}

    const Color& color() const { return m_color; }
    const std::string& id() const { return m_id; }
    bool isNone() const { return m_id.empty() && !m_color.isVisible(); }

private:
    std::string m_id;
    Color m_color = Color::Transparent;
};

// What is painted first, second and third.
enum class PaintPhase : uint8_t {
    Fill,
    Stroke,
    Markers
};

using PaintOrder = std::array<PaintPhase, 3>;
constexpr PaintOrder kDefaultPaintOrder = {PaintPhase::Fill, PaintPhase::Stroke, PaintPhase::Markers};

// The forms of the letters and of the figures.
enum FontVariant {
    FontVariantSmallCaps = 1,
    FontVariantAllSmallCaps = 2,
    FontVariantCaps = 3,
    FontVariantLining = 4,
    FontVariantOldstyle = 8,
    FontVariantProportional = 16,
    FontVariantTabular = 32,
    FontVariantDiagonal = 64,
    FontVariantStacked = 128,
    FontVariantOrdinal = 256,
    FontVariantSlashedZero = 512,
    FontVariantNumeric = 1020,
    FontVariantNoLigatures = 1024,
    FontVariantDiscretionary = 2048,
    FontVariantLigatures = 3072
};

enum class TextDecorationStyle : uint8_t {
    Solid,
    Double,
    Dotted,
    Dashed,
    Wavy
};

enum TextDecoration {
    TextDecorationUnderline = 1,
    TextDecorationOverline = 2,
    TextDecorationLineThrough = 4
};

// The paint of the element that a marker is drawn for, in place of the id of a paint server.
constexpr const char* kContextFill = " context-fill";
constexpr const char* kContextStroke = " context-stroke";

enum class Display : uint8_t {
    Inline,
    None
};

enum class Visibility : uint8_t {
    Visible,
    Hidden,
    Collapse
};

enum class Overflow : uint8_t {
    Visible,
    Hidden
};

enum class PointerEvents : uint8_t {
    None,
    Auto,
    Stroke,
    Fill,
    Painted,
    Visible,
    VisibleStroke,
    VisibleFill,
    VisiblePainted,
    BoundingBox,
    All
};

enum class FontStyle : uint8_t {
    Normal,
    Italic
};

enum class FontWeight : uint8_t {
    Normal,
    Bold
};

enum class AlignmentBaseline : uint8_t {
    Auto,
    Baseline,
    BeforeEdge,
    TextBeforeEdge,
    Middle,
    Central,
    AfterEdge,
    TextAfterEdge,
    Ideographic,
    Alphabetic,
    Hanging,
    Mathematical
};

enum class DominantBaseline : uint8_t {
    Auto,
    UseScript,
    NoChange,
    ResetSize,
    Ideographic,
    Alphabetic,
    Hanging,
    Mathematical,
    Central,
    Middle,
    TextAfterEdge,
    TextBeforeEdge
};

enum class TextAnchor : uint8_t {
    Start,
    Middle,
    End
};

enum class TextAlign : uint8_t {
    Start,
    End,
    Left,
    Center,
    Right,
    Justify
};

enum class TextTransform : uint8_t {
    None,
    Uppercase,
    Lowercase,
    Capitalize
};

enum class WhiteSpace : uint8_t {
    Default,
    Preserve
};

enum class WritingMode : uint8_t {
    Horizontal,
    Vertical
};

enum class TextOrientation : uint8_t {
    Mixed,
    Upright
};

enum class Direction : uint8_t {
    Ltr,
    Rtl
};

// Of the element that is masked.
enum class MaskMode : uint8_t {
    MatchSource,
    Alpha,
    Luminance
};

enum class MaskType : uint8_t {
    Luminance,
    Alpha
};

enum class Units : uint8_t {
    UserSpaceOnUse,
    ObjectBoundingBox
};

enum class MarkerUnits : uint8_t {
    StrokeWidth,
    UserSpaceOnUse
};

enum class LengthAdjust : uint8_t {
    Spacing,
    SpacingAndGlyphs
};

template<typename Enum>
using SVGEnumerationEntry = std::pair<Enum, std::string_view>;

template<typename Enum>
class SVGEnumeration final : public SVGProperty {
public:
    explicit SVGEnumeration(PropertyID id, Enum value)
        : SVGProperty(id)
        , m_value(value)
    {}

    Enum value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    template<unsigned int N>
    bool parseEnum(std::string_view input, const SVGEnumerationEntry<Enum>(&entries)[N]);
    Enum m_value;
};

class SVGAngle final : public SVGProperty {
public:
    enum class OrientType {
        Auto,
        AutoStartReverse,
        Angle
    };

    explicit SVGAngle(PropertyID id)
        : SVGProperty(id)
    {}

    float value() const { return m_value; }
    OrientType orientType() const { return m_orientType; }
    bool parse(std::string_view input) final;

private:
    float m_value = 0;
    OrientType m_orientType = OrientType::Angle;
};

enum class LengthUnits : uint8_t {
    None,
    Percent,
    Px,
    Em,
    Ex,
    Ch,
    Rem,
    Lh,
    Rlh,
    Rex,
    Rch,
    Vw,
    Vh,
    Vmin,
    Vmax,
    Math // an expression of several units
};

enum class LengthDirection : uint8_t {
    Horizontal,
    Vertical,
    Diagonal
};

enum class LengthNegativeMode : uint8_t {
    Allow,
    Forbid
};

class CssMath;

class Length {
public:
    Length() = default;
    Length(float value, LengthUnits units)
        : m_value(value), m_units(units)
    {}

    float value() const { return m_value; }
    LengthUnits units() const { return m_units; }

    bool parse(std::string_view input, LengthNegativeMode mode);

    const CssMath* math() const { return m_math.get(); }

    // Its value if every length of the expression, or this one if there is none, is given by a function.
    float resolve(const std::function<float(const Length&)>& function) const;

    // In pixels, but for the percentages.
    Length convert(const std::function<float(const Length&)>& function) const;

private:
    float m_value = 0.f;
    LengthUnits m_units = LengthUnits::None;
    std::shared_ptr<const CssMath> m_math;
};

class SVGLength final : public SVGProperty {
public:
    SVGLength(PropertyID id, LengthDirection direction, LengthNegativeMode negativeMode, float value = 0, LengthUnits units = LengthUnits::None)
        : SVGProperty(id)
        , m_direction(direction)
        , m_negativeMode(negativeMode)
        , m_value(value, units)
    {}

    bool isPercent() const { return m_value.units() == LengthUnits::Percent; }

    LengthDirection direction() const { return m_direction; }
    LengthNegativeMode negativeMode() const { return m_negativeMode; }
    const Length& value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    const LengthDirection m_direction;
    const LengthNegativeMode m_negativeMode;
    Length m_value;
};

class LengthContext {
public:
    LengthContext(const SVGElement* element, Units units = Units::UserSpaceOnUse)
        : m_element(element), m_units(units)
    {}

    float valueForLength(const Length& length, LengthDirection direction) const;
    float valueForLength(const SVGLength& length) const { return valueForLength(length.value(), length.direction()); }

private:
    float viewportDimension(LengthDirection direction) const;
    const SVGElement* m_element;
    const Units m_units;
};

using LengthList = std::vector<Length>;

class SVGLengthList final : public SVGProperty {
public:
    SVGLengthList(PropertyID id, LengthDirection direction, LengthNegativeMode negativeMode)
        : SVGProperty(id)
        , m_direction(direction)
        , m_negativeMode(negativeMode)
    {}

    LengthDirection direction() const { return m_direction; }
    LengthNegativeMode negativeMode() const { return m_negativeMode; }
    const LengthList& values() const { return m_values; }
    bool parse(std::string_view input) final;

private:
    const LengthDirection m_direction;
    const LengthNegativeMode m_negativeMode;
    LengthList m_values;
};

class BaselineShift {
public:
    enum class Type {
        Baseline,
        Sub,
        Super,
        Length
    };

    BaselineShift() = default;
    BaselineShift(Type type) : m_type(type) {}
    BaselineShift(const Length& length) : m_type(Type::Length), m_length(length) {}

    Type type() const { return m_type; }
    const Length& length() const { return m_length; }

private:
    Type m_type{Type::Baseline};
    Length m_length;
};

class SVGNumber : public SVGProperty {
public:
    SVGNumber(PropertyID id, float value)
        : SVGProperty(id)
        , m_value(value)
    {}

    float value() const { return m_value; }
    bool parse(std::string_view input) override;

private:
    float m_value;
};

class SVGNumberPercentage final : public SVGProperty {
public:
    SVGNumberPercentage(PropertyID id, float value)
        : SVGProperty(id)
        , m_value(value)
    {}

    float value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    float m_value;
};

using NumberList = std::vector<float>;

class SVGNumberList final : public SVGProperty {
public:
    explicit SVGNumberList(PropertyID id)
        : SVGProperty(id)
    {}

    const NumberList& values() const { return m_values; }
    bool parse(std::string_view input) final;

private:
    NumberList m_values;
};

class SVGPath final : public SVGProperty {
public:
    explicit SVGPath(PropertyID id)
        : SVGProperty(id)
    {}

    const Path& value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    Path m_value;
};

class SVGPoint final : public SVGProperty {
public:
   explicit SVGPoint(PropertyID id)
        : SVGProperty(id)
    {}

    const Point& value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    Point m_value;
};

using PointList = std::vector<Point>;

class SVGPointList final : public SVGProperty {
public:
    explicit SVGPointList(PropertyID id)
        : SVGProperty(id)
    {}

    const PointList& values() const { return m_values; }
    bool parse(std::string_view input) final;

private:
    PointList m_values;
};

class SVGRect final : public SVGProperty {
public:
    explicit SVGRect(PropertyID id)
        : SVGProperty(id)
        , m_value(Rect::Invalid)
    {}

    const Rect& value() const { return m_value; }
    bool parse(std::string_view input) final;

private:
    Rect m_value;
};

class SVGTransform final : public SVGProperty {
public:
    explicit SVGTransform(PropertyID id)
        : SVGProperty(id)
    {}

    const Transform& value() const { return m_value; }
    bool parse(std::string_view input) final;

    // Neither missing, nor none, nor wrong: otherwise a gradient takes the one of the gradient it refers to.
    bool isSpecified() const { return m_isSpecified; }

private:
    Transform m_value;
    bool m_isSpecified = false;
};

class SVGPreserveAspectRatio final : public SVGProperty {
public:
    enum class AlignType {
        None,
        xMinYMin,
        xMidYMin,
        xMaxYMin,
        xMinYMid,
        xMidYMid,
        xMaxYMid,
        xMinYMax,
        xMidYMax,
        xMaxYMax
    };

    enum class MeetOrSlice {
        Meet,
        Slice
    };

    explicit SVGPreserveAspectRatio(PropertyID id)
        : SVGProperty(id)
    {}

    AlignType alignType() const { return m_alignType; }
    MeetOrSlice meetOrSlice() const { return m_meetOrSlice; }
    bool parse(std::string_view input) final;

    Rect getClipRect(const Rect& viewBoxRect, const Size& viewportSize) const;
    Transform getTransform(const Rect& viewBoxRect, const Size& viewportSize) const;
    void transformRect(Rect& dstRect, Rect& srcRect) const;

private:
    AlignType m_alignType = AlignType::xMidYMid;
    MeetOrSlice m_meetOrSlice = MeetOrSlice::Meet;
};

} // namespace lunasvg

#endif // LUNASVG_SVGPROPERTY_H
