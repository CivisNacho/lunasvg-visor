#ifndef LUNASVG_SVGTEXTELEMENT_H
#define LUNASVG_SVGTEXTELEMENT_H

#include "svgelement.h"
#include "htmlelement.h"
#include "textshaping.h"

#include <optional>

namespace lunasvg {

class SVGTextPositioningElement;
class SVGTextElement;

struct SVGCharacterPosition {
    std::optional<float> x;
    std::optional<float> y;
    std::optional<float> dx;
    std::optional<float> dy;
    std::optional<float> rotate;
    bool isOnPath = false; // if the x and y are of an element inside a <textPath>
};

using SVGCharacterPositions = std::map<size_t, SVGCharacterPosition>;

struct SVGTextPosition {
    SVGTextPosition(const SVGNode* node, size_t startOffset, size_t endOffset)
        : node(node), startOffset(startOffset), endOffset(endOffset)
    {}

    const SVGNode* node;
    size_t startOffset;
    size_t endOffset;
};

using SVGTextPositionList = std::vector<SVGTextPosition>;

struct SVGTextFragment {
    explicit SVGTextFragment(const SVGTextPositioningElement* element) : element(element) {}

    // Where it starts along the line, which goes down in the vertical text.
    float start() const;
    void setStart(float value);

    Transform transform() const;
    
    const SVGTextPositioningElement* element;
    GlyphRun glyphs; // with the font of the element, or with another one if it lacks these characters
    size_t length = 0; // in letters, each one with its accents
    uint8_t level = 0;
    bool isPositioned = false;
    bool startsNewTextChunk = false;
    bool isUpright = false; // in a vertical text
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;
    float advance = 0; // along the line, without the spacing after it
    float startOffset = 0; // from its start to the origin of its glyphs
    float decorationOffset = 0;
    float angle = 0;
    float lengthScale = 1; // of textLength
};

using SVGTextFragmentList = std::vector<SVGTextFragment>;

class SVGTextFragmentsBuilder {
public:
    SVGTextFragmentsBuilder(std::u32string& text, SVGTextFragmentList& fragments);

    void build(const SVGTextElement* textElement);

private:
    void handleText(const SVGTextNode* node);
    void handleElement(const SVGTextPositioningElement* element);
    void fillCharacterPositions(const SVGTextPosition& position);
    std::u32string& m_text;
    SVGTextFragmentList& m_fragments;
    SVGCharacterPositions m_characterPositions;
    SVGTextPositionList m_textPositions;
    std::vector<float> m_advances;
    size_t m_characterOffset = 0;
    float m_x = 0;
    float m_y = 0;
};

// The lines of an element, which are painted as it is even below the text of others.
struct SVGTextDecoration {
    int lines;
    TextDecorationStyle style;
    float thickness;
    SVGPaintServer fill;
    SVGPaintServer stroke;
    StrokeData strokeData;
};

class SVGTextPositioningElement : public SVGGraphicsElement {
public:
    SVGTextPositioningElement(Document* document, ElementID id);

    bool isTextPositioningElement() const final { return true; }

    // The ones of the whole text.
    Rect fillBoundingBox() const override;
    Rect strokeBoundingBox() const override;

    const LengthList& x() const { return m_x.values(); }
    const LengthList& y() const { return m_y.values(); }
    const LengthList& dx() const { return m_dx.values(); }
    const LengthList& dy() const { return m_dy.values(); }
    const NumberList& rotate() const { return m_rotate.values(); }

    const SVGLength& textLength() const { return m_textLength; }
    LengthAdjust lengthAdjust() const { return m_lengthAdjust.value(); }

    const Font& font() const { return m_font; }
    float fontWeight() const { return m_font_weight; }
    bool isItalic() const { return m_italic; }
    const SVGPaintServer& fill() const { return m_fill; }
    const SVGPaintServer& stroke() const { return m_stroke; }

    bool isVerticalWritingMode() const { return m_writing_mode == WritingMode::Vertical; }
    bool isUprightTextOrientation() const { return m_text_orientation == TextOrientation::Upright; }

    const StrokeData& strokeData() const { return m_strokeData; }
    PaintOrder paint_order() const { return m_paint_order; }
    const std::vector<SVGTextDecoration>& decorations() const { return m_decorations; }
    const std::vector<HtmlShadow>& shadows() const { return m_shadows; }
    TextTransform textTransform() const { return m_text_transform; }
    const std::vector<FontFeature>& fontFeatures() const { return m_fontFeatures; }
    int fontVariant() const { return m_fontVariant; }
    float letter_spacing() const { return m_letter_spacing; }
    float word_spacing() const { return m_word_spacing; }
    float baseline_offset() const { return m_baseline_offset; }
    AlignmentBaseline alignment_baseline() const { return m_alignment_baseline; }
    DominantBaseline dominant_baseline() const { return m_dominant_baseline; }
    TextAnchor text_anchor() const { return m_text_anchor; }
    WhiteSpace white_space() const { return m_white_space; }
    Direction direction() const { return m_direction; }

    void layoutElement(const SVGLayoutState& state) override;

private:
    float convertBaselineOffset(const BaselineShift& baselineShift) const;
    SVGLengthList m_x;
    SVGLengthList m_y;
    SVGLengthList m_dx;
    SVGLengthList m_dy;
    SVGNumberList m_rotate;

    SVGLength m_textLength;
    SVGEnumeration<LengthAdjust> m_lengthAdjust;

    Font m_font;
    SVGPaintServer m_fill;
    SVGPaintServer m_stroke;

    StrokeData m_strokeData;
    PaintOrder m_paint_order = kDefaultPaintOrder;
    std::vector<SVGTextDecoration> m_decorations;
    std::vector<HtmlShadow> m_shadows;
    std::vector<FontFeature> m_fontFeatures;
    int m_fontVariant = 0;
    float m_font_weight = 400.f;
    bool m_italic = false;
    float m_letter_spacing = 0.f;
    float m_word_spacing = 0.f;
    float m_baseline_offset = 0.f;
    AlignmentBaseline m_alignment_baseline = AlignmentBaseline::Auto;
    DominantBaseline m_dominant_baseline = DominantBaseline::Auto;
    TextAnchor m_text_anchor = TextAnchor::Start;
    WhiteSpace m_white_space = WhiteSpace::Default;
    WritingMode m_writing_mode = WritingMode::Horizontal;
    TextOrientation m_text_orientation = TextOrientation::Mixed;
    Direction m_direction = Direction::Ltr;
    TextTransform m_text_transform = TextTransform::None;
};

class SVGTSpanElement final : public SVGTextPositioningElement {
public:
    SVGTSpanElement(Document* document);
};

class SVGTextPathElement final : public SVGTextPositioningElement, public SVGURIReference {
public:
    SVGTextPathElement(Document* document);

    const SVGLength& startOffset() const { return m_startOffset; }

private:
    SVGLength m_startOffset;
};

class SVGTextElement final : public SVGTextPositioningElement {
public:
    SVGTextElement(Document* document);

    Rect fillBoundingBox() const final { return boundingBox(false); }
    Rect strokeBoundingBox() const final { return boundingBox(true); }

    void layout(SVGLayoutState& state) final;
    void render(SVGRenderState& state) const final;

private:
    Rect boundingBox(bool includeStroke) const;
    void renderFragments(SVGRenderState& state, size_t begin, size_t end, const SVGElement* container) const;
    void renderFragment(SVGRenderState& state, size_t index) const;
    SVGTextFragmentList m_fragments;
    std::u32string m_text;
};

} // namespace lunasvg

#endif // LUNASVG_SVGTEXTELEMENT_H
