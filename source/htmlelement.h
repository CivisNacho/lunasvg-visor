#ifndef LUNASVG_HTMLELEMENT_H
#define LUNASVG_HTMLELEMENT_H

#include "textshaping.h"
#include "htmllayout.h"
#include "svgelement.h"

#include <functional>
#include <optional>

namespace lunasvg {

enum class HtmlDisplay : uint8_t {
    Inline,
    InlineBlock,
    Block,
    FlowRoot,
    ListItem,
    Flex,
    InlineFlex,
    Table,
    InlineTable,
    TableRowGroup,
    TableRow,
    TableCell,
    TableCaption,
    None
};

enum class HtmlPosition : uint8_t { Static, Relative, Absolute, Fixed };

enum class HtmlBorderStyle : uint8_t { Solid, Dashed, Dotted, Double };

struct HtmlBorder {
    HtmlBorderStyle style = HtmlBorderStyle::Solid;
    uint8_t darkSides = 0; // of the ones with relief, a bit for each side
    float width = 0.f;
    Color color = Color::Transparent;
};

// The sides of a box are, in this order, the top, the right, the bottom and the left.
enum HtmlSide { HtmlTop, HtmlRight, HtmlBottom, HtmlLeft };

// What the layout needs of the style of an element, with the colors and fonts resolved.
struct HtmlStyle {
    HtmlDisplay display = HtmlDisplay::Inline;
    Font font;
    std::vector<FontFeature> features;
    float weight = 400.f;
    bool isItalic = false;
    bool isRightToLeft = false;
    bool isVisible = true;
    bool breaksLines = true;
    bool breaksWords = false;
    bool keepsNewlines = false;
    bool keepsSpaces = false;
    float lineHeight = -1.f;
    float letterSpacing = 0.f;
    float wordSpacing = 0.f;
    int decoration = 0;
    TextAlign textAlign = TextAlign::Start;
    TextTransform textTransform = TextTransform::None;
    Color color = Color::Black;
    Color background = Color::Transparent;
    HtmlBorder borders[4];
    float radius = 0.f;
    float radiusPercent = 0.f; // of the shortest side
    Length margins[4];
    bool autoMargins[4] = {};
    Length paddings[4];
    // The ones that are not given are not here.
    std::optional<Length> width;
    std::optional<Length> height;
    std::optional<Length> minWidth;
    std::optional<Length> maxWidth;
    std::optional<Length> minHeight;
    std::optional<Length> maxHeight;
    HtmlPosition position = HtmlPosition::Static;
    std::optional<Length> offsets[4]; // of its position
    std::optional<int> layer; // z-index
    bool hasShadow = false;
    bool hasEllipsis = false; // in the place of the text that does not fit
    HtmlBorder outline;
    float outlineOffset = 0.f;
    std::string gradients; // of the background
    float backdropBlur = 0.f;
    bool isBorderBox = false;
    bool isColumn = false;
    bool isWrapped = false;
    float flexGrow = 0.f;
    float flexShrink = 1.f;
    std::optional<Length> flexBasis;
    float rowGap = 0.f;
    float columnGap = 0.f;
    float cellSpacing = 2.f;
    bool collapsesBorders = false;
    float opacity = 1.f;
    std::string alignItems;
    std::string alignSelf;
    std::string justifyContent;
    std::string verticalAlign;
    std::string listStyle;
};

// Any element of HTML inside a <foreignObject>, which is the one that lays them out and draws them.
class HTMLElement final : public SVGElement {
public:
    HTMLElement(Document* document, ElementID id);

    const HtmlStyle& style() const { return m_style; }
    const Bitmap& image() const { return m_image; }
    // The <svg> of the box of a drawing.
    SVGSVGElement* drawing() const;
    const Document* imageDocument() const { return m_imageDocument.get(); }
    Size imageSize() const;

    void layoutElement(const SVGLayoutState& state) final;
    void parseAttribute(PropertyID id, const std::string& value) final;
    void render(SVGRenderState&) const final {}

private:
    HtmlStyle m_style;
    Bitmap m_image;
    std::unique_ptr<Document> m_imageDocument;
};

// The words of a value, or its parts between commas. What is inside parentheses is not split.
std::vector<std::string_view> splitCss(std::string_view input, char separator = ' ');

struct HtmlShadow {
    float x = 0.f;
    float y = 0.f;
    float blur = 0.f;
    float spread = 0.f;
    Color color;
    bool isInside = false;
};

// Draws something blurred. The bounds are those of what is drawn, without the blur.
void renderShadow(const HtmlShadow& shadow, const Rect& bounds, Canvas& canvas, const Transform& transform, const std::function<void(Canvas&)>& draw);

// Draws a line of a text, which leaves a gap around the letters that it crosses if they are given. The scale is that of the letters along the line.
void paintDecoration(TextDecorationStyle style, const Rect& line, bool isAbove, const GlyphRun* glyphs, const Point& origin, float scale, Canvas& canvas, const Transform& transform, const std::function<void(const Path&, const StrokeData*)>& paint);

std::vector<HtmlShadow> parseShadows(const SVGElement* element, PropertyID id, const Color& currentColor);

HtmlStyle makeHtmlStyle(const SVGElement* element, const SVGLayoutState& state);

// Puts the drawings that are inside the HTML in a box, which gets the part of their style that is for boxes.
void wrapDrawings(SVGElement* root);

class SVGForeignObjectElement final : public SVGGraphicsElement {
public:
    SVGForeignObjectElement(Document* document);

    const HtmlStyle& style() const { return m_style; }

    Rect fillBoundingBox() const final;
    Rect strokeBoundingBox() const final;
    void layout(SVGLayoutState& state) final;
    void render(SVGRenderState& state) const final;

private:
    void renderItem(const HtmlItem& item, SVGRenderState& state) const;
    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
    HtmlStyle m_style;
    HtmlBox m_box;
};

} // namespace lunasvg

#endif // LUNASVG_HTMLELEMENT_H
