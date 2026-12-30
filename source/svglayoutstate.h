#ifndef LUNASVG_SVGLAYOUTSTATE_H
#define LUNASVG_SVGLAYOUTSTATE_H

#include "svgproperty.h"

#include <optional>

namespace lunasvg {

// The value of a color, which can be the current one.
Color parseCssColor(std::string_view input, const Color& currentColor);

// Without a value if it is not a color, or if it depends on the element.
std::optional<Color> parseCssColor(std::string_view input);

class SVGLayoutState {
public:
    SVGLayoutState() = default;
    SVGLayoutState(const SVGLayoutState& parent, const SVGElement* element);

    const SVGLayoutState* parent() const { return m_parent; }
    const SVGElement* element() const { return m_element; }

    const Paint& fill() const { return m_fill; }
    const Paint& stroke() const { return m_stroke; }
    const Color& background_color() const { return m_background_color; }
    const std::string& filter_functions() const { return m_filter_functions; }
    const std::string& blend_mode() const { return m_blend_mode; }
    bool isolated() const { return m_isolated; }
    PaintOrder paint_order() const { return m_paint_order; }
    int text_decoration() const { return m_text_decoration; }
    int own_text_decoration() const { return m_own_text_decoration; } // the one that starts in the element

    const Color& color() const { return m_color; }
    const Color& stop_color() const { return m_stop_color; }
    const Color& flood_color() const { return m_flood_color; }
    const Color& lighting_color() const { return m_lighting_color; }

    float opacity() const { return m_opacity; }
    float stop_opacity() const { return m_stop_opacity; }
    float flood_opacity() const { return m_flood_opacity; }
    float fill_opacity() const { return m_fill_opacity; }
    float stroke_opacity() const { return m_stroke_opacity; }
    float stroke_miterlimit() const { return m_stroke_miterlimit; }
    float font_size() const { return m_font_size; }

    const Length& letter_spacing() const { return m_letter_spacing; }
    const Length& word_spacing() const { return m_word_spacing; }

    const BaselineShift& baseline_shit() const { return m_baseline_shit; }
    const Length& stroke_width() const { return m_stroke_width; }
    const Length& stroke_dashoffset() const { return m_stroke_dashoffset; }
    const LengthList& stroke_dasharray() const { return m_stroke_dasharray; }

    LineCap stroke_linecap() const { return m_stroke_linecap; }
    LineJoin stroke_linejoin() const { return m_stroke_linejoin; }

    FillRule fill_rule() const { return m_fill_rule; }
    FillRule clip_rule() const { return m_clip_rule; }

    FontWeight font_weight() const { return m_font_weight >= 600.f ? FontWeight::Bold : FontWeight::Normal; }
    int font_variant() const { return m_font_variant; }
    bool font_kerning() const { return m_font_kerning; }
    const std::string& font_feature_settings() const { return m_font_feature_settings; }
    FontStyle font_style() const { return m_font_style; }

    AlignmentBaseline alignment_baseline() const { return m_alignment_baseline; }
    DominantBaseline dominant_baseline() const { return m_dominant_baseline; }

    TextAnchor text_anchor() const { return m_text_anchor; }
    WhiteSpace white_space() const { return m_white_space; }
    bool breaks_lines() const { return m_breaks_lines; }
    bool keeps_newlines() const { return m_keeps_newlines; }
    bool breaks_words() const { return m_breaks_words; }
    TextAlign text_align() const { return m_text_align; }
    TextTransform text_transform() const { return m_text_transform; }
    const std::string& list_style() const { return m_list_style; }

    // The height of the lines, or a negative number for the one of the font.
    float line_height() const { return m_line_height_number >= 0.f ? m_line_height_number * m_font_size : m_line_height; }
    WritingMode writing_mode() const { return m_writing_mode; }
    TextOrientation text_orientation() const { return m_text_orientation; }
    Direction direction() const { return m_direction; }

    Display display() const { return m_display; }
    Visibility visibility() const { return m_visibility; }
    Overflow overflow() const { return m_overflow; }
    PointerEvents pointer_events() const { return m_pointer_events; }
    MaskType mask_type() const { return m_mask_type; }
    MaskMode mask_mode() const { return m_mask_mode; }
    bool color_interpolation_linear() const { return m_color_interpolation_linear; }
    bool color_interpolation_filters_linear() const { return m_color_interpolation_filters_linear; }

    const std::string& mask() const { return m_mask; }
    const std::string& clip_path() const { return m_clip_path; }
    const std::string& clip_shape() const { return m_clip_shape; }
    const std::string& mask_image() const { return m_mask_image; }
    const std::string& filter() const { return m_filter; }
    const std::string& marker_start() const { return m_marker_start; }
    const std::string& marker_mid() const { return m_marker_mid; }
    const std::string& marker_end() const { return m_marker_end; }
    const std::string& font_family() const { return m_font_family; }
    float font_weight_number() const { return m_font_weight; }
    bool is_dark() const { return m_is_dark; } // the scheme of its colors

    Font font() const;

private:
    const SVGLayoutState* m_parent = nullptr;
    const SVGElement* m_element = nullptr;

    Paint m_fill{Color::Black};
    Paint m_stroke{Color::Transparent};
    bool m_fill_current = false; // currentColor is inherited as such
    bool m_stroke_current = false;
    Color m_background_color = Color::Transparent;
    std::string m_filter_functions;
    std::string m_blend_mode;
    bool m_isolated = false;
    PaintOrder m_paint_order = kDefaultPaintOrder;
    int m_text_decoration = 0;
    int m_own_text_decoration = 0;

    Color m_color = Color::Black;
    Color m_stop_color = Color::Black;
    Color m_flood_color = Color::Black;
    Color m_lighting_color = Color::White;

    float m_opacity = 1.f;
    float m_fill_opacity = 1.f;
    float m_stroke_opacity = 1.f;
    float m_stop_opacity = 1.f;
    float m_flood_opacity = 1.f;
    float m_stroke_miterlimit = 4.f;
    float m_font_size = 16.f;

    Length m_letter_spacing{0.f, LengthUnits::None};
    Length m_word_spacing{0.f, LengthUnits::None};

    BaselineShift m_baseline_shit;
    Length m_stroke_width{1.f, LengthUnits::None};
    Length m_stroke_dashoffset{0.f, LengthUnits::None};
    LengthList m_stroke_dasharray;

    LineCap m_stroke_linecap = LineCap::Butt;
    LineJoin m_stroke_linejoin = LineJoin::Miter;

    FillRule m_fill_rule = FillRule::NonZero;
    FillRule m_clip_rule = FillRule::NonZero;

    float m_font_weight = 400.f;
    int m_font_variant = 0;
    bool m_font_kerning = true;
    std::string m_font_feature_settings;
    FontStyle m_font_style = FontStyle::Normal;

    AlignmentBaseline m_alignment_baseline = AlignmentBaseline::Auto;
    DominantBaseline m_dominant_baseline = DominantBaseline::Auto;

    TextAnchor m_text_anchor = TextAnchor::Start;
    WhiteSpace m_white_space = WhiteSpace::Default;
    bool m_breaks_lines = true;
    bool m_keeps_newlines = false;
    bool m_breaks_words = false;
    TextAlign m_text_align = TextAlign::Start;
    TextTransform m_text_transform = TextTransform::None;
    float m_line_height_number = -1.f; // a number is inherited as such
    float m_line_height = -1.f;
    std::string m_list_style;
    WritingMode m_writing_mode = WritingMode::Horizontal;
    TextOrientation m_text_orientation = TextOrientation::Mixed;
    Direction m_direction = Direction::Ltr;

    Display m_display = Display::Inline;
    Visibility m_visibility = Visibility::Visible;
    Overflow m_overflow = Overflow::Visible;
    PointerEvents m_pointer_events = PointerEvents::Auto;
    MaskType m_mask_type = MaskType::Luminance;
    MaskMode m_mask_mode = MaskMode::MatchSource;
    bool m_color_interpolation_linear = false;
    bool m_color_interpolation_filters_linear = true;

    std::string m_mask;
    std::string m_clip_path;
    std::string m_clip_shape;
    std::string m_mask_image; // gradients of CSS
    std::string m_filter;
    std::string m_marker_start;
    std::string m_marker_mid;
    std::string m_marker_end;
    std::string m_font_family;
    bool m_is_dark = false;
};

} // namespace lunasvg

#endif // LUNASVG_SVGLAYOUTSTATE_H
