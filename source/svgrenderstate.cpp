#include "svgrenderstate.h"
#include "svgfilterelement.h"
#include "cssgradient.h"

#include <algorithm>

namespace lunasvg {

SVGBlendInfo::SVGBlendInfo(const SVGElement* element)
    : m_clipper(element->clipper())
    , m_masker(element->masker())
    , m_filters(element->filters())
    , m_blend_mode(element->blendMode())
    , m_isolated(element->isIsolated())
    , m_hasClipShape(element->hasClipShape())
    , m_hasMaskImage(!element->maskImage().empty())
    , m_opacity(element->opacity())
{
}

bool SVGBlendInfo::requiresCompositing(SVGRenderMode mode) const
{
    return (m_clipper && m_clipper->requiresMasking()) || (mode == SVGRenderMode::Painting && (m_masker || m_hasMaskImage || !m_filters.empty() || !m_blend_mode.empty() || m_isolated || m_opacity < 1.f));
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
        // An <feImage> can draw the element that is filtered, and then it is drawn as it is.
        auto isInside = [this](const SVGFilterElement* filter) {
            const auto& children = filter->children();
            return std::any_of(children.begin(), children.end(), [this](const auto& child) { return child->isElement() && hasCycleReference(toSVGElement(child)); });
        };

        const auto& filters = blendInfo.filters();
        if(!filters.empty() && m_mode == SVGRenderMode::Painting && std::none_of(filters.begin(), filters.end(), isInside)) {
            // The source has to be drawn beyond the visible part, because the filter can bring in what is around it.
            m_filterOperation = std::make_shared<SVGFilterOperation>(filters, *this, boundingBox);
            m_canvas = Canvas::create(m_filterOperation->sourceExtents());
            m_currentTransform = m_filterOperation->transform();
        } else {
            m_canvas = Canvas::create(boundingBox);
        }
    } else {
        m_canvas->save();
    }

    if(!requiresCompositing && blendInfo.clipper()) {
        blendInfo.clipper()->applyClipPath(*this);
    }

    if(!requiresCompositing && blendInfo.hasClipShape()) {
        FillRule fillRule;
        const auto path = m_element->clipShape(fillRule);
        if(path.isEmpty())
            m_canvas->clipRect(Rect::Empty, FillRule::NonZero, Transform::Identity);
        else
            m_canvas->clipPath(path, fillRule, m_currentTransform);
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
    if(blendInfo.hasClipShape()) {
        FillRule fillRule;
        const auto path = m_element->clipShape(fillRule);
        auto mask = Canvas::create(m_canvas->extents());
        mask->setColor(Color::White);
        if(!path.isEmpty())
            mask->fillPath(path, fillRule, m_currentTransform);
        m_canvas->blendCanvas(*mask, BlendMode::Dst_In, 1.f);
    }

    if(m_mode == SVGRenderMode::Painting && blendInfo.masker()) {
        blendInfo.masker()->applyMask(*this);
    }

    if(m_mode == SVGRenderMode::Painting && !m_element->maskImage().empty()) {
        // It is repeated around the box, which leaves out the stroke.
        const auto box = m_element->fillBoundingBox();
        auto mask = Canvas::create(m_canvas->extents());
        for(int i = 0; i < 9; ++i)
            fillCssGradients(m_element->maskImage(), m_element, Color::Black, Rect(box.x + (i % 3 - 1) * box.w, box.y + (i / 3 - 1) * box.h, box.w, box.h), 1.f, *mask, m_currentTransform);
        if(m_element->maskMode() == MaskMode::Luminance)
            mask->convertToLuminanceMask(false);
        m_canvas->blendCanvas(*mask, BlendMode::Dst_In, 1.f);
    }

    if(m_mode == SVGRenderMode::Painting && !blendInfo.blendMode().empty()) {
        if(m_filterOperation && !m_filterOperation->isDeviceSpace()) {
            auto canvas = Canvas::create(m_parent->m_canvas->extents());
            canvas->blendCanvas(*m_canvas, m_filterOperation->toDevice(), 1.f);
            m_canvas = std::move(canvas);
        }

        mixWithBackdrop(*m_canvas, *m_parent->m_canvas, blendInfo.blendMode());
        m_parent->m_canvas->blendCanvas(*m_canvas, BlendMode::Src_Over, opacity);
    } else if(m_filterOperation && !m_filterOperation->isDeviceSpace()) {
        m_parent->m_canvas->blendCanvas(*m_canvas, m_filterOperation->toDevice(), opacity);
    } else {
        m_parent->m_canvas->blendCanvas(*m_canvas, BlendMode::Src_Over, opacity);
    }
}

} // namespace lunasvg
