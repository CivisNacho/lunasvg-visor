#ifndef LUNASVG_CSSGRADIENT_H
#define LUNASVG_CSSGRADIENT_H

#include "graphics.h"

#include <string_view>

namespace lunasvg {

class SVGElement;

// Draws the gradients of a background: conic-gradient(), and linear-gradient() with a place and a size.
// SVG has no conic gradients, so Figma saves them, and the ones with the shape of a diamond, as the background of some HTML.
void fillCssGradients(std::string_view background, const SVGElement* element, const Color& currentColor, const Rect& box, float opacity, Canvas& canvas, const Transform& transform);

} // namespace lunasvg

#endif // LUNASVG_CSSGRADIENT_H
