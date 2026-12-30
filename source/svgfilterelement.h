#ifndef LUNASVG_SVGFILTERELEMENT_H
#define LUNASVG_SVGFILTERELEMENT_H

#include "svgelement.h"

#include <memory>
#include <vector>

namespace lunasvg {

struct FilterContext;
struct FilterImage;

using FilterImagePtr = std::shared_ptr<const FilterImage>;

// Children of a primitive that only carry attributes: <feMergeNode>, <feFunc*> and the light sources.
class SVGFilterChildElement final : public SVGElement {
public:
    SVGFilterChildElement(Document* document, ElementID id);
};

// Every <fe*> element that produces an image.
class SVGFilterPrimitiveElement final : public SVGElement {
public:
    SVGFilterPrimitiveElement(Document* document, ElementID id);

    bool isFilterPrimitiveElement() const final { return true; }

    // Names of the inputs, in order. An empty name means "the previous result".
    std::vector<std::string> inputNames() const;

    // Subregion in user space.
    Rect subregion(const Rect& filterRegion, const Rect& bbox, Units primitiveUnits) const;

    // How far, in device pixels, an output pixel can depend on the input. Negative: on all of it.
    float reach(const FilterContext& context) const;

    // Whether it can be computed in a space that is rotated or skewed.
    bool worksInAnySpace() const;

    // Whether the pixels at the edge of the computed area come out different.
    bool dependsOnEdges() const;

    FilterImagePtr apply(const FilterContext& context, const std::vector<FilterImagePtr>& inputs) const;

    void layoutElement(const SVGLayoutState& state) final;
    void parseAttribute(PropertyID id, const std::string& value) final;

private:
    FilterImagePtr applyBlur(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyDropShadow(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyOffset(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyFlood(const FilterContext& context) const;
    FilterImagePtr applyMerge(const FilterContext& context, const std::vector<FilterImagePtr>& inputs) const;
    FilterImagePtr applyBlend(const FilterContext& context, const FilterImagePtr& top, const FilterImagePtr& bottom) const;
    FilterImagePtr applyComposite(const FilterContext& context, const FilterImagePtr& in1, const FilterImagePtr& in2) const;
    FilterImagePtr applyColorMatrix(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyComponentTransfer(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyMorphology(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyTile(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyTurbulence(const FilterContext& context) const;
    FilterImagePtr applyConvolveMatrix(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyDisplacementMap(const FilterContext& context, const FilterImagePtr& input, const FilterImagePtr& map) const;
    FilterImagePtr applyLighting(const FilterContext& context, const FilterImagePtr& input) const;
    FilterImagePtr applyImage(const FilterContext& context) const;

    float number(PropertyID id, float defaultValue) const;
    std::vector<float> numbers(PropertyID id) const;

    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
    Bitmap m_image;
    Color m_floodColor = Color::Black;
    Color m_lightingColor = Color::White;
    bool m_linear = true;
};

class SVGFilterElement final : public SVGElement {
public:
    SVGFilterElement(Document* document);

    Units primitiveUnits() const { return m_primitiveUnits.value(); }

    // Filter for a list of the functions of CSS, such as blur(2px) drop-shadow(1px 1px 2px red). Null if it is not valid.
    static std::shared_ptr<SVGElement> createFromFunctions(SVGElement* element, std::string_view functions);

    // Filter region in the user space of the element, given what the filters before it cover.
    Rect filterRegion(const SVGElement* element, const Rect& previous) const;

private:
    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
    SVGEnumeration<Units> m_filterUnits;
    SVGEnumeration<Units> m_primitiveUnits;
    // For the functions of CSS, which have no region: how far they draw around the element.
    float m_outset = -1.f;
};

// Blurs what is drawn in a canvas, and keeps what is seen in the visible part. Null if there is nothing in it.
std::shared_ptr<Canvas> blurCanvas(const Canvas& source, const Rect& visible, float deviationX, float deviationY);

// Turns the source into what has to be drawn over the backdrop to get the result of a blend mode.
void mixWithBackdrop(Canvas& source, const Canvas& backdrop, const std::string& mode);

// One application of the filters of an element: decides how much of the source has to be drawn, and turns it into the
// result.
class SVGFilterOperation {
public:
    SVGFilterOperation(const std::vector<const SVGFilterElement*>& filters, const SVGRenderState& state, const Rect& visibleExtents);
    ~SVGFilterOperation();

    // From the user space of the element to the one where it is filtered, which is not the one of the device when the
    // element is rotated or skewed, or when the region is too large to filter as is.
    const Transform& transform() const { return m_transform; }
    const Transform& toDevice() const { return m_toDevice; }
    bool isDeviceSpace() const { return m_isDeviceSpace; }

    // Area of the source that has to be drawn, in the space of the filter.
    const Rect& sourceExtents() const { return m_sourceExtents; }

    // Called with the source drawn in the canvas of the state. Returns the canvas with the result.
    std::shared_ptr<Canvas> apply(const SVGRenderState& state) const;

private:
    struct Node {
        const SVGFilterPrimitiveElement* element;
        std::vector<int> inputs;
        // Subregion and region of its filter, in user space.
        Rect region;
        Rect filterRegion;
        Units units;
        // Part of the result, in the space of the filter, that has to be computed. Not valid when nothing uses it.
        Rect needed;
    };

    void prepareContext(FilterContext& context, const Node& node) const;

    const SVGElement* m_element;
    std::vector<Node> m_nodes;
    Rect m_bbox;
    Rect m_visibleExtents;
    // Area of all the steps, and the part of it where the source is drawn.
    Rect m_workExtents = Rect::Empty;
    Rect m_sourceExtents = Rect::Empty;
    float m_scale = 1.f;
    Transform m_transform;
    Transform m_toDevice;
    bool m_isDeviceSpace = true;
};

} // namespace lunasvg

#endif // LUNASVG_SVGFILTERELEMENT_H
