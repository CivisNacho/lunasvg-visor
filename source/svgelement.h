#ifndef LUNASVG_SVGELEMENT_H
#define LUNASVG_SVGELEMENT_H

#include "lunasvg.h"
#include "svgproperty.h"

#include <optional>
#include <string>
#include <forward_list>
#include <list>
#include <map>

namespace lunasvg {

class Document;
class SVGElement;
class SVGRootElement;

class SVGNode {
public:
    SVGNode(Document* document)
        : m_document(document)
    {}

    virtual ~SVGNode() = default;
    virtual bool isTextNode() const { return false; }
    virtual bool isElement() const { return false; }
    virtual bool isPaintElement() const { return false; }
    virtual bool isFilterPrimitiveElement() const { return false; }
    virtual bool isGraphicsElement() const { return false; }
    virtual bool isGeometryElement() const { return false; }
    virtual bool isTextPositioningElement() const { return false; }

    Document* document() const { return m_document; }
    SVGRootElement* rootElement() const { return m_document->rootElement(); }

    SVGElement* parentElement() const { return m_parentElement; }
    void setParentElement(SVGElement* parent) { m_parentElement = parent; }

    bool isRootElement() const { return m_parentElement == nullptr; }

    virtual std::unique_ptr<SVGNode> clone(bool deep) const = 0;

private:
    SVGNode(const SVGNode&) = delete;
    SVGNode& operator=(const SVGNode&) = delete;
    Document* m_document;
    SVGElement* m_parentElement = nullptr;
};

class SVGTextNode final : public SVGNode {
public:
    SVGTextNode(Document* document);

    bool isTextNode() const final { return true; }

    const std::string& data() const { return m_data; }
    void setData(const std::string& data);

    std::unique_ptr<SVGNode> clone(bool deep) const final;

private:
    std::string m_data;
};

class Attribute {
public:
    Attribute() = default;
    Attribute(int specificity, PropertyID id, std::string value)
        : m_specificity(specificity), m_id(id), m_value(std::move(value))
    {}

    int specificity() const { return m_specificity; }
    PropertyID id() const { return m_id; }
    const std::string& value() const { return m_value; }

private:
    int m_specificity;
    PropertyID m_id;
    std::string m_value;
};

using AttributeList = std::forward_list<Attribute>;

enum class ElementID : uint8_t {
    Unknown = 0,
    Star,
    Circle,
    ClipPath,
    Defs,
    Ellipse,
    FeBlend,
    FeColorMatrix,
    FeComponentTransfer,
    FeComposite,
    FeConvolveMatrix,
    FeDiffuseLighting,
    FeDisplacementMap,
    FeDistantLight,
    FeDropShadow,
    FeFlood,
    FeFuncA,
    FeFuncB,
    FeFuncG,
    FeFuncR,
    FeGaussianBlur,
    FeImage,
    FeMerge,
    FeMergeNode,
    FeMorphology,
    FeOffset,
    FePointLight,
    FeSpecularLighting,
    FeSpotLight,
    FeTile,
    FeTurbulence,
    Filter,
    ForeignObject,
    G,
    Image,
    Line,
    LinearGradient,
    Marker,
    Mask,
    Path,
    Pattern,
    Polygon,
    Polyline,
    RadialGradient,
    Rect,
    Stop,
    Style,
    Svg,
    Switch,
    Symbol,
    Text,
    TextPath,
    Tspan,
    Use,

    HtmlB, // the first one of HTML
    HtmlBlock, // the ones without anything of their own, as <section>
    HtmlBlockquote,
    HtmlBody,
    HtmlBr,
    HtmlCode,
    HtmlDiv,
    HtmlEm,
    HtmlFont,
    HtmlH1,
    HtmlH2,
    HtmlH3,
    HtmlH4,
    HtmlH5,
    HtmlH6,
    HtmlHr,
    HtmlI,
    HtmlImg,
    HtmlLi,
    HtmlOl,
    HtmlOther,
    HtmlP,
    HtmlPre,
    HtmlS,
    HtmlSmall,
    HtmlSpan,
    HtmlStrong,
    HtmlSub,
    HtmlSup,
    HtmlTable,
    HtmlTbody,
    HtmlTd,
    HtmlTh,
    HtmlTr,
    HtmlU,
    HtmlUl
};

constexpr bool isHtmlElement(ElementID id) { return id >= ElementID::HtmlB; }

ElementID elementid(const std::string_view& name);

// The elements inside a <foreignObject>, with the declarations that browsers have for them.
ElementID htmlelementid(std::string_view name, std::string_view* style = nullptr);

using SVGNodeList = std::list<std::unique_ptr<SVGNode>>;
using SVGPropertyList = std::forward_list<SVGProperty*>;

class SVGMarkerElement;
class SVGClipPathElement;
class SVGMaskElement;
class SVGFilterElement;
class SVGPaintElement;
class SVGLayoutState;
class SVGRenderState;

extern const std::string emptyString;

// The custom properties of CSS that an element sees, with their dashes.
using SVGVariables = std::map<std::string, std::string, std::less<>>;

// Replaces every var(--name, fallback) with its value. Returns false if some have neither a value nor a fallback.
bool resolveVariables(std::string& value, const SVGVariables& variables);

// The property that a declaration of CSS sets in an element: the geometry of the shapes is in their attributes.
PropertyID geometryProperty(const SVGElement* element, PropertyID id, std::string& value);

class SVGElement : public SVGNode {
public:
    static std::unique_ptr<SVGElement> create(Document* document, ElementID id);

    SVGElement(Document* document, ElementID id);
    virtual ~SVGElement() = default;

    bool hasAttribute(const std::string_view& name) const;
    const std::string& getAttribute(const std::string_view& name) const;
    bool setAttribute(const std::string_view& name, const std::string& value);

    const Attribute* findAttribute(PropertyID id) const;
    bool hasAttribute(PropertyID id) const;
    const std::string& getAttribute(PropertyID id) const;
    bool setAttribute(int specificity, PropertyID id, const std::string& value);
    void setAttributes(const AttributeList& attributes);
    bool setAttribute(const Attribute& attribute);
    bool setStyle(int specificity, PropertyID id, std::string value);

    // For the animations. The value is also needed if the attribute goes away, because it is the one that is left.
    void replaceAttribute(PropertyID id, const std::string& value, bool isPresent);

    virtual void parseAttribute(PropertyID id, const std::string& value);

    void setVariable(int specificity, const std::string& name, const std::string& value);
    void applyVariables(const SVGVariables& inherited, bool isDark);

    SVGElement* previousElement() const;
    SVGElement* nextElement() const;

    SVGNode* addChild(std::unique_ptr<SVGNode> child);
    SVGNode* insertChild(std::unique_ptr<SVGNode> child, const SVGNode* next); // before another one, or the first one
    void removeChild(const SVGNode* child);
    std::unique_ptr<SVGNode> replaceChild(const SVGNode* child, std::unique_ptr<SVGNode> other);

    // As it is written, without a prefix. It is empty if it does not come from the document.
    const std::string& name() const { return m_name; }
    void setName(std::string_view name) { m_name.assign(name); }
    bool isSameType(const SVGElement* element) const { return m_name == element->m_name; }
    bool isLink() const { return m_name == "a"; }

    // The attributes that are not for drawing, which styles and the controls of HTML can look at.
    const std::string* findOtherAttribute(std::string_view name) const;
    void setOtherAttribute(std::string_view name, std::string value) { m_otherAttributes.emplace_back(name, std::move(value)); }

    // The place among the elements around, starting from one, also with those that are not drawn and have no object.
    int childIndex() const { return m_childIndex; }
    int childCount() const { return m_childCount; }
    void setChildIndex(int index) { m_childIndex = index; }
    int addChildIndex() { return ++m_childCount; }
    SVGNode* firstChild() const;
    SVGNode* lastChild() const;

    ElementID id() const { return m_id; }
    const AttributeList& attributes() const { return m_attributes; }
    const SVGPropertyList& properties() const { return m_properties; }
    const SVGNodeList& children() const { return m_children; }

    virtual Transform localTransform() const { return Transform::Identity; }
    virtual Rect fillBoundingBox() const;
    virtual Rect strokeBoundingBox() const;
    virtual Rect paintBoundingBox() const;
    Rect filteredBoundingBox() const;

    SVGMarkerElement* getMarker(const std::string_view& id) const;
    SVGClipPathElement* getClipper(const std::string_view& id) const;
    SVGMaskElement* getMasker(const std::string_view& id) const;
    SVGFilterElement* getFilter(const std::string_view& id) const;
    SVGPaintElement* getPainter(const std::string_view& id) const;

    SVGElement* elementFromPoint(float x, float y);

    template<typename T>
    void transverse(T callback);

    void addProperty(SVGProperty& value);
    SVGProperty* getProperty(PropertyID id) const;
    Size currentViewportSize() const;

    // The value of transform, with its units and percentages, and those of translate, rotate and scale.
    Transform transformInBox(const Rect& box) const;

    // A point of a box in the syntax of transform-origin.
    Point pointInBox(const Rect& box, std::string_view input) const;
    float font_size() const { return m_font_size; }
    Font font() const; // which is only looked for if it is needed
    float line_height() const { return m_line_height; } // negative for the one of the font

    void cloneChildren(SVGElement* parentElement) const;
    std::unique_ptr<SVGNode> clone(bool deep) const final;

    virtual void build();

    virtual void layoutElement(const SVGLayoutState& state);
    void layoutChildren(SVGLayoutState& state);
    virtual void layout(SVGLayoutState& state);

    void renderChildren(SVGRenderState& state) const;
    virtual void render(SVGRenderState& state) const;

    bool isDisplayNone() const { return m_display == Display::None; }
    bool isOverflowHidden() const { return m_overflow == Overflow::Hidden; }
    bool isVisibilityHidden() const { return m_visibility != Visibility::Visible; }

    bool isHiddenElement() const;
    bool isPointableElement() const;

    const SVGClipPathElement* clipper() const { return m_clipper; }
    const SVGMaskElement* masker() const { return m_masker; }
    MaskMode maskMode() const { return m_mask_mode; }
    const std::vector<const SVGFilterElement*>& filters() const { return m_filters; }
    bool hasClipShape() const { return !m_clip_shape.empty(); }
    const std::string& maskImage() const { return m_mask_image; }
    Path clipShape(FillRule& fillRule) const;
    float opacity() const { return m_opacity; }
    const std::string& blendMode() const { return m_blend_mode; }
    bool isIsolated() const { return m_isolated; }

    bool isElement() const final { return true; }

private:
    mutable Rect m_paintBoundingBox = Rect::Invalid;
    const SVGClipPathElement* m_clipper = nullptr;
    const SVGMaskElement* m_masker = nullptr;
    std::vector<const SVGFilterElement*> m_filters; // one after the other
    // Filters made from the functions of CSS, and the text they come from.
    std::vector<std::shared_ptr<SVGElement>> m_function_filters;
    std::string m_filter_functions;
    std::string m_clip_shape; // the one made with a function of CSS
    std::string m_mask_image; // the one made with gradients of CSS
    std::string m_blend_mode;
    bool m_isolated = false;
    float m_opacity = 1.f;

    float m_font_size = 16.f;
    float m_line_height = -1.f;
    MaskMode m_mask_mode = MaskMode::MatchSource;
    Display m_display = Display::Inline;
    Overflow m_overflow = Overflow::Visible;
    Visibility m_visibility = Visibility::Visible;
    PointerEvents m_pointer_events = PointerEvents::Auto;

    ElementID m_id;
    AttributeList m_attributes;
    std::map<std::string, std::pair<int, std::string>> m_variables;
    SVGPropertyList m_properties;
    SVGNodeList m_children;
    std::string m_name;
    std::vector<std::pair<std::string, std::string>> m_otherAttributes;
    int m_childIndex = 1;
    int m_childCount = 0;
};

inline const SVGElement* toSVGElement(const SVGNode* node)
{
    if(node && node->isElement())
        return static_cast<const SVGElement*>(node);
    return nullptr;
}

inline SVGElement* toSVGElement(SVGNode* node)
{
    if(node && node->isElement())
        return static_cast<SVGElement*>(node);
    return nullptr;
}

inline SVGElement* toSVGElement(const std::unique_ptr<SVGNode>& node)
{
    return toSVGElement(node.get());
}

template<typename T>
inline void SVGElement::transverse(T callback)
{
    callback(this);
    for(const auto& child : m_children) {
        if(auto element = toSVGElement(child)) {
            element->transverse(callback);
        }
    }
}

class SVGStyleElement final : public SVGElement {
public:
    SVGStyleElement(Document* document);
};

class SVGFitToViewBox {
public:
    SVGFitToViewBox(SVGElement* element);

    const SVGRect& viewBox() const { return m_viewBox; }
    const SVGPreserveAspectRatio& preserveAspectRatio() const { return m_preserveAspectRatio; }
    Transform viewBoxToViewTransform(const Size& viewportSize) const;
    Rect getClipRect(const Size& viewportSize) const;

private:
    SVGRect m_viewBox;
    SVGPreserveAspectRatio m_preserveAspectRatio;
};

class SVGURIReference {
public:
    SVGURIReference(SVGElement* element);

    const SVGString& href() const { return m_href; }
    const std::string& hrefString() const { return m_href.value(); }
    SVGElement* getTargetElement(const Document* document) const;

private:
    SVGString m_href;
};

class SVGPaintServer {
public:
    SVGPaintServer() = default;
    SVGPaintServer(const SVGPaintElement* element, const Color& color, float opacity)
        : m_element(element), m_color(color), m_opacity(opacity)
    {}

    enum class Context : uint8_t { None, Fill, Stroke };

    // The paint of the shape that a marker is drawn for, or of the <use> that makes the copy.
    SVGPaintServer(Context context, float opacity)
        : m_opacity(opacity), m_context(context)
    {}

    bool isRenderable() const { return m_opacity > 0.f && (m_element || m_color.alpha() > 0 || m_context != Context::None); }

    const SVGPaintElement* element() const { return m_element; }
    const Color& color() const { return  m_color; }
    float opacity() const { return m_opacity; }

    bool applyPaint(SVGRenderState& state) const;

private:
    const SVGPaintElement* m_element = nullptr;
    Color m_color = Color::Transparent;
    float m_opacity = 0.f;
    Context m_context = Context::None;
};

class SVGGraphicsElement : public SVGElement {
public:
    SVGGraphicsElement(Document* document, ElementID id);

    bool isGraphicsElement() const final { return true; }

    const SVGTransform& transform() const { return m_transform; }
    Transform localTransform() const override;
    void layoutElement(const SVGLayoutState& state) override;

    SVGPaintServer getPaintServer(const Paint& paint, float opacity) const;
    StrokeData getStrokeData(const SVGLayoutState& state) const;

protected:
    // The transform with its origin at a point of a box, in the syntax of transform-origin.
    Transform transformAround(const Rect& box, std::string_view origin) const;

private:
    SVGTransform m_transform;
    bool m_hasStyleTransform = false; // which depends on the box
    bool m_hasTransformOrigin = false;
    bool m_isOffset = false; // the motion is the one of offset-path
    std::optional<Transform> m_motion;
};

class SVGSVGElement : public SVGGraphicsElement, public SVGFitToViewBox {
public:
    SVGSVGElement(Document* document);

    void layoutElement(const SVGLayoutState& state) override;

    const SVGLength& x() const { return m_x; }
    const SVGLength& y() const { return m_y; }
    const SVGLength& width() const { return m_width; }
    const SVGLength& height() const { return m_height; }

    // The size of its box, when it is inside HTML.
    void setSize(const Size& size);

    Transform localTransform() const override;
    void render(SVGRenderState& state) const override;

private:
    Color m_background_color = Color::Transparent;
    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
};

class SVGRootElement final : public SVGSVGElement {
public:
    SVGRootElement(Document* document);

    float intrinsicWidth() const { return m_intrinsicWidth; }
    float intrinsicHeight() const { return m_intrinsicHeight; }

    void setNeedsLayout() { m_intrinsicWidth = -1.f; }
    bool needsLayout() const { return m_intrinsicWidth == -1.f; }

    SVGRootElement* layoutIfNeeded();

    SVGElement* getElementById(const std::string_view& id) const;
    void addElementById(const std::string& id, SVGElement* element);
    void layout(SVGLayoutState& state) final;

    void forceLayout();

private:
    std::map<std::string, SVGElement*, std::less<>> m_idCache;
    float m_intrinsicWidth{-1.f};
    float m_intrinsicHeight{-1.f};
};

class SVGUseElement final : public SVGGraphicsElement, public SVGURIReference {
public:
    SVGUseElement(Document* document);

    const SVGLength& x() const { return m_x; }
    const SVGLength& y() const { return m_y; }
    const SVGLength& width() const { return m_width; }
    const SVGLength& height() const { return m_height; }

    const SVGPaintServer& fill() const { return m_fill; }
    const SVGPaintServer& stroke() const { return m_stroke; }

    void layoutElement(const SVGLayoutState& state) final;
    Transform localTransform() const final;
    void render(SVGRenderState& state) const final;
    void build() final;

private:
    std::unique_ptr<SVGElement> cloneTargetElement(SVGElement* targetElement);
    SVGPaintServer m_fill;
    SVGPaintServer m_stroke;
    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
};

// Only images embedded in the document are loaded.
std::string decodeDataResource(const std::string& href);
Bitmap loadImageResource(const std::string& href);

class SVGImageElement final : public SVGGraphicsElement {
public:
    SVGImageElement(Document* document);

    const SVGLength& x() const { return m_x; }
    const SVGLength& y() const { return m_y; }
    const SVGLength& width() const { return m_width; }
    const SVGLength& height() const { return m_height; }
    const SVGPreserveAspectRatio& preserveAspectRatio() const { return m_preserveAspectRatio; }
    const Bitmap& image() const { return m_image; }

    Rect fillBoundingBox() const final;
    Rect strokeBoundingBox() const final;
    void render(SVGRenderState& state) const final;
    void parseAttribute(PropertyID id, const std::string& value) final;

private:
    Size imageSize() const;
    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
    SVGPreserveAspectRatio m_preserveAspectRatio;
    Bitmap m_image;
    std::unique_ptr<Document> m_document; // an SVG inside this one
};

class SVGSymbolElement final : public SVGGraphicsElement, public SVGFitToViewBox {
public:
    SVGSymbolElement(Document* document);
};

class SVGGElement final : public SVGGraphicsElement {
public:
    SVGGElement(Document* document, ElementID id = ElementID::G);

    void build() final;

    void render(SVGRenderState& state) const final;
};

class SVGDefsElement final : public SVGGraphicsElement {
public:
    SVGDefsElement(Document* document);
};

class SVGMarkerElement final : public SVGElement, public SVGFitToViewBox {
public:
    SVGMarkerElement(Document* document);

    const SVGLength& refX() const { return m_refX; }
    const SVGLength& refY() const { return m_refY; }
    const SVGLength& markerWidth() const { return m_markerWidth; }
    const SVGLength& markerHeight() const { return m_markerHeight; }
    const SVGEnumeration<MarkerUnits>& markerUnits() const { return m_markerUnits; }
    const SVGAngle& orient() const { return m_orient; }

    Point refPoint() const;
    Size markerSize() const;

    Transform markerTransform(const Point& origin, float angle, float strokeWidth) const;
    Rect markerBoundingBox(const Point& origin, float angle, float strokeWidth) const;
    void renderMarker(SVGRenderState& state, const Point& origin, float angle, float strokeWidth) const;

    Transform localTransform() const final;

private:
    SVGLength m_refX;
    SVGLength m_refY;
    SVGLength m_markerWidth;
    SVGLength m_markerHeight;
    SVGEnumeration<MarkerUnits> m_markerUnits;
    SVGAngle m_orient;
};

class SVGClipPathElement final : public SVGGraphicsElement {
public:
    SVGClipPathElement(Document* document);

    const SVGEnumeration<Units>& clipPathUnits() const { return m_clipPathUnits; }
    Rect clipBoundingBox(const SVGElement* element) const;

    void applyClipMask(SVGRenderState& state) const;
    void applyClipPath(SVGRenderState& state) const;

    bool requiresMasking() const;

private:
    SVGEnumeration<Units> m_clipPathUnits;
};

class SVGMaskElement final : public SVGElement {
public:
    SVGMaskElement(Document* document);

    const SVGLength& x() const { return m_x; }
    const SVGLength& y() const { return m_y; }
    const SVGLength& width() const { return m_width; }
    const SVGLength& height() const { return m_height; }
    const SVGEnumeration<Units>& maskUnits() const { return m_maskUnits; }
    const SVGEnumeration<Units>& maskContentUnits() const { return m_maskContentUnits; }

    Rect maskRect(const SVGElement* element) const;
    Rect maskBoundingBox(const SVGElement* element) const;
    void applyMask(SVGRenderState& state) const;

    void layoutElement(const SVGLayoutState& state) final;

private:
    SVGLength m_x;
    SVGLength m_y;
    SVGLength m_width;
    SVGLength m_height;
    SVGEnumeration<Units> m_maskUnits;
    SVGEnumeration<Units> m_maskContentUnits;
    MaskType m_mask_type = MaskType::Luminance;
    bool m_isLinear = false;
};

std::unique_ptr<Document> loadDocumentResource(const std::string& href);
Bitmap loadImageResource(const std::string& href);

} // namespace lunasvg

#endif // LUNASVG_SVGELEMENT_H
