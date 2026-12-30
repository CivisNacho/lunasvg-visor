#ifndef LUNASVG_HTMLLAYOUT_H
#define LUNASVG_HTMLLAYOUT_H

#include "textshaping.h"

#include <vector>

namespace lunasvg {

class HTMLElement;
class SVGElement;
class SVGForeignObjectElement;

// Something to draw, in the coordinates of the box it is in.
struct HtmlItem {
    enum class Type : uint8_t { Box, Text, Bullet, Image, Positioned };

    Type type = Type::Box;
    Rect rect; // for a text, where it starts and how wide it is
    Rect clip; // of the boxes around that hide what goes out of them
    bool isClipped = false;
    GlyphRun glyphs;
    const SVGElement* element = nullptr; // the one with the style, the image or the drawing
    int layer = 0; // the higher ones are above
};

struct HtmlBox {
    float width = 0.f; // with the padding and the borders, but not the margins
    float height = 0.f;
    float baseline = -1.f; // of the last line, from the top, or a negative number if there is none
    float captionHeight = 0.f; // of the titles above a table, which are out of its borders
    float marginTop = 0.f; // of what it has inside, when nothing separates it from what is above
    float marginBottom = 0.f;
    std::vector<HtmlItem> items;
};

// Lays out the HTML inside a <foreignObject>: paragraphs, inline text, boxes, positioned ones, flexible boxes and tables.
HtmlBox layoutHtml(const SVGForeignObjectElement* element, float width, float height);

} // namespace lunasvg

#endif // LUNASVG_HTMLLAYOUT_H
