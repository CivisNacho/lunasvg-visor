#ifndef LUNASVG_SVGRENDERSTATE_H
#define LUNASVG_SVGRENDERSTATE_H

#include "svgelement.h"

namespace lunasvg {

class SVGFilterOperation;

enum class SVGRenderMode {
    Painting,
    Clipping
};

class SVGBlendInfo {
public:
    explicit SVGBlendInfo(const SVGElement* element);
    bool requiresCompositing(SVGRenderMode mode) const;
    const SVGClipPathElement* clipper() const { return m_clipper; }
    const SVGMaskElement* masker() const { return m_masker; }
    const std::vector<const SVGFilterElement*>& filters() const { return m_filters; }
    bool hasClipShape() const { return m_hasClipShape; }
    float opacity() const { return m_opacity; }
    const std::string& blendMode() const { return m_blend_mode; }

private:
    const SVGClipPathElement* m_clipper;
    const SVGMaskElement* m_masker;
    const std::vector<const SVGFilterElement*>& m_filters;
    const std::string& m_blend_mode;
    const bool m_isolated;
    const bool m_hasClipShape;
    const bool m_hasMaskImage;
    const float m_opacity;
};

class SVGRenderState {
public:
    SVGRenderState(const SVGElement* element, const SVGRenderState& parent, const Transform& localTransform)
        : m_element(element), m_parent(&parent), m_currentTransform(parent.currentTransform() * localTransform)
        , m_mode(parent.mode()), m_canvas(parent.canvas())
    {}

    SVGRenderState(const SVGElement* element, const SVGRenderState* parent, const Transform& currentTransform, SVGRenderMode mode, std::shared_ptr<Canvas> canvas)
        : m_element(element), m_parent(parent), m_currentTransform(currentTransform), m_mode(mode), m_canvas(std::move(canvas))
    {}

    // For the paint of the element of another state, around this one, that is used in this one.
    SVGRenderState(const SVGRenderState& other, const SVGRenderState& user)
        : m_element(other.element()), m_parent(other.parent()), m_currentTransform(other.currentTransform())
        , m_paintTransform(user.paintTransform() * user.currentTransform().inverse() * other.currentTransform()), m_mode(user.mode()), m_canvas(user.canvas())
    {}

    Canvas& operator*() const { return *m_canvas; }
    Canvas* operator->() const { return &*m_canvas; }

    const SVGElement* element() const { return m_element; }
    const SVGRenderState* parent() const { return m_parent; }
    const Transform& currentTransform() const { return m_currentTransform; }
    const Transform& paintTransform() const { return m_paintTransform; } // from the space of the paint to the one of the shape
    const SVGRenderMode mode() const { return m_mode; }
    const std::shared_ptr<Canvas>& canvas() const { return m_canvas; }

    Rect fillBoundingBox() const { return m_element->fillBoundingBox(); }
    Rect paintBoundingBox() const { return m_element->paintBoundingBox(); }

    bool hasCycleReference(const SVGElement* element) const;

    void beginGroup(const SVGBlendInfo& blendInfo);
    void endGroup(const SVGBlendInfo& blendInfo);

private:
    const SVGElement* m_element;
    const SVGRenderState* m_parent;
    Transform m_currentTransform;
    Transform m_paintTransform;
    const SVGRenderMode m_mode;
    std::shared_ptr<Canvas> m_canvas;
    std::shared_ptr<SVGFilterOperation> m_filterOperation;
};

} // namespace lunasvg

#endif // LUNASVG_SVGRENDERSTATE_H
