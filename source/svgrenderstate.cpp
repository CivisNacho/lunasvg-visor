#include "svgrenderstate.h"
#include "svgfilterelement.h"

namespace lunasvg {

SVGBlendInfo::SVGBlendInfo(const SVGElement* element)
    : m_clipper(element->clipper())
    , m_masker(element->masker())
    , m_filter(element->filter())
    , m_blend_mode(element->blendMode())
    , m_isolated(element->isIsolated())
    , m_opacity(element->opacity())
{
}

bool SVGBlendInfo::requiresCompositing(SVGRenderMode mode) const
{
    return (m_clipper && m_clipper->requiresMasking()) || (mode == SVGRenderMode::Painting && (m_masker || m_filter || !m_blend_mode.empty() || m_isolated || m_opacity < 1.f));
}

bool SVGRenderState::hasCycleReference(const SVGElement* element) const
{
    auto current = this;
    do {
        if(element == current->element())
            return true;
        current = current->parent();
    } while(current);
    return false;
}

void SVGRenderState::beginGroup(const SVGBlendInfo& blendInfo)
{
    auto requiresCompositing = blendInfo.requiresCompositing(m_mode);
    if(requiresCompositing) {
        auto boundingBox = m_currentTransform.mapRect(m_element->paintBoundingBox());
        boundingBox.intersect(m_canvas->extents());
        if(blendInfo.filter() && m_mode == SVGRenderMode::Painting) {
            // The source has to be drawn beyond the visible part, because the filter can bring in what is around it.
            m_filterOperation = std::make_shared<SVGFilterOperation>(blendInfo.filter(), *this, boundingBox);
            m_canvas = Canvas::create(m_filterOperation->sourceExtents());
            if(m_filterOperation->scale() < 1.f) {
                m_currentTransform.postScale(m_filterOperation->scale(), m_filterOperation->scale());
            }
        } else {
            m_canvas = Canvas::create(boundingBox);
        }
    } else {
        m_canvas->save();
    }

    if(!requiresCompositing && blendInfo.clipper()) {
        blendInfo.clipper()->applyClipPath(*this);
    }
}

void SVGRenderState::endGroup(const SVGBlendInfo& blendInfo)
{
    if(m_canvas == m_parent->canvas()) {
        m_canvas->restore();
        return;
    }

    auto opacity = m_mode == SVGRenderMode::Clipping ? 1.f : blendInfo.opacity();
    if(m_filterOperation)
        m_canvas = m_filterOperation->apply(*this);
    if(blendInfo.clipper())
        blendInfo.clipper()->applyClipMask(*this);
    if(m_mode == SVGRenderMode::Painting && blendInfo.masker()) {
        blendInfo.masker()->applyMask(*this);
    }

    if(m_mode == SVGRenderMode::Painting && !blendInfo.blendMode().empty()) {
        if(m_filterOperation && m_filterOperation->scale() < 1.f) {
            auto canvas = Canvas::create(m_parent->m_canvas->extents());
            canvas->blendScaledCanvas(*m_canvas, 1.f / m_filterOperation->scale(), 1.f);
            m_canvas = std::move(canvas);
        }

        mixWithBackdrop(*m_canvas, *m_parent->m_canvas, blendInfo.blendMode());
        m_parent->m_canvas->blendCanvas(*m_canvas, BlendMode::Src_Over, opacity);
    } else if(m_filterOperation && m_filterOperation->scale() < 1.f) {
        m_parent->m_canvas->blendScaledCanvas(*m_canvas, 1.f / m_filterOperation->scale(), opacity);
    } else {
        m_parent->m_canvas->blendCanvas(*m_canvas, BlendMode::Src_Over, opacity);
    }
}

} // namespace lunasvg
