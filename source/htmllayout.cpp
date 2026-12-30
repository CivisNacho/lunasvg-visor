#include "htmllayout.h"
#include "htmlelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <numeric>
#include <unordered_map>

namespace lunasvg {

namespace {

constexpr float kInfinite = 1e9f;
constexpr float kNoHeight = -1.f;
constexpr int kMaxDepth = 64; // of boxes inside boxes: beyond it, a document is not a real one
constexpr size_t kMaxWork = 20000000; // characters, more or less, that are placed: the boxes inside boxes can be placed several times
constexpr size_t kBoxWork = 50; // what a box costs
constexpr char32_t kBox = 0xFFFC; // in the place of a box in the middle of the text
constexpr char32_t kNewLine = 0x2028;

using NodeList = std::vector<const SVGNode*>;

struct Edges {
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;
    float left = 0.f;

    float horizontal() const { return left + right; }
    float vertical() const { return top + bottom; }
};

const HTMLElement* toHtmlElement(const SVGNode* node)
{
    const auto element = toSVGElement(node);
    return element && isHtmlElement(element->id()) ? static_cast<const HTMLElement*>(element) : nullptr;
}

float resolveLength(const Length& length, float extent)
{
    return length.resolve([&](const Length& part) {
        if(part.units() != LengthUnits::Percent)
            return part.value();
        return extent < kInfinite ? part.value() * extent / 100.f : 0.f;
    });
}

Edges marginsOf(const HtmlStyle& style, float extent)
{
    return {resolveLength(style.margins[HtmlTop], extent), resolveLength(style.margins[HtmlRight], extent),
        resolveLength(style.margins[HtmlBottom], extent), resolveLength(style.margins[HtmlLeft], extent)};
}

// The padding and the borders.
Edges insetsOf(const HtmlStyle& style, float extent)
{
    auto side = [&](int index) { return std::max(0.f, resolveLength(style.paddings[index], extent)) + style.borders[index].width; };
    return {side(HtmlTop), side(HtmlRight), side(HtmlBottom), side(HtmlLeft)};
}

bool isDrawn(const HtmlStyle& style)
{
    return style.background.isVisible() || style.hasShadow || !style.gradients.empty() || style.backdropBlur > 0.f || style.outline.width > 0.f || std::any_of(style.borders, style.borders + 4, [](const auto& border) { return border.width > 0.f; });
}

bool isInline(HtmlDisplay display)
{
    return display == HtmlDisplay::Inline || display == HtmlDisplay::InlineBlock || display == HtmlDisplay::InlineFlex
        || display == HtmlDisplay::InlineTable;
}

void append(std::vector<HtmlItem>& items, HtmlBox&& box, float x, float y)
{
    for(auto& item : box.items) {
        item.rect.move(x, y);
        item.clip.move(x, y);
        items.push_back(std::move(item));
    }
}

bool isOutOfFlow(const HtmlStyle& style) { return style.position == HtmlPosition::Absolute || style.position == HtmlPosition::Fixed; }

// Where a positioned box would be if it were not. Its place is known once the box that contains it has a size.
HtmlItem positionedItem(const HTMLElement* element, float x, float y)
{
    HtmlItem item;
    item.type = HtmlItem::Type::Positioned;
    item.element = element;
    item.rect = Rect(x, y, 0.f, 0.f);
    return item;
}

bool isIdeograph(char32_t c)
{
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF01 && c <= 0xFF60) || (c >= 0x20000 && c <= 0x3FFFF);
}

bool isOpening(char32_t c) { return c == '(' || c == '[' || c == '{' || (c >= 0x3008 && c <= 0x3011 && c % 2 == 0) || c == 0x3014 || c == 0xFF08; }
bool isClosing(char32_t c)
{
    return c == ')' || c == ']' || c == '}' || c == ',' || c == '.' || c == ':' || c == ';' || c == '!' || c == '?' || c == 0x3001 || c == 0x3002
        || (c >= 0x3009 && c <= 0x3011 && c % 2 == 1) || c == 0x3015 || c == 0xFF01 || c == 0xFF09 || c == 0xFF0C || c == 0xFF0E || c == 0xFF1A || c == 0xFF1B || c == 0xFF1F;
}

bool isAlphanumeric(char32_t c) { return (c >= '0' && c <= '9') || IS_ALPHA(static_cast<int>(c)) || (c >= 0xC0 && c < 0x2000); }

// Two margins that touch each other are the largest of them. The negative ones are taken from it.
float collapseMargins(float a, float b)
{
    if(a >= 0.f && b >= 0.f)
        return std::max(a, b);
    return a < 0.f && b < 0.f ? std::min(a, b) : a + b;
}

// Whether a line can end between a character and the next one. The other one is before them.
bool canBreakBetween(char32_t a, char32_t b, char32_t before)
{
    if(b == ' ' || b == '\t' || b == 0xA0 || a == 0xA0 || b == 0x200B || a == 0x2060 || b == 0x2060)
        return false;
    if(a == ' ' || a == '\t' || a == 0x200B || a == 0xAD)
        return true;
    if(isOpening(a) || isClosing(b))
        return false;
    if(a == '}' && b == '{')
        return true;
    if(a == kBox || b == kBox || isIdeograph(a) || isIdeograph(b))
        return true;
    if(a == '-' || a == 0x2010)
        return isAlphanumeric(b) && (!(b >= '0' && b <= '9') || isAlphanumeric(before)); // and not after the sign of a number
    return a == 0x2013 || a == 0x2014 || (a == '/' && isAlphanumeric(b) && !(b >= '0' && b <= '9'));
}

// The space above and below the baseline.
struct LineMetrics {
    float ascent = 0.f;
    float descent = 0.f;

    void unite(float otherAscent, float otherDescent)
    {
        ascent = std::max(ascent, otherAscent);
        descent = std::max(descent, otherDescent);
    }
};

float roundedAscent(const Font& font) { return std::round(font.ascent()); }
float roundedDescent(const Font& font) { return std::round(-font.descent()); }

// The metrics of a font in a line, with the space that the height of the line adds or takes.
LineMetrics lineMetricsOf(const Font& font, float lineHeight)
{
    const auto ascent = roundedAscent(font);
    const auto descent = roundedDescent(font);
    if(lineHeight < 0.f)
        lineHeight = ascent + descent + std::max(0.f, std::round(font.lineGap()));
    const auto above = ascent + std::floor((lineHeight - ascent - descent) / 2.f);
    return {above, lineHeight - above};
}

class Layout {
public:
    HtmlBox layoutRoot(const HtmlStyle& style, const SVGElement* container, float width, float height);

private:
    // A box of a flexible box. The text between the elements is a box too.
    struct Item {
        const HTMLElement* element = nullptr;
        NodeList nodes;
        Edges margins;
        HtmlBox box;
        float size = 0.f;
        float minSize = 0.f;
    };

    std::vector<Item> itemsOf(const HTMLElement* element, float width, HtmlBox& box) const;
    void layoutItem(Item& item, const HTMLElement* container, float width, float height, float itemWidth, float itemHeight);
    void stretchItem(Item& item, const HTMLElement* container, float width, float height, float itemHeight);

    HtmlBox layoutNodes(const HtmlStyle& style, const SVGElement* container, const NodeList& nodes, float width, float height, float& usedWidth, bool opensTop = false, bool opensBottom = false);
    HtmlBox layoutContents(const HTMLElement* element, float width, float height, float& usedWidth, bool opensTop = false, bool opensBottom = false);
    HtmlBox layoutDisplay(const HTMLElement* element, float width, float height, float& usedWidth, bool opensTop, bool opensBottom);
    HtmlBox layoutFlex(const HTMLElement* element, float width, float height, float& usedWidth);
    HtmlBox layoutTable(const HTMLElement* element, float width, float& usedWidth);

    // Puts the positioned boxes in the one that contains them.
    void placePositioned(HtmlBox& box, const Rect& block, bool isRoot);
    HtmlBox layoutReplaced(const HTMLElement* element, float width, float height);

    // The box of an element. If it is fitted, it is as wide as its content instead of all the space there is.
    HtmlBox layoutBox(const HTMLElement* element, float available, float availableHeight, bool isFitted, float forcedWidth = -1.f, float forcedHeight = -1.f, bool sharesMargins = false);

    // The width that the content of an element takes, with the same rules.
    float contentWidth(const HTMLElement* element, float available, bool isFitted, float forcedWidth);

    // The widths of the content of an element without breaking its lines, and breaking them everywhere it can be done.
    float maxContentWidth(const HTMLElement* element);
    float minContentWidth(const HTMLElement* element);
    float measureContent(const HTMLElement* element, float width);

    std::unordered_map<const HTMLElement*, float> m_maxWidths;
    std::unordered_map<const HTMLElement*, float> m_minWidths;
    const HTMLElement* m_stretched = nullptr;
    int m_depth = 0;
    size_t m_work = 0;
};

NodeList childrenOf(const SVGElement* element)
{
    NodeList nodes;
    for(const auto& child : element->children())
        nodes.push_back(child.get());
    return nodes;
}

// The text and the boxes that go in lines, one after the other.
class InlineLayout {
public:
    InlineLayout(const HtmlStyle& style, const SVGElement* container, float width)
        : m_style(style), m_container(container), m_width(width)
    {}

    size_t length() const { return m_text.length(); }

    // The space between two blocks is not text.
    bool isBlank() const
    {
        return std::all_of(m_text.begin(), m_text.end(), [](auto character) { return character == ' '; })
            && std::none_of(m_characters.begin(), m_characters.end(), [](const auto& character) { return character.style->keepsSpaces; });
    }

    void addText(const SVGTextNode* node, const HtmlStyle& style, const SVGElement* element);
    void addNewLine(const HtmlStyle& style, const SVGElement* element) { addCharacter(kNewLine, style, element); }
    void addBox(HtmlBox&& box, const Edges& margins, const HtmlStyle& style, const SVGElement* element);
    void addSpace(float width, const HtmlStyle& style, const SVGElement* element);
    void addPositioned(const HTMLElement* element, const HtmlStyle& style, const SVGElement* parent);

    // Puts the lines under the ones that are already in the box.
    void finish(HtmlBox& box, float& usedWidth);

private:
    struct Character {
        const HtmlStyle* style;
        const SVGElement* element;
        int box = -1;
    };

    struct InlineBox {
        HtmlBox box;
        Edges margins;
        bool isSpace = false; // the margin, border or padding of an element in the middle of the text
    };

    struct Run {
        size_t start = 0;
        size_t end = 0;
        Font font;
        TextStyle textStyle;
        uint8_t level = 0;
    };

    void addCharacter(char32_t character, const HtmlStyle& style, const SVGElement* element, int box = -1)
    {
        m_text.push_back(character);
        m_characters.push_back({&style, element, box});
    }

    void makeRuns();
    void addLine(size_t start, size_t end, HtmlBox& box, float& usedWidth, bool isLast);
    float baselineShift(const SVGElement* element) const;
    Point relativeShift(const SVGElement* element) const;
    const HtmlStyle& styleOf(const SVGElement* element) const
    {
        return element == m_container || !isHtmlElement(element->id()) ? m_style : static_cast<const HTMLElement*>(element)->style();
    }

    const HtmlStyle& m_style;
    const SVGElement* m_container;
    const float m_width;
    std::u32string m_text;
    std::vector<Character> m_characters;
    std::vector<InlineBox> m_boxes;
    std::vector<Run> m_runs;
    std::vector<float> m_spacing;
    std::vector<float> m_advances;
};

void InlineLayout::addText(const SVGTextNode* node, const HtmlStyle& style, const SVGElement* element)
{
    const auto& data = node->data();
    plutovg_text_iterator_t it;
    plutovg_text_iterator_init(&it, data.data(), static_cast<int>(data.length()), PLUTOVG_TEXT_ENCODING_UTF8);
    auto isWordStart = m_text.empty() || m_text.back() == ' ' || m_text.back() == kNewLine;
    while(plutovg_text_iterator_has_next(&it)) {
        char32_t character = plutovg_text_iterator_next(&it);
        if(character == '\r')
            continue;
        if(character == '\n') {
            if(style.keepsNewlines) {
                addNewLine(style, element);
                continue;
            }

            character = ' ';
        }

        if(character == '\t' && !style.keepsSpaces)
            character = ' ';
        if(character == ' ' && !style.keepsSpaces) {
            // The boxes of no width, as the padding of an element, do not come between two spaces.
            auto last = m_text.length();
            while(last > 0 && m_text[last - 1] == kBox && m_boxes[m_characters[last - 1].box].isSpace)
                --last;
            if(last == 0 || m_text[last - 1] == kNewLine || (m_text[last - 1] == ' ' && !m_characters[last - 1].style->keepsSpaces)) {
                continue;
            }
        }

        if(character == '\t') {
            for(int i = 0; i < 8; ++i)
                addCharacter(' ', style, element);
            continue;
        }

        if(style.textTransform == TextTransform::Uppercase || (style.textTransform == TextTransform::Capitalize && isWordStart))
            character = changeCase(character, true);
        else if(style.textTransform == TextTransform::Lowercase)
            character = changeCase(character, false);
        isWordStart = character == ' ';
        addCharacter(character, style, element);
    }
}

void InlineLayout::addBox(HtmlBox&& box, const Edges& margins, const HtmlStyle& style, const SVGElement* element)
{
    m_boxes.push_back({std::move(box), margins, false});
    addCharacter(kBox, style, element, static_cast<int>(m_boxes.size()) - 1);
}

void InlineLayout::addSpace(float width, const HtmlStyle& style, const SVGElement* element)
{
    HtmlBox box;
    box.width = width;
    m_boxes.push_back({std::move(box), Edges(), true});
    addCharacter(kBox, style, element, static_cast<int>(m_boxes.size()) - 1);
}

void InlineLayout::addPositioned(const HTMLElement* element, const HtmlStyle& style, const SVGElement* parent)
{
    HtmlBox box;
    box.items.push_back(positionedItem(element, 0.f, 0.f));
    m_boxes.push_back({std::move(box), Edges(), true});
    addCharacter(kBox, style, parent, static_cast<int>(m_boxes.size()) - 1);
}

void InlineLayout::makeRuns()
{
    const std::u32string_view text(m_text);
    const auto levels = bidiLevels(text, m_style.isRightToLeft);
    m_spacing.assign(text.length(), 0.f);
    m_advances.assign(text.length(), 0.f);
    Run run;
    auto finishRun = [&](size_t end) {
        run.end = end;
        if(run.start < run.end)
            m_runs.push_back(run);
        run.start = end;
    };

    for(size_t i = 0; i < text.length(); ++i) {
        const auto& style = *m_characters[i].style;
        const auto isSpecial = text[i] == kBox || text[i] == kNewLine;
        const auto script = scriptOfCharacter(text[i]);
        const auto level = levels.empty() ? uint8_t(0) : levels[i];
        if(!isSpecial) {
            if(!isCursiveScript(script))
                m_spacing[i] = style.letterSpacing;
            if(text[i] == ' ') {
                m_spacing[i] += style.wordSpacing;
            }
        }

        const auto isSameElement = i > run.start && m_characters[i].element == m_characters[i - 1].element;
        if(isSameElement && !isSpecial && isClusterContinuation(text, i))
            continue;
        const auto font = isSpecial ? style.font : fontForText(style.font, style.weight, style.isItalic, text, i);
        const auto isColor = !isSpecial && (isColorEmoji(text, i) || font.face().get() == style.font.face().get());
        const auto isSameRun = isSameElement && !isSpecial && text[i - 1] != kBox && text[i - 1] != kNewLine && level == run.level
            && font.face().get() == run.font.face().get() && isColor == run.textStyle.isColor && (!script || !run.textStyle.script || script == run.textStyle.script);
        if(!isSameRun) {
            finishRun(i);
            run.font = font;
            run.level = level;
            run.textStyle = TextStyle();
            run.textStyle.weight = style.weight;
            run.textStyle.isItalic = style.isItalic;
            run.textStyle.isColor = isColor;
            run.textStyle.features = &style.features;
            run.textStyle.isRightToLeft = level % 2 == 1;
        }

        if(script) {
            run.textStyle.script = script;
        }
    }

    finishRun(text.length());
    for(const auto& piece : m_runs) {
        if(const auto box = m_characters[piece.start].box; box >= 0)
            m_advances[piece.start] = m_boxes[box].box.width + m_boxes[box].margins.horizontal();
        else if(text[piece.start] != kNewLine) {
            GlyphRun(text, 0, piece.start, piece.end - piece.start, piece.font, piece.textStyle, m_spacing.data(), m_advances.data());
        }
    }
}

float InlineLayout::baselineShift(const SVGElement* element) const
{
    auto shift = 0.f;
    for(; element && element != m_container && isHtmlElement(element->id()); element = element->parentElement()) {
        const auto& style = styleOf(element);
        if(!isInline(style.display))
            continue;
        const auto& align = style.verticalAlign;
        const auto parentSize = styleOf(element->parentElement()).font.size();
        Length length;
        if(align == "sub")
            shift += std::floor(parentSize / 5.f) + 1.f;
        else if(align == "super")
            shift -= std::floor(parentSize / 3.f) + 1.f;
        else if(length.parse(align, LengthNegativeMode::Allow)) {
            const auto size = style.font.size();
            const auto lineHeight = style.lineHeight < 0.f ? size * 1.2f : style.lineHeight;
            shift -= length.units() == LengthUnits::Percent ? length.value() * lineHeight / 100.f : length.units() == LengthUnits::Em ? length.value() * size : length.value();
        }
    }

    return shift;
}

Point InlineLayout::relativeShift(const SVGElement* element) const
{
    Point shift;
    for(; element && element != m_container && isHtmlElement(element->id()); element = element->parentElement()) {
        const auto& style = styleOf(element);
        if(style.display != HtmlDisplay::Inline || style.position != HtmlPosition::Relative)
            continue;
        auto offset = [&](HtmlSide side, HtmlSide opposite) {
            return style.offsets[side] ? resolveLength(*style.offsets[side], m_width) : style.offsets[opposite] ? -resolveLength(*style.offsets[opposite], m_width) : 0.f;
        };

        shift.x += offset(HtmlLeft, HtmlRight);
        shift.y += offset(HtmlTop, HtmlBottom);
    }

    return shift;
}

void InlineLayout::addLine(size_t start, size_t end, HtmlBox& box, float& usedWidth, bool isLast)
{
    const std::u32string_view text(m_text);
    // The spaces at the ends of a line take no place.
    auto isCollapsible = [&](size_t i) { return text[i] == ' ' && !m_characters[i].style->keepsSpaces; };
    while(end > start && isCollapsible(end - 1))
        --end;
    while(start < end && isCollapsible(start))
        ++start;

    if(auto width = std::accumulate(m_advances.begin() + start, m_advances.begin() + end, 0.f); m_style.hasEllipsis && width > m_width + 0.5f) {
        // Three dots take the place of the first letter that does not fit with them.
        const std::u32string dots(1, 0x2026);
        const auto spacing = 0.f;
        width += GlyphRun(dots, 0, 0, 1, m_style.font, TextStyle(), &spacing).width();
        while(end > start + 1 && (width > m_width || m_characters[end].box >= 0 || isClusterContinuation(text, end)))
            width -= m_advances[--end];
        m_text[end++] = dots.front();
    }

    if(m_style.textAlign == TextAlign::Justify && !isLast && m_width < kInfinite) {
        // What is left is shared among the spaces.
        const auto free = m_width - std::accumulate(m_advances.begin() + start, m_advances.begin() + end, 0.f);
        const auto count = std::count(text.begin() + start, text.begin() + end, U' ');
        for(auto i = start; count > 0 && free > 0.f && i < end; ++i) {
            if(text[i] == ' ') {
                m_spacing[i] += free / static_cast<float>(count);
            }
        }
    }

    struct Piece {
        const Run* run;
        size_t start;
        GlyphRun glyphs;
        float width;
        float x = 0.f;
    };

    std::vector<Piece> pieces;
    auto metrics = lineMetricsOf(m_style.font, m_style.lineHeight);
    auto lineWidth = 0.f;
    auto it = std::upper_bound(m_runs.begin(), m_runs.end(), start, [](size_t offset, const Run& run) { return offset < run.end; });
    for(; it != m_runs.end() && it->start < end; ++it) {
        Piece piece = {&*it, std::max(start, it->start), GlyphRun(), 0.f};
        const auto pieceEnd = std::min(end, it->end);
        const auto& character = m_characters[piece.start];
        const auto& style = *character.style;
        const auto shift = baselineShift(character.element);
        if(character.box >= 0) {
            const auto& inlineBox = m_boxes[character.box];
            piece.width = inlineBox.box.width + inlineBox.margins.horizontal();
            if(!inlineBox.isSpace) {
                const auto height = inlineBox.box.height + inlineBox.margins.vertical();
                const auto& align = styleOf(character.element).verticalAlign;
                auto above = inlineBox.box.baseline >= 0.f ? inlineBox.margins.top + inlineBox.box.baseline : height;
                if(align == "middle")
                    above = height / 2.f + m_style.font.xHeight() / 2.f;
                else if(align == "top" || align == "text-top")
                    above = roundedAscent(m_style.font);
                else if(align == "bottom" || align == "text-bottom")
                    above = height - roundedDescent(m_style.font);
                metrics.unite(above, height - above);
            }
        } else if(text[piece.start] != kNewLine) {
            piece.glyphs = GlyphRun(text, 0, piece.start, pieceEnd - piece.start, it->font, it->textStyle, m_spacing.data());
            piece.width = piece.glyphs.width() + piece.glyphs.trailingSpacing();
            const auto own = lineMetricsOf(style.font, style.lineHeight);
            metrics.unite(own.ascent - shift, own.descent + shift);
            if(style.lineHeight < 0.f && it->font.face().get() != style.font.face().get()) {
                const auto other = lineMetricsOf(it->font, -1.f);
                metrics.unite(other.ascent - shift, other.descent + shift);
            }
        }

        lineWidth += piece.width;
        pieces.push_back(std::move(piece));
    }

    // From left to right.
    std::vector<size_t> order(pieces.size());
    uint8_t highest = 0;
    for(size_t i = 0; i < pieces.size(); ++i) {
        order[i] = i;
        highest = std::max(highest, pieces[i].run->level);
    }

    for(auto level = highest; level > 0; --level) {
        for(size_t i = 0; i < order.size(); ++i) {
            const auto first = i;
            while(i < order.size() && pieces[order[i]].run->level >= level)
                ++i;
            std::reverse(order.begin() + first, order.begin() + i);
        }
    }

    auto x = 0.f;
    if(m_width < kInfinite) {
        const auto free = m_width - lineWidth;
        auto align = m_style.textAlign;
        if(align == TextAlign::Start)
            align = m_style.isRightToLeft ? TextAlign::Right : TextAlign::Left;
        else if(align == TextAlign::End)
            align = m_style.isRightToLeft ? TextAlign::Left : TextAlign::Right;
        // What does not fit goes out at the end.
        if(align == TextAlign::Center)
            x = std::max(0.f, free / 2.f);
        else if(align == TextAlign::Right)
            x = std::max(0.f, free);
        if(m_style.isRightToLeft && free < 0.f)
            x = free;
    }

    for(auto i : order) {
        pieces[i].x = x;
        x += pieces[i].width;
    }

    const auto baseline = box.height + metrics.ascent;
    // The backgrounds of the elements of the text, the outer ones first.
    struct Background {
        const SVGElement* element;
        float left;
        float right;
    };

    std::vector<Background> backgrounds;
    for(const auto& piece : pieces) {
        std::vector<const SVGElement*> parents;
        auto element = m_characters[piece.start].element;
        if(const auto index = m_characters[piece.start].box; index >= 0 && !m_boxes[index].isSpace)
            element = element->parentElement();
        for(; element && element != m_container && isHtmlElement(element->id()); element = element->parentElement()) {
            if(const auto& style = styleOf(element); isInline(style.display) && isDrawn(style)) {
                parents.push_back(element);
            }
        }

        for(auto parent = parents.rbegin(); parent != parents.rend(); ++parent) {
            auto background = std::find_if(backgrounds.begin(), backgrounds.end(), [&](const auto& other) { return other.element == *parent; });
            if(background == backgrounds.end()) {
                backgrounds.push_back({*parent, piece.x, piece.x + piece.width});
            } else {
                background->left = std::min(background->left, piece.x);
                background->right = std::max(background->right, piece.x + piece.width);
            }
        }
    }

    for(const auto& background : backgrounds) {
        const auto& style = styleOf(background.element);
        const auto insets = insetsOf(style, m_width);
        const auto top = baseline + baselineShift(background.element) - roundedAscent(style.font) - insets.top;
        const auto height = roundedAscent(style.font) + roundedDescent(style.font) + insets.vertical();
        HtmlItem item;
        item.type = HtmlItem::Type::Box;
        item.element = background.element;
        item.rect = Rect(background.left, top, background.right - background.left, height);
        item.rect.move(relativeShift(background.element));
        box.items.push_back(std::move(item));
    }

    for(auto& piece : pieces) {
        const auto& character = m_characters[piece.start];
        if(character.box >= 0) {
            auto& inlineBox = m_boxes[character.box];
            if(inlineBox.isSpace) {
                append(box.items, std::move(inlineBox.box), piece.x, box.height);
                continue;
            }

            const auto height = inlineBox.box.height + inlineBox.margins.vertical();
            const auto& align = styleOf(character.element).verticalAlign;
            auto top = baseline + baselineShift(character.element->parentElement()) - (inlineBox.box.baseline >= 0.f ? inlineBox.margins.top + inlineBox.box.baseline : height);
            if(align == "middle")
                top = baseline - m_style.font.xHeight() / 2.f - height / 2.f;
            else if(align == "top" || align == "text-top")
                top = box.height;
            else if(align == "bottom" || align == "text-bottom")
                top = box.height + metrics.ascent + metrics.descent - height;
            const auto moved = relativeShift(character.element->parentElement());
            append(box.items, std::move(inlineBox.box), piece.x + inlineBox.margins.left + moved.x, top + inlineBox.margins.top + moved.y);
        } else if(!piece.glyphs.isEmpty()) {
            HtmlItem item;
            item.type = HtmlItem::Type::Text;
            item.element = character.element;
            item.rect = Rect(piece.x, baseline + baselineShift(character.element), piece.width, 0.f);
            item.rect.move(relativeShift(character.element));
            item.glyphs = std::move(piece.glyphs);
            box.items.push_back(std::move(item));
        }
    }

    usedWidth = std::max(usedWidth, lineWidth);
    box.baseline = baseline;
    box.height += metrics.ascent + metrics.descent;
}

void InlineLayout::finish(HtmlBox& box, float& usedWidth)
{
    makeRuns();
    const std::u32string_view text(m_text);
    constexpr float kTolerance = 0.01f;
    size_t lineStart = 0;
    size_t lastBreak = 0;
    auto width = 0.f;
    auto spaces = 0.f; // at the end of the line, which can go out of the box
    for(size_t i = 0; i < text.length(); ++i) {
        const auto& style = *m_characters[i].style;
        if(text[i] == kNewLine) {
            addLine(lineStart, i, box, usedWidth, true);
            lineStart = lastBreak = i + 1;
            width = spaces = 0.f;
            continue;
        }

        if(i > lineStart && m_characters[i - 1].style->breaksLines && canBreakBetween(text[i - 1], text[i], i > 1 ? text[i - 2] : U' ') && !isClusterContinuation(text, i)
            && !(m_characters[i].box >= 0 && m_boxes[m_characters[i].box].isSpace) && !(m_characters[i - 1].box >= 0 && m_boxes[m_characters[i - 1].box].isSpace)) {
            lastBreak = i;
        }

        if(text[i] == ' ') {
            spaces += m_advances[i];
            continue;
        }

        width += (width > 0.f || style.keepsSpaces ? spaces : 0.f) + m_advances[i];
        spaces = 0.f;
        if(width <= m_width + kTolerance)
            continue;
        if(lastBreak > lineStart) {
            addLine(lineStart, lastBreak, box, usedWidth, false);
            lineStart = lastBreak;
        } else if(style.breaksWords && style.breaksLines && i > lineStart && !isClusterContinuation(text, i)) {
            addLine(lineStart, i, box, usedWidth, false);
            lineStart = lastBreak = i;
        } else {
            continue;
        }

        // What is left of the word goes to the next line, where it is looked at again because it can be too long for it.
        i = lineStart - 1;
        width = spaces = 0.f;
    }

    if(lineStart < text.length()) {
        addLine(lineStart, text.length(), box, usedWidth, true);
    }
}

HtmlBox Layout::layoutRoot(const HtmlStyle& style, const SVGElement* container, float width, float height)
{
    auto usedWidth = 0.f;
    auto box = layoutNodes(style, container, childrenOf(container), width, height, usedWidth);
    placePositioned(box, Rect(0.f, 0.f, width, height), true);
    std::stable_sort(box.items.begin(), box.items.end(), [](const auto& a, const auto& b) { return a.layer < b.layer; });
    return box;
}

HtmlBox Layout::layoutNodes(const HtmlStyle& style, const SVGElement* container, const NodeList& nodes, float width, float height, float& usedWidth, bool opensTop, bool opensBottom)
{
    HtmlBox box;
    usedWidth = 0.f;
    std::unique_ptr<InlineLayout> lines;
    auto margin = 0.f; // under the last block, which is shared with the one above the next
    auto isFirst = true;
    auto number = 0;
    // The space above what comes next.
    auto addMargin = [&]() {
        if(isFirst && opensTop)
            box.marginTop = margin;
        else
            box.height += margin;
        isFirst = false;
        margin = 0.f;
    };

    auto ensureLines = [&]() -> InlineLayout& {
        if(lines == nullptr)
            lines = std::make_unique<InlineLayout>(style, container, width);
        return *lines;
    };

    auto finishLines = [&]() {
        if(lines == nullptr)
            return;
        if(!lines->isBlank()) {
            addMargin();
            m_work += lines->length();
            if(m_work < kMaxWork)
                lines->finish(box, usedWidth);
        }

        lines.reset();
    };

    auto addBlock = [&](const HTMLElement* element) {
        finishLines();
        const auto& own = element->style();
        const auto margins = marginsOf(own, width);
        const auto isFitted = own.display == HtmlDisplay::Table || own.display == HtmlDisplay::TableCell || element->id() == ElementID::HtmlImg;
        const auto sharesMargins = (own.display == HtmlDisplay::Block || own.display == HtmlDisplay::ListItem) && !isFitted && !element->isOverflowHidden();
        auto child = layoutBox(element, width, height, isFitted, -1.f, -1.f, sharesMargins);
        margin = collapseMargins(margin, collapseMargins(margins.top, child.marginTop));
        const auto marginBelow = collapseMargins(margins.bottom, child.marginBottom);
        if(sharesMargins && child.height == 0.f && child.items.empty() && own.display != HtmlDisplay::ListItem) {
            // There is nothing between its margins.
            margin = collapseMargins(margin, marginBelow);
            return;
        }

        addMargin();
        auto x = margins.left;
        if(width < kInfinite) {
            const auto free = std::max(0.f, width - child.width - margins.horizontal());
            if(own.autoMargins[HtmlLeft])
                x += own.autoMargins[HtmlRight] ? free / 2.f : free;
            else if(style.isRightToLeft && !own.autoMargins[HtmlRight])
                x += free;
        }

        if(own.display == HtmlDisplay::ListItem && own.listStyle != "none") {
            ++number;
            const auto& font = own.font;
            // At the height of the first line.
            const auto line = lineMetricsOf(font, own.lineHeight);
            const auto baseline = box.height + insetsOf(own, width).top + line.ascent;
            const auto isOrdered = own.listStyle.empty() ? container->id() == ElementID::HtmlOl : own.listStyle.find("decimal") != std::string::npos;
            HtmlItem item;
            item.element = element;
            if(isOrdered) {
                std::u32string label;
                for(auto digit : std::to_string(number))
                    label.push_back(static_cast<char32_t>(digit));
                label += U". ";
                std::vector<float> spacing(label.length(), 0.f);
                TextStyle textStyle;
                textStyle.weight = own.weight;
                textStyle.isItalic = own.isItalic;
                item.type = HtmlItem::Type::Text;
                item.glyphs = GlyphRun(label, 0, 0, label.length(), font, textStyle, spacing.data());
                item.rect = Rect(x - item.glyphs.width(), baseline, item.glyphs.width(), 0.f);
            } else {
                const auto ascent = roundedAscent(font);
                const auto size = std::floor((ascent * 2.f / 3.f + 1.f) / 2.f);
                item.type = HtmlItem::Type::Bullet;
                item.rect = Rect(x - size - 8.f, baseline - ascent + std::floor(3.f * (ascent - std::floor(ascent * 2.f / 3.f)) / 2.f), size, size);
            }

            if(own.isVisible)
                box.items.push_back(std::move(item));
        }

        usedWidth = std::max(usedWidth, child.width + margins.horizontal());
        if(child.baseline >= 0.f)
            box.baseline = box.height + child.baseline;
        const auto childHeight = child.height;
        append(box.items, std::move(child), x, box.height);
        box.height += childHeight;
        margin = marginBelow;
    };

    // The elements in the middle of the text can have blocks inside, which break the lines.
    std::function<void(const SVGNode*, const HtmlStyle&, const SVGElement*, int)> addNode = [&](const SVGNode* node, const HtmlStyle& parentStyle, const SVGElement* parent, int depth) {
        if(depth > kMaxDepth)
            return;
        if(node->isTextNode()) {
            ensureLines().addText(static_cast<const SVGTextNode*>(node), parentStyle, parent);
            return;
        }

        const auto element = toHtmlElement(node);
        if(element == nullptr)
            return;
        const auto& own = element->style();
        if(own.display == HtmlDisplay::None)
            return;
        if(element->id() == ElementID::HtmlBr) {
            ensureLines().addNewLine(parentStyle, parent);
            return;
        }

        const auto hasText = lines && !lines->isBlank();
        if(isOutOfFlow(own)) {
            if(hasText)
                lines->addPositioned(element, parentStyle, parent);
            else
                box.items.push_back(positionedItem(element, 0.f, box.height + (isFirst && opensTop ? 0.f : margin)));
            return;
        }

        if(!isInline(own.display)) {
            addBlock(element);
            return;
        }

        if(own.display != HtmlDisplay::Inline || element->id() == ElementID::HtmlImg) {
            ensureLines().addBox(layoutBox(element, width, height, true), marginsOf(own, width), own, element);
            return;
        }

        const auto margins = marginsOf(own, width);
        const auto insets = insetsOf(own, width);
        if(margins.left + insets.left != 0.f)
            ensureLines().addSpace(margins.left + insets.left, own, element);
        for(const auto& child : element->children())
            addNode(child.get(), own, element, depth + 1);
        if(margins.right + insets.right != 0.f) {
            ensureLines().addSpace(margins.right + insets.right, own, element);
        }
    };

    for(auto node : nodes)
        addNode(node, style, container, 0);
    finishLines();
    if(opensBottom)
        box.marginBottom = margin;
    else
        addMargin();
    box.width = usedWidth;
    return box;
}

HtmlBox Layout::layoutDisplay(const HTMLElement* element, float width, float height, float& usedWidth, bool opensTop, bool opensBottom)
{
    const auto& style = element->style();
    if(style.display == HtmlDisplay::Flex || style.display == HtmlDisplay::InlineFlex)
        return layoutFlex(element, width, height, usedWidth);
    if(style.display == HtmlDisplay::Table || style.display == HtmlDisplay::InlineTable) {
        for(const auto& child : element->children()) {
            const auto row = toHtmlElement(child.get());
            if(row && (row->style().display == HtmlDisplay::TableRow || row->style().display == HtmlDisplay::TableRowGroup)) {
                return layoutTable(element, width, usedWidth);
            }
        }
    }

    return layoutNodes(style, element, childrenOf(element), width, height, usedWidth, opensTop, opensBottom);
}

HtmlBox Layout::layoutContents(const HTMLElement* element, float width, float height, float& usedWidth, bool opensTop, bool opensBottom)
{
    usedWidth = 0.f;
    if(m_depth >= kMaxDepth)
        return HtmlBox();
    ++m_depth;
    auto box = layoutDisplay(element, width, height, usedWidth, opensTop, opensBottom);
    --m_depth;
    return box;
}

float Layout::measureContent(const HTMLElement* element, float width)
{
    auto usedWidth = 0.f;
    layoutContents(element, width, kNoHeight, usedWidth);
    return usedWidth;
}

float Layout::maxContentWidth(const HTMLElement* element)
{
    if(auto it = m_maxWidths.find(element); it != m_maxWidths.end())
        return it->second;
    return m_maxWidths[element] = measureContent(element, kInfinite);
}

float Layout::minContentWidth(const HTMLElement* element)
{
    if(auto it = m_minWidths.find(element); it != m_minWidths.end())
        return it->second;
    return m_minWidths[element] = measureContent(element, 0.f);
}

HtmlBox Layout::layoutReplaced(const HTMLElement* element, float width, float height)
{
    const auto& style = element->style();
    const auto size = element->imageSize();
    const auto ratio = size.isEmpty() ? 0.f : size.h / size.w;
    HtmlBox box;
    if(style.width)
        box.width = resolveLength(*style.width, width);
    if(style.height && (style.height->units() < LengthUnits::Math && style.height->units() != LengthUnits::Percent || height >= 0.f))
        box.height = resolveLength(*style.height, height);
    // A drawing without a size takes all the width there is.
    if(!style.width && !style.height && width < kInfinite && element->drawing() && element->drawing()->viewBox().value().isValid())
        box.width = width;
    else if(!style.width)
        box.width = style.height && ratio > 0.f ? box.height / ratio : size.w;
    if(style.maxWidth)
        box.width = std::min(box.width, resolveLength(*style.maxWidth, width));
    if(!style.height)
        box.height = box.width * ratio;
    if(style.maxHeight && style.maxHeight->units() != LengthUnits::Percent)
        box.height = std::min(box.height, resolveLength(*style.maxHeight, height));
    HtmlItem item;
    item.type = HtmlItem::Type::Image;
    item.element = element;
    item.rect = Rect(0.f, 0.f, box.width, box.height);
    box.items.push_back(std::move(item));
    return box;
}

bool isKnown(const std::optional<Length>& length, float extent)
{
    return length && (length->units() < LengthUnits::Math && length->units() != LengthUnits::Percent || (extent >= 0.f && extent < kInfinite));
}

float Layout::contentWidth(const HTMLElement* element, float available, bool isFitted, float forcedWidth)
{
    const auto& style = element->style();
    const auto margins = marginsOf(style, available);
    const auto insets = insetsOf(style, available);
    // The widths of the style can be those of the content or those of the whole box.
    auto contentWidthOf = [&](const Length& length) { return std::max(0.f, resolveLength(length, available) - (style.isBorderBox ? insets.horizontal() : 0.f)); };
    const auto free = available - margins.horizontal() - insets.horizontal();
    auto width = std::max(0.f, free);
    if(forcedWidth >= 0.f)
        width = std::max(0.f, forcedWidth - insets.horizontal());
    else if(isKnown(style.width, available))
        width = contentWidthOf(*style.width);
    else if(isFitted || available >= kInfinite) {
        width = maxContentWidth(element);
        if(width > free) {
            width = std::max(free, minContentWidth(element));
        }
    }

    if(forcedWidth < 0.f) {
        if(isKnown(style.maxWidth, available))
            width = std::min(width, contentWidthOf(*style.maxWidth));
        if(isKnown(style.minWidth, available)) {
            width = std::max(width, contentWidthOf(*style.minWidth));
        }
    }

    return width;
}

HtmlBox Layout::layoutBox(const HTMLElement* element, float available, float availableHeight, bool isFitted, float forcedWidth, float forcedHeight, bool sharesMargins)
{
    const auto& style = element->style();
    const auto insets = insetsOf(style, available);
    auto contentHeightOf = [&](const Length& length) { return std::max(0.f, resolveLength(length, availableHeight) - (style.isBorderBox ? insets.vertical() : 0.f)); };

    HtmlBox content;
    m_work += kBoxWork;
    if(m_work > kMaxWork)
        return content;
    const auto isImage = element->id() == ElementID::HtmlImg;
    if(isImage) {
        content = layoutReplaced(element, available, availableHeight);
    } else {
        const auto width = contentWidth(element, available, isFitted, forcedWidth);
        auto height = kNoHeight;
        if(forcedHeight >= 0.f)
            height = std::max(0.f, forcedHeight - insets.vertical());
        else if(isKnown(style.height, availableHeight))
            height = contentHeightOf(*style.height);
        auto usedWidth = 0.f;
        const auto opensTop = sharesMargins && insets.top == 0.f;
        const auto opensBottom = sharesMargins && insets.bottom == 0.f && height < 0.f && !style.minHeight;
        content = layoutContents(element, width, height, usedWidth, opensTop, opensBottom);
        // The cells of a table can not be narrower than what they have.
        content.width = style.display == HtmlDisplay::Table || style.display == HtmlDisplay::TableCell ? std::max(width, usedWidth) : width;
        if(height >= 0.f)
            content.height = height;
        if(isKnown(style.maxHeight, availableHeight) && forcedHeight < 0.f)
            content.height = std::min(content.height, contentHeightOf(*style.maxHeight));
        if(isKnown(style.minHeight, availableHeight)) {
            const auto least = contentHeightOf(*style.minHeight);
            if(least > content.height && (style.display == HtmlDisplay::Flex || style.display == HtmlDisplay::InlineFlex)) {
                // What is left is shared among what is inside.
                const auto contentWidth = content.width;
                content = layoutContents(element, width, least, usedWidth, opensTop, opensBottom);
                content.width = contentWidth;
            }

            content.height = std::max(content.height, least);
        }
    }

    HtmlBox box;
    box.width = content.width + insets.horizontal();
    box.height = content.height + insets.vertical();
    box.marginTop = content.marginTop;
    box.marginBottom = content.marginBottom;
    if(content.baseline >= 0.f)
        box.baseline = insets.top + content.baseline;
    const auto hasBox = isDrawn(style) && style.isVisible;
    if(hasBox) {
        HtmlItem item;
        item.type = HtmlItem::Type::Box;
        item.element = element;
        item.rect = Rect(0.f, content.captionHeight, box.width, box.height - content.captionHeight);
        box.items.push_back(std::move(item));
    }

    append(box.items, std::move(content), insets.left, insets.top);
    const Rect inside(style.borders[HtmlLeft].width, style.borders[HtmlTop].width, std::max(0.f, box.width - style.borders[HtmlLeft].width - style.borders[HtmlRight].width),
        std::max(0.f, box.height - style.borders[HtmlTop].width - style.borders[HtmlBottom].width));
    if(style.position != HtmlPosition::Static && available < kInfinite)
        placePositioned(box, inside, false);
    if(element->isOverflowHidden() && !isImage) {
        for(size_t i = hasBox ? 1 : 0; i < box.items.size(); ++i) {
            auto& item = box.items[i];
            if(item.type == HtmlItem::Type::Positioned)
                continue;
            if(item.isClipped)
                item.clip.intersect(inside);
            else
                item.clip = inside;
            item.isClipped = true;
        }
    }

    const auto isPositioned = style.position != HtmlPosition::Static;
    if(isPositioned)
        std::stable_sort(box.items.begin() + (hasBox ? 1 : 0), box.items.end(), [](const auto& a, const auto& b) { return a.layer < b.layer; });
    if(isPositioned && (style.layer || style.position == HtmlPosition::Fixed)) {
        // What it has inside is not mixed with what is outside.
        const auto layer = style.layer.value_or(0);
        for(auto& item : box.items) {
            item.layer = layer < 0 ? layer : layer + 1;
        }
    } else if(isPositioned) {
        for(auto& item : box.items) {
            if(item.layer == 0) {
                item.layer = 1;
            }
        }
    }

    if(style.position == HtmlPosition::Relative) {
        auto offset = [&](HtmlSide side, HtmlSide opposite, float extent) {
            if(isKnown(style.offsets[side], extent))
                return resolveLength(*style.offsets[side], extent);
            return isKnown(style.offsets[opposite], extent) ? -resolveLength(*style.offsets[opposite], extent) : 0.f;
        };

        const auto x = offset(HtmlLeft, HtmlRight, available);
        const auto y = offset(HtmlTop, HtmlBottom, availableHeight);
        if(x != 0.f || y != 0.f) {
            for(auto& item : box.items) {
                item.rect.move(x, y);
                item.clip.move(x, y);
            }
        }
    }

    return box;
}

void Layout::placePositioned(HtmlBox& box, const Rect& block, bool isRoot)
{
    auto isPlaced = [&](const HtmlItem& item) {
        return item.type == HtmlItem::Type::Positioned && (isRoot || static_cast<const HTMLElement*>(item.element)->style().position == HtmlPosition::Absolute);
    };

    if(std::none_of(box.items.begin(), box.items.end(), isPlaced))
        return;
    auto items = std::move(box.items);
    box.items.clear();
    for(auto& item : items) {
        if(!isPlaced(item)) {
            box.items.push_back(std::move(item));
            continue;
        }

        const auto element = static_cast<const HTMLElement*>(item.element);
        const auto& style = element->style();
        const auto margins = marginsOf(style, block.w);
        std::optional<float> offsets[4];
        for(int side = 0; side < 4; ++side) {
            if(style.offsets[side]) {
                offsets[side] = resolveLength(*style.offsets[side], side == HtmlTop || side == HtmlBottom ? block.h : block.w);
            }
        }

        const auto isImage = element->id() == ElementID::HtmlImg;
        auto forcedWidth = -1.f, forcedHeight = -1.f;
        if(!style.width && !isImage) {
            const auto start = offsets[HtmlLeft].value_or(offsets[HtmlRight] ? 0.f : item.rect.x - block.x);
            const auto space = std::max(0.f, block.w - start - offsets[HtmlRight].value_or(0.f));
            if(offsets[HtmlLeft] && offsets[HtmlRight])
                forcedWidth = std::max(0.f, space - margins.horizontal());
            else {
                forcedWidth = contentWidth(element, space, true, -1.f) + insetsOf(style, block.w).horizontal();
            }
        }

        if(!style.height && !isImage && offsets[HtmlTop] && offsets[HtmlBottom])
            forcedHeight = std::max(0.f, block.h - *offsets[HtmlTop] - *offsets[HtmlBottom] - margins.vertical());
        auto child = layoutBox(element, block.w, block.h, true, forcedWidth, forcedHeight);
        // Between the two sides, the margins that are automatic take what is left.
        auto position = [&](HtmlSide first, HtmlSide last, float start, float extent, float size, float before, float after, float natural) {
            if(offsets[first] && offsets[last]) {
                const auto free = std::max(0.f, extent - *offsets[first] - *offsets[last] - size - before - after);
                if(style.autoMargins[first])
                    return start + *offsets[first] + (style.autoMargins[last] ? free / 2.f : free);
            }

            if(offsets[first])
                return start + *offsets[first] + before;
            return offsets[last] ? start + extent - *offsets[last] - size - after : natural + before;
        };

        HtmlBox placed;
        const auto x = position(HtmlLeft, HtmlRight, block.x, block.w, child.width, margins.left, margins.right, item.rect.x);
        const auto y = position(HtmlTop, HtmlBottom, block.y, block.h, child.height, margins.top, margins.bottom, item.rect.y);
        append(placed.items, std::move(child), x, y);
        if(isRoot)
            placePositioned(placed, block, true);
        std::move(placed.items.begin(), placed.items.end(), std::back_inserter(box.items));
    }
}

std::vector<Layout::Item> Layout::itemsOf(const HTMLElement* element, float width, HtmlBox& box) const
{
    std::vector<Item> items;
    for(const auto& child : element->children()) {
        const auto node = child.get();
        if(const auto own = toHtmlElement(node)) {
            if(isOutOfFlow(own->style()))
                box.items.push_back(positionedItem(own, 0.f, 0.f));
            if(own->style().display == HtmlDisplay::None || isOutOfFlow(own->style()))
                continue;
            Item item;
            item.element = own;
            item.margins = marginsOf(own->style(), width);
            items.push_back(std::move(item));
            continue;
        }

        if(node->isTextNode()) {
            const auto& data = static_cast<const SVGTextNode*>(node)->data();
            const auto isBlank = data.find_first_not_of(" \t\r\n") == std::string::npos;
            if(isBlank && (items.empty() || items.back().element)) {
                continue;
            }
        }

        if(items.empty() || items.back().element)
            items.emplace_back();
        items.back().nodes.push_back(node);
    }

    return items;
}

void Layout::layoutItem(Item& item, const HTMLElement* container, float width, float height, float itemWidth, float itemHeight)
{
    if(item.element) {
        item.box = layoutBox(item.element, width, height, true, itemWidth, itemHeight);
        return;
    }

    auto used = 0.f;
    const auto isFitted = itemWidth < 0.f;
    item.box = layoutNodes(container->style(), container, item.nodes, isFitted ? width : itemWidth, kNoHeight, used);
    item.box.width = isFitted ? used : itemWidth;
}

// Only the content of the ones that depend on their height has to be laid out again.
void Layout::stretchItem(Item& item, const HTMLElement* container, float width, float height, float itemHeight)
{
    if(item.element == nullptr)
        return;
    const auto& style = item.element->style();
    if(style.display == HtmlDisplay::Flex || style.display == HtmlDisplay::InlineFlex
        || style.position != HtmlPosition::Static || item.element->id() == ElementID::HtmlImg) {
        const auto outer = m_stretched;
        m_stretched = container->style().isWrapped ? item.element : nullptr;
        layoutItem(item, container, width, height, item.box.width, itemHeight);
        m_stretched = outer;
        return;
    }

    item.box.height = itemHeight;
    if(!item.box.items.empty() && item.box.items.front().type == HtmlItem::Type::Box && item.box.items.front().element == item.element)
        item.box.items.front().rect.h = itemHeight;
}

bool isStretch(const std::string& align) { return align.empty() || align == "normal" || align == "stretch"; }

float alignmentOf(const std::string& align, float free)
{
    if(align == "center")
        return free / 2.f;
    return align == "end" || align == "flex-end" || align == "right" || align == "self-end" ? free : 0.f;
}

// Where the first one starts, and what there is between each one and the next.
float distribute(const std::string& justify, size_t size, float free, float& gap)
{
    const auto count = static_cast<float>(size);
    if(justify == "space-between" && size > 1 && free > 0.f) {
        gap += free / (count - 1.f);
        return 0.f;
    }

    if(justify == "space-around" && free > 0.f) {
        gap += free / count;
        return free / count / 2.f;
    }

    if(justify == "space-evenly" && free > 0.f) {
        gap += free / (count + 1.f);
        return free / (count + 1.f);
    }

    if(justify == "space-between" || justify == "space-around" || justify == "space-evenly")
        return 0.f;
    return alignmentOf(justify, free);
}

HtmlBox Layout::layoutFlex(const HTMLElement* element, float width, float height, float& usedWidth)
{
    const auto& style = element->style();
    // The height of the ones that are stretched in several rows is not one that the percentages can use.
    const auto available = m_stretched == element ? kNoHeight : height;
    HtmlBox box;
    auto items = itemsOf(element, width, box);
    usedWidth = 0.f;
    if(items.empty())
        return box;
    // How wide it would be if it had all the space it wants. The height is not needed for it, and laying out everything only to know
    // the width would do so again for each box inside another.
    auto measureItem = [&](Item& item) {
        if(item.element && item.element->id() != ElementID::HtmlImg) {
            item.box.width = contentWidth(item.element, width, true, -1.f) + insetsOf(item.element->style(), width).horizontal();
        } else {
            layoutItem(item, element, width, available, -1.f, -1.f);
        }
    };

    auto alignOf = [&](const Item& item) -> const std::string& { return item.element && !item.element->style().alignSelf.empty() && item.element->style().alignSelf != "auto" ? item.element->style().alignSelf : style.alignItems; };
    if(style.isColumn) {
        const auto gaps = style.rowGap * static_cast<float>(items.size() - 1);
        auto total = gaps;
        auto grow = 0.f;
        for(auto& item : items) {
            const auto isFull = isStretch(alignOf(item)) && width < kInfinite && !(item.element && item.element->style().width);
            layoutItem(item, element, width, available, isFull ? std::max(0.f, width - item.margins.horizontal()) : -1.f, -1.f);
            grow += item.element ? item.element->style().flexGrow : 0.f;
            total += item.box.height + item.margins.vertical();
            usedWidth = std::max(usedWidth, item.box.width + item.margins.horizontal());
        }

        if(height > total && grow > 0.f) {
            const auto share = (height - total) / std::max(1.f, grow);
            for(auto& item : items) {
                if(item.element && item.element->style().flexGrow > 0.f) {
                    const auto added = share * item.element->style().flexGrow;
                    stretchItem(item, element, width, available, item.box.height + added);
                    total += added;
                }
            }
        }

        auto gap = style.rowGap;
        auto y = distribute(style.justifyContent, items.size(), height >= 0.f ? height - total : 0.f, gap);
        for(auto& item : items) {
            const auto free = (width < kInfinite ? width : usedWidth) - item.box.width - item.margins.horizontal();
            const auto x = item.margins.left + alignmentOf(alignOf(item), free);
            const auto itemHeight = item.box.height;
            if(item.box.baseline >= 0.f && box.baseline < 0.f)
                box.baseline = y + item.margins.top + item.box.baseline;
            append(box.items, std::move(item.box), x, y + item.margins.top);
            y += itemHeight + item.margins.vertical() + gap;
        }

        box.height = height >= 0.f ? height : total;
        return box;
    }

    // From the size it asks for, without being narrower than its words.
    auto measureBase = [&](Item& item) {
        measureItem(item);
        item.size = item.box.width;
        if(!item.element || !item.element->style().flexBasis || width >= kInfinite)
            return false;
        const auto insets = insetsOf(item.element->style(), width).horizontal();
        item.minSize = item.element->isOverflowHidden() ? insets : minContentWidth(item.element) + insets;
        item.size = std::max(insets, resolveLength(*item.element->style().flexBasis, width));
        return true;
    };

    auto layoutRow = [&](std::vector<Item>& items, float height) {
        HtmlBox box;
        const auto gaps = style.columnGap * static_cast<float>(items.size() - 1);
        auto total = gaps;
        auto grow = 0.f;
        auto hasBasis = false;
        for(auto& item : items) {
            hasBasis |= measureBase(item);

            total += item.size + item.margins.horizontal();
            grow += item.element ? item.element->style().flexGrow : 0.f;
        }

        if(width < kInfinite && grow > 0.f && total < width) {
            // The ones that would be too narrow keep their least size, and the rest share what is left.
            std::vector<bool> isFixed(items.size(), false);
            auto free = width - total;
            for(size_t pass = 0, changed = 1; pass <= items.size() && changed && grow > 0.f; ++pass) {
                changed = 0;
                const auto share = std::max(0.f, free) / std::max(1.f, grow);
                for(size_t i = 0; i < items.size(); ++i) {
                    auto& item = items[i];
                    const auto own = item.element ? item.element->style().flexGrow : 0.f;
                    if(!isFixed[i] && item.size + share * own < item.minSize) {
                        free -= item.minSize - item.size;
                        grow -= own;
                        item.size = item.minSize;
                        isFixed[i] = true;
                        changed = 1;
                    }
                }
            }

            const auto share = std::max(0.f, free) / std::max(1.f, grow);
            for(size_t i = 0; i < items.size(); ++i) {
                if(!isFixed[i] && items[i].element) {
                    items[i].size += share * items[i].element->style().flexGrow;
                }
            }
        } else if(width < kInfinite && (total > width || hasBasis)) {
            // They are narrowed down in proportion to their width, but not more than their words.
            for(auto& item : items) {
                if(item.element)
                    item.minSize = item.element->style().width || item.element->isOverflowHidden() ? 0.f : minContentWidth(item.element) + insetsOf(item.element->style(), width).horizontal();
                if(hasBasis && item.size < item.minSize) {
                    total += item.minSize - item.size;
                    item.size = item.minSize;
                }

                item.minSize = std::min(item.minSize, item.size);
            }

            for(int pass = 0; pass < 4 && total > width + 0.01f; ++pass) {
                auto shrinkOf = [](const Item& item) { return item.element ? item.element->style().flexShrink : 1.f; };
                auto shrinkable = 0.f;
                for(const auto& item : items)
                    shrinkable += item.size > item.minSize ? item.size * shrinkOf(item) : 0.f;
                if(shrinkable <= 0.f)
                    break;
                const auto excess = total - width;
                for(auto& item : items) {
                    if(item.size > item.minSize) {
                        const auto size = std::max(item.minSize, item.size - excess * item.size * shrinkOf(item) / shrinkable);
                        total -= item.size - size;
                        item.size = size;
                    }
                }
            }
        }

        total = gaps;
        auto tallest = 0.f;
        for(auto& item : items) {
            layoutItem(item, element, width, height, item.size, -1.f);
            total += item.size + item.margins.horizontal();
            tallest = std::max(tallest, item.box.height + item.margins.vertical());
        }

        box.height = height >= 0.f ? height : tallest;
        usedWidth = std::max(usedWidth, total);
        auto gap = style.columnGap;
        auto x = distribute(style.justifyContent, items.size(), width < kInfinite ? width - total : 0.f, gap);
        if(style.isRightToLeft)
            std::reverse(items.begin(), items.end());
        for(auto& item : items) {
            if(isStretch(alignOf(item)) && item.element && !item.element->style().height && item.box.height + item.margins.vertical() < box.height)
                stretchItem(item, element, width, height, box.height - item.margins.vertical());
            const auto free = box.height - item.box.height - item.margins.vertical();
            const auto y = item.margins.top + alignmentOf(alignOf(item), free);
            if(item.box.baseline >= 0.f && box.baseline < 0.f)
                box.baseline = y + item.box.baseline;
            append(box.items, std::move(item.box), x + item.margins.left, y);
            x += item.size + item.margins.horizontal() + gap;
        }

        return box;
    };

    auto addRow = [&](std::vector<Item>& row, float rowHeight) {
        auto content = layoutRow(row, rowHeight);
        const auto contentHeight = content.height;
        if(content.baseline >= 0.f && box.baseline < 0.f)
            box.baseline = box.height + content.baseline;
        append(box.items, std::move(content), 0.f, box.height);
        box.height += contentHeight;
    };

    if(!style.isWrapped || width >= kInfinite) {
        addRow(items, height);
        return box;
    }

    std::vector<std::vector<Item>> rows;
    auto rowWidth = 0.f;
    for(auto& item : items) {
        const auto itemWidth = (measureBase(item) ? std::max(item.size, item.minSize) : item.size) + item.margins.horizontal();
        if(rows.empty() || rowWidth + style.columnGap + itemWidth > width + 0.01f) {
            rows.emplace_back();
            rowWidth = itemWidth;
        } else {
            rowWidth += style.columnGap + itemWidth;
        }

        rows.back().push_back(std::move(item));
    }

    for(auto& row : rows) {
        if(&row != &rows.front())
            box.height += style.rowGap;
        addRow(row, rows.size() == 1 ? height : kNoHeight);
    }

    if(height >= 0.f)
        box.height = height;
    return box;
}

HtmlBox Layout::layoutTable(const HTMLElement* element, float width, float& usedWidth)
{
    // Without a space of their own, the borders of two cells are the same one.
    const auto& tableStyle = element->style();
    std::vector<const HTMLElement*> rows, captions;
    auto addRows = [&](const HTMLElement* parent, auto&& self) -> void {
        for(const auto& child : parent->children()) {
            const auto row = toHtmlElement(child.get());
            if(row == nullptr)
                continue;
            if(row->style().display == HtmlDisplay::TableRow)
                rows.push_back(row);
            else if(row->style().display == HtmlDisplay::TableCaption)
                captions.push_back(row);
            else if(row->style().display == HtmlDisplay::TableRowGroup && parent == element) {
                self(row, self);
            }
        }
    };

    addRows(element, addRows);

    struct Cell {
        const HTMLElement* element;
        size_t row;
        size_t column;
        size_t rowSpan;
        size_t columnSpan;
        HtmlBox box;
    };

    auto spanOf = [](const HTMLElement* cell, PropertyID id) {
        std::string_view value(cell->getAttribute(id)); // "span 2", from the attributes of the cell
        auto span = 1;
        if(value.substr(0, 5) == "span ") {
            value.remove_prefix(5);
            if(!parseInteger(value, span)) {
                span = 1;
            }
        }

        return static_cast<size_t>(std::clamp(span, 1, 1000));
    };

    auto border = kInfinite;
    std::vector<Cell> cells;
    std::vector<size_t> taken; // the rows that each column still has to wait for a cell that comes from above
    for(size_t row = 0; row < rows.size() && m_work < kMaxWork; ++row) {
        size_t column = 0;
        for(const auto& child : rows[row]->children()) {
            const auto cell = toHtmlElement(child.get());
            if(cell == nullptr || cell->style().display != HtmlDisplay::TableCell)
                continue;
            while(column < taken.size() && taken[column] > row)
                ++column;
            const auto columnSpan = spanOf(cell, PropertyID::Grid_Column_Start);
            const auto rowSpan = std::min(spanOf(cell, PropertyID::Grid_Row_Start), rows.size() - row);
            taken.resize(std::max(taken.size(), column + columnSpan), 0);
            std::fill_n(taken.begin() + column, columnSpan, row + rowSpan);
            cells.push_back({cell, row, column, rowSpan, columnSpan, HtmlBox()});
            column += columnSpan;
            m_work += columnSpan;
            for(const auto& side : cell->style().borders) {
                border = std::min(border, side.width);
            }
        }

        m_work += taken.size();
    }

    const auto cellSpacing = !tableStyle.collapsesBorders ? tableStyle.cellSpacing : border < kInfinite ? -border : 0.f;
    // The borders of the table are under those of its cells.
    const auto edge = tableStyle.collapsesBorders ? -std::min(border, tableStyle.borders[HtmlLeft].width) : cellSpacing;
    // Makes some columns or rows larger, in proportion to what they have, until a cell fits in them.
    auto enlarge = [&](std::vector<float>& sizes, size_t start, size_t count, float size) {
        const auto first = sizes.begin() + start;
        const auto total = std::accumulate(first, first + count, 0.f);
        const auto missing = size - cellSpacing * static_cast<float>(count - 1) - total;
        for(size_t i = 0; missing > 0.f && i < count; ++i) {
            first[i] += total > 0.f ? missing * first[i] / total : missing / static_cast<float>(count);
        }
    };

    std::vector<float> widest(taken.size(), 0.f), narrowest(taken.size(), 0.f);
    std::vector<const Cell*> wide;
    auto measure = [&](const Cell& cell) {
        const auto& style = cell.element->style();
        const auto insets = insetsOf(style, width).horizontal();
        const auto least = minContentWidth(cell.element) + insets;
        auto most = std::max(least, maxContentWidth(cell.element) + insets);
        if(style.width && style.width->units() < LengthUnits::Math && style.width->units() != LengthUnits::Percent)
            most = std::max(least, style.width->value() + (style.isBorderBox ? 0.f : insets));
        return std::pair(least, most);
    };

    for(const auto& cell : cells) {
        if(cell.columnSpan > 1) {
            wide.push_back(&cell);
            continue;
        }

        const auto [least, most] = measure(cell);
        widest[cell.column] = std::max(widest[cell.column], most);
        narrowest[cell.column] = std::max(narrowest[cell.column], least);
    }

    std::stable_sort(wide.begin(), wide.end(), [](const auto& a, const auto& b) { return a->columnSpan < b->columnSpan; });
    for(auto cell : wide) {
        const auto [least, most] = measure(*cell);
        enlarge(widest, cell->column, cell->columnSpan, most);
        enlarge(narrowest, cell->column, cell->columnSpan, least);
        m_work += cell->columnSpan;
    }

    HtmlBox box;
    usedWidth = 0.f;
    if(widest.empty())
        return box;
    const auto spacing = cellSpacing * static_cast<float>(widest.size() - 1) + edge * 2.f;
    auto total = spacing, least = spacing;
    for(size_t i = 0; i < widest.size(); ++i) {
        widest[i] = std::max(widest[i], narrowest[i]);
        total += widest[i];
        least += narrowest[i];
    }

    if(width < kInfinite && total > width) {
        // Between the two widths, all of them in the same proportion.
        const auto t = total > least ? std::clamp((width - least) / (total - least), 0.f, 1.f) : 0.f;
        for(size_t i = 0; i < widest.size(); ++i)
            widest[i] = narrowest[i] + (widest[i] - narrowest[i]) * t;
    } else if(width < kInfinite && element->style().width && total > spacing) {
        for(auto& column : widest) {
            column *= (width - spacing) / (total - spacing);
        }
    }

    std::vector<float> columns(1, edge); // where each one starts
    for(auto column : widest)
        columns.push_back(columns.back() + column + cellSpacing);
    usedWidth = columns.back() - cellSpacing + edge;
    std::vector<float> heights;
    for(auto row : rows)
        heights.push_back(row->style().height && row->style().height->units() < LengthUnits::Math && row->style().height->units() != LengthUnits::Percent ? row->style().height->value() : 0.f);
    for(auto& cell : cells) {
        const auto cellWidth = columns[cell.column + cell.columnSpan] - columns[cell.column] - cellSpacing;
        cell.box = layoutBox(cell.element, cellWidth, kNoHeight, false, cellWidth);
        if(cell.rowSpan == 1) {
            heights[cell.row] = std::max(heights[cell.row], cell.box.height);
        }
    }

    for(const auto& cell : cells) {
        if(cell.rowSpan > 1) {
            enlarge(heights, cell.row, cell.rowSpan, cell.box.height);
        }
    }

    const auto insets = insetsOf(tableStyle, width);
    for(auto caption : captions) {
        auto title = layoutBox(caption, usedWidth + insets.horizontal(), kNoHeight, false, usedWidth + insets.horizontal());
        const auto titleHeight = title.height;
        append(box.items, std::move(title), -insets.left, box.height - insets.top);
        box.height += titleHeight;
    }

    box.captionHeight = box.height;

    std::vector<float> tops(1, box.height + edge);
    for(auto height : heights)
        tops.push_back(tops.back() + height + cellSpacing);
    size_t row = 0;
    auto addRowsUntil = [&](size_t end) {
        for(; row < end; ++row) {
            if(isDrawn(rows[row]->style())) {
                HtmlItem item;
                item.element = rows[row];
                item.rect = Rect(edge, tops[row], usedWidth - edge * 2.f, heights[row]);
                box.items.push_back(std::move(item));
            }
        }
    };

    for(auto& cell : cells) {
        addRowsUntil(cell.row + 1);
        // The background fills the cell, and what it has inside is moved.
        const auto cellHeight = tops[cell.row + cell.rowSpan] - tops[cell.row] - cellSpacing;
        const auto free = cellHeight - cell.box.height;
        const auto& align = cell.element->style().verticalAlign;
        const auto shift = align == "middle" ? free / 2.f : align == "bottom" ? free : 0.f;
        for(auto& item : cell.box.items) {
            if(item.type == HtmlItem::Type::Box && item.element == cell.element)
                item.rect.h = cellHeight;
            else {
                item.rect.y += shift;
                item.clip.y += shift;
            }
        }

        append(box.items, std::move(cell.box), columns[cell.column], tops[cell.row]);
    }

    addRowsUntil(rows.size());
    box.height = tops.back() - cellSpacing + edge;
    return box;
}

} // namespace

HtmlBox layoutHtml(const SVGForeignObjectElement* element, float width, float height)
{
    return Layout().layoutRoot(element->style(), element, width, height);
}

} // namespace lunasvg
