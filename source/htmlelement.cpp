#include "htmlelement.h"
#include "cssgradient.h"
#include "cssvalue.h"
#include "svglayoutstate.h"
#include "svgrenderstate.h"
#include "svgparserutils.h"
#include "svgfilterelement.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace lunasvg {

static HtmlDisplay parseHtmlDisplay(const std::string_view& input)
{
    static const std::pair<std::string_view, HtmlDisplay> names[] = {
        {"inline", HtmlDisplay::Inline},
        {"inline-block", HtmlDisplay::InlineBlock},
        {"block", HtmlDisplay::Block},
        {"flow-root", HtmlDisplay::FlowRoot},
        {"list-item", HtmlDisplay::ListItem},
        {"flex", HtmlDisplay::Flex},
        {"inline-flex", HtmlDisplay::InlineFlex},
        {"table", HtmlDisplay::Table},
        {"inline-table", HtmlDisplay::InlineTable},
        {"table-row-group", HtmlDisplay::TableRowGroup},
        {"table-header-group", HtmlDisplay::TableRowGroup},
        {"table-footer-group", HtmlDisplay::TableRowGroup},
        {"table-row", HtmlDisplay::TableRow},
        {"table-cell", HtmlDisplay::TableCell},
        {"table-caption", HtmlDisplay::TableCaption},
        {"none", HtmlDisplay::None}
    };

    for(const auto& [name, display] : names) {
        if(input == name) {
            return display;
        }
    }

    return HtmlDisplay::Inline;
}

std::vector<std::string_view> splitCss(std::string_view input, char separator)
{
    std::vector<std::string_view> parts;
    int depth = 0;
    size_t start = 0;
    for(size_t i = 0; i <= input.length(); ++i) {
        if(i == input.length() || (depth == 0 && (separator == ' ' ? IS_WS(input[i]) : input[i] == separator))) {
            auto part = input.substr(start, i - start);
            stripLeadingAndTrailingSpaces(part);
            if(!part.empty())
                parts.push_back(part);
            start = i + 1;
        } else if(input[i] == '(' || input[i] == '[') {
            ++depth;
        } else if(input[i] == ')' || input[i] == ']') {
            --depth;
        }
    }

    return parts;
}

std::vector<HtmlShadow> parseShadows(const SVGElement* element, PropertyID id, const Color& currentColor)
{
    constexpr size_t kMaxShadows = 32;
    std::vector<HtmlShadow> shadows;
    LengthContext lengthContext(element);
    for(auto part : splitCss(element->getAttribute(id), ',')) {
        HtmlShadow shadow;
        shadow.color = currentColor;
        float* const values[] = {&shadow.x, &shadow.y, &shadow.blur, &shadow.spread};
        size_t count = 0;
        for(auto word : splitCss(part)) {
            Length length;
            if(word == "inset")
                shadow.isInside = true;
            else if(!length.parse(word, LengthNegativeMode::Allow))
                shadow.color = parseCssColor(word, currentColor);
            else if(count < 4) {
                *values[count++] = lengthContext.valueForLength(length, LengthDirection::Diagonal);
            }
        }

        if(count >= 2 && shadow.color.isVisible() && shadows.size() < kMaxShadows) {
            shadow.blur = std::clamp(shadow.blur, 0.f, 10000.f); // a wider one can't be seen
            shadows.push_back(shadow);
        }
    }

    return shadows;
}

// The width, the style and the color, in any order.
static HtmlBorder parseBorder(std::string_view input, const LengthContext& lengthContext, const Color& currentColor)
{
    HtmlBorder border;
    border.width = 3.f;
    border.color = currentColor;
    auto isDrawn = false;
    while(skipOptionalSpaces(input)) {
        size_t count = 0;
        int depth = 0;
        while(count < input.length() && (depth > 0 || !IS_WS(input[count]))) {
            if(input[count] == '(') ++depth;
            if(input[count] == ')') --depth;
            ++count;
        }

        const auto word = input.substr(0, count);
        input.remove_prefix(count);
        Length length;
        if(word == "none" || word == "hidden")
            return HtmlBorder();
        if(word == "dashed" || word == "dotted" || word == "double") {
            isDrawn = true;
            border.style = word == "dashed" ? HtmlBorderStyle::Dashed : word == "dotted" ? HtmlBorderStyle::Dotted : HtmlBorderStyle::Double;
        } else if(word == "solid" || word == "groove" || word == "ridge" || word == "inset" || word == "outset") {
            isDrawn = true;
            border.darkSides = word == "inset" ? 1 << HtmlTop | 1 << HtmlLeft : word == "outset" ? 1 << HtmlBottom | 1 << HtmlRight : 0;
        }
        else if(word == "thin")
            border.width = 1.f;
        else if(word == "medium")
            border.width = 3.f;
        else if(word == "thick")
            border.width = 5.f;
        else if(length.parse(word, LengthNegativeMode::Forbid))
            border.width = lengthContext.valueForLength(length, LengthDirection::Diagonal);
        else {
            border.color = parseCssColor(word, currentColor);
        }
    }

    return isDrawn && border.width > 0.f ? border : HtmlBorder();
}

HtmlStyle makeHtmlStyle(const SVGElement* element, const SVGLayoutState& state)
{
    HtmlStyle style;
    LengthContext lengthContext(element);
    // The units of the text are resolved here. The percentages depend on the box around.
    auto lengthOf = [&](PropertyID id) -> std::optional<Length> {
        Length length;
        if(!length.parse(element->getAttribute(id), LengthNegativeMode::Allow))
            return std::nullopt;
        return length.convert([&](const Length& part) { return lengthContext.valueForLength(part, LengthDirection::Diagonal); });
    };

    auto wordOf = [&](PropertyID id) {
        std::string_view value(element->getAttribute(id));
        stripLeadingAndTrailingSpaces(value);
        for(std::string_view prefix : {"unsafe ", "safe ", "first ", "last "}) {
            if(value.substr(0, prefix.length()) == prefix) {
                value.remove_prefix(prefix.length());
            }
        }

        return std::string(value);
    };

    style.display = state.display() == Display::None ? HtmlDisplay::None : parseHtmlDisplay(wordOf(PropertyID::Display));
    style.font = state.font();
    style.features = fontFeatures(state.font_variant(), state.font_kerning(), state.font_feature_settings());
    style.weight = state.font_weight_number();
    style.isItalic = state.font_style() == FontStyle::Italic;
    style.isRightToLeft = state.direction() == Direction::Rtl;
    style.isVisible = state.visibility() == Visibility::Visible;
    style.breaksLines = state.breaks_lines();
    style.breaksWords = state.breaks_words();
    style.keepsNewlines = state.keeps_newlines();
    style.keepsSpaces = state.white_space() == WhiteSpace::Preserve;
    style.lineHeight = state.line_height();
    auto spacing = [&](const Length& length) {
        return length.resolve([&](const Length& part) { return part.units() == LengthUnits::Percent ? part.value() * state.font_size() / 100.f : lengthContext.valueForLength(part, LengthDirection::Diagonal); });
    };

    style.letterSpacing = spacing(state.letter_spacing());
    style.wordSpacing = spacing(state.word_spacing());
    style.decoration = state.text_decoration();
    style.textAlign = state.text_align();
    style.textTransform = state.text_transform();
    style.color = state.color();
    style.background = state.background_color();
    style.opacity = state.opacity();
    static const PropertyID borders[] = {PropertyID::Border_Top, PropertyID::Border_Right, PropertyID::Border_Bottom, PropertyID::Border_Left};
    static const PropertyID margins[] = {PropertyID::Margin_Top, PropertyID::Margin_Right, PropertyID::Margin_Bottom, PropertyID::Margin_Left};
    static const PropertyID paddings[] = {PropertyID::Padding_Top, PropertyID::Padding_Right, PropertyID::Padding_Bottom, PropertyID::Padding_Left};
    for(int side = 0; side < 4; ++side) {
        style.borders[side] = parseBorder(element->getAttribute(borders[side]), lengthContext, style.color);
        if(auto& border = style.borders[side]; border.darkSides) {
            auto table = element;
            while(table && isHtmlElement(table->id()) && !table->hasAttribute(PropertyID::Border_Collapse))
                table = table->parentElement();
            // All the borders that are shared are dark.
            if(border.darkSides & 1 << side || (table && table->getAttribute(PropertyID::Border_Collapse).find("collapse") != std::string::npos)) {
                const auto& color = border.color;
                const auto brightest = std::max({color.redF(), color.greenF(), color.blueF()});
                const auto scale = brightest > 0.33f ? (brightest - 0.33f) / brightest : 0.f;
                border.color = Color(static_cast<int>(color.red() * scale + 0.5f), static_cast<int>(color.green() * scale + 0.5f), static_cast<int>(color.blue() * scale + 0.5f), color.alpha());
            }
        }

        style.margins[side] = lengthOf(margins[side]).value_or(Length());
        style.autoMargins[side] = wordOf(margins[side]) == "auto";
        style.paddings[side] = lengthOf(paddings[side]).value_or(Length());
    }

    if(auto radius = lengthOf(PropertyID::Border_Radius); radius)
        (radius->units() == LengthUnits::Percent ? style.radiusPercent : style.radius) = radius->value();
    style.width = lengthOf(PropertyID::Css_Width);
    style.height = lengthOf(PropertyID::Css_Height);
    style.minWidth = lengthOf(PropertyID::Css_Min_Width);
    style.maxWidth = lengthOf(PropertyID::Css_Max_Width);
    style.minHeight = lengthOf(PropertyID::Css_Min_Height);
    style.maxHeight = lengthOf(PropertyID::Css_Max_Height);
    static const PropertyID offsets[] = {PropertyID::Css_Top, PropertyID::Css_Right, PropertyID::Css_Bottom, PropertyID::Css_Left};
    if(const auto position = wordOf(PropertyID::Position); position == "absolute" || position == "fixed")
        style.position = position == "fixed" ? HtmlPosition::Fixed : HtmlPosition::Absolute;
    else if(position == "relative" || position == "sticky")
        style.position = HtmlPosition::Relative;
    for(int side = 0; side < 4 && style.position != HtmlPosition::Static; ++side)
        style.offsets[side] = lengthOf(offsets[side]);
    if(Length layer; layer.parse(wordOf(PropertyID::Z_Index), LengthNegativeMode::Allow))
        style.layer = static_cast<int>(std::clamp(layer.value(), -1e6f, 1e6f));
    const auto isOut = style.position == HtmlPosition::Absolute || style.position == HtmlPosition::Fixed;
    if(isOut) {
        // They are never in the middle of a line.
        switch(style.display) {
        case HtmlDisplay::None:
        case HtmlDisplay::Table:
        case HtmlDisplay::Flex:
            break;
        case HtmlDisplay::InlineTable:
            style.display = HtmlDisplay::Table;
            break;
        case HtmlDisplay::InlineFlex:
            style.display = HtmlDisplay::Flex;
            break;
        default:
            style.display = HtmlDisplay::FlowRoot;
            break;
        }
    }

    style.hasShadow = element->hasAttribute(PropertyID::Box_Shadow);
    style.hasEllipsis = wordOf(PropertyID::Text_Overflow) == "ellipsis" && element->isOverflowHidden();
    style.outline = parseBorder(element->getAttribute(PropertyID::Outline), lengthContext, style.color);
    if(const auto offset = lengthOf(PropertyID::Outline_Offset); offset && offset->units() != LengthUnits::Percent)
        style.outlineOffset = offset->value();
    style.gradients = wordOf(PropertyID::Background_Image);
    if(style.gradients.find("-gradient(") == std::string::npos)
        style.gradients.clear();
    if(const auto blur = wordOf(PropertyID::Backdrop_Filter); blur.substr(0, 5) == "blur(") {
        Length radius;
        if(radius.parse(std::string_view(blur).substr(5, blur.find(')') - 5), LengthNegativeMode::Forbid)) {
            style.backdropBlur = lengthContext.valueForLength(radius, LengthDirection::Diagonal);
        }
    }

    if(element->id() == ElementID::HtmlImg) {
        if(!style.width)
            style.width = lengthOf(PropertyID::Width);
        if(!style.height) {
            style.height = lengthOf(PropertyID::Height);
        }
    }

    style.isBorderBox = wordOf(PropertyID::Box_Sizing) == "border-box";
    style.isColumn = wordOf(PropertyID::Flex_Direction).substr(0, 6) == "column";
    style.isWrapped = wordOf(PropertyID::Flex_Wrap) == "wrap";
    if(Length grow; grow.parse(wordOf(PropertyID::Flex_Grow), LengthNegativeMode::Forbid))
        style.flexGrow = grow.value();
    if(Length shrink; shrink.parse(wordOf(PropertyID::Flex_Shrink), LengthNegativeMode::Forbid))
        style.flexShrink = shrink.value();
    // How much it grows, how much it shrinks and from which size. Without the last one, from nothing.
    const auto flex = wordOf(PropertyID::Flex);
    if(flex == "auto") {
        style.flexGrow = 1.f;
    } else if(Length grow; grow.parse(flex.substr(0, flex.find(' ')), LengthNegativeMode::Forbid) && grow.units() == LengthUnits::None) {
        style.flexGrow = grow.value();
        Length basis;
        const auto last = flex.substr(flex.rfind(' ') + 1);
        if(!basis.parse(last, LengthNegativeMode::Forbid))
            style.flexBasis = std::nullopt;
        else if(basis.units() == LengthUnits::None)
            style.flexBasis = Length(0.f, LengthUnits::None);
        else {
            style.flexBasis = basis.convert([&](const Length& part) { return lengthContext.valueForLength(part, LengthDirection::Diagonal); });
        }
    }

    if(auto gap = lengthOf(PropertyID::Row_Gap); gap && gap->units() != LengthUnits::Percent)
        style.rowGap = std::max(0.f, gap->value());
    if(auto gap = lengthOf(PropertyID::Column_Gap); gap && gap->units() != LengthUnits::Percent)
        style.columnGap = std::max(0.f, gap->value());
    if(auto spacing = lengthOf(PropertyID::Border_Spacing); spacing && spacing->units() != LengthUnits::Percent)
        style.cellSpacing = std::max(0.f, spacing->value());
    style.collapsesBorders = wordOf(PropertyID::Border_Collapse) == "collapse";
    style.alignItems = wordOf(PropertyID::Align_Items);
    style.alignSelf = wordOf(PropertyID::Align_Self);
    style.justifyContent = wordOf(PropertyID::Justify_Content);
    style.verticalAlign = wordOf(PropertyID::Vertical_Align);
    style.listStyle = state.list_style();
    return style;
}

HTMLElement::HTMLElement(Document* document, ElementID id)
    : SVGElement(document, id)
{
}

SVGSVGElement* HTMLElement::drawing() const
{
    const auto child = id() == ElementID::HtmlImg ? toSVGElement(firstChild()) : nullptr;
    return child && child->id() == ElementID::Svg ? static_cast<SVGSVGElement*>(child) : nullptr;
}

Size HTMLElement::imageSize() const
{
    if(const auto svg = drawing()) {
        const auto& viewBox = svg->viewBox().value();
        return viewBox.isValid() && viewBox.w > 0.f ? Size(300.f, 300.f * viewBox.h / viewBox.w) : Size(300.f, 150.f);
    }

    if(m_imageDocument)
        return Size(m_imageDocument->width(), m_imageDocument->height());
    return Size(static_cast<float>(m_image.width()), static_cast<float>(m_image.height()));
}

void HTMLElement::layoutElement(const SVGLayoutState& state)
{
    SVGElement::layoutElement(state);
    m_style = makeHtmlStyle(this, state);
}

void HTMLElement::parseAttribute(PropertyID id, const std::string& value)
{
    if(id == PropertyID::Href && this->id() == ElementID::HtmlImg) {
        m_imageDocument = loadDocumentResource(value);
        m_image = m_imageDocument ? Bitmap() : loadImageResource(value);
    } else {
        SVGElement::parseAttribute(id, value);
    }
}

void wrapDrawings(SVGElement* root)
{
    std::vector<SVGElement*> drawings;
    root->transverse([&](SVGElement* element) {
        const auto parent = element->parentElement();
        if(element->id() == ElementID::Svg && parent && (isHtmlElement(parent->id()) || parent->id() == ElementID::ForeignObject)) {
            drawings.push_back(element);
        }
    });

    for(auto drawing : drawings) {
        auto wrapper = SVGElement::create(drawing->document(), ElementID::HtmlImg);
        const auto box = wrapper.get();
        for(const auto& attribute : drawing->attributes()) {
            const auto id = attribute.id();
            if(id == PropertyID::Width || id == PropertyID::Height)
                box->setAttribute(attribute.specificity(), id == PropertyID::Width ? PropertyID::Css_Width : PropertyID::Css_Height, attribute.value());
            else if(isHtmlProperty(id) || id == PropertyID::Display || id == PropertyID::Background_Color) {
                box->setAttribute(attribute.specificity(), id, attribute.value());
            }
        }

        box->addChild(drawing->parentElement()->replaceChild(drawing, std::move(wrapper)));
    }
}

SVGForeignObjectElement::SVGForeignObjectElement(Document* document)
    : SVGGraphicsElement(document, ElementID::ForeignObject)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow)
    , m_width(PropertyID::Width, LengthDirection::Horizontal, LengthNegativeMode::Forbid)
    , m_height(PropertyID::Height, LengthDirection::Vertical, LengthNegativeMode::Forbid)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_width);
    addProperty(m_height);
}

Rect SVGForeignObjectElement::fillBoundingBox() const
{
    LengthContext lengthContext(this);
    return Rect(lengthContext.valueForLength(m_x), lengthContext.valueForLength(m_y), lengthContext.valueForLength(m_width), lengthContext.valueForLength(m_height));
}

Rect SVGForeignObjectElement::strokeBoundingBox() const
{
    auto box = fillBoundingBox();
    if(isOverflowHidden())
        return box;
    // The text can go out of its box, and the letters out of theirs.
    const auto origin = box.origin();
    for(const auto& item : m_box.items) {
        auto rect = item.rect;
        if(item.type == HtmlItem::Type::Text)
            rect.inflate(item.glyphs.font().size());
        if(item.type == HtmlItem::Type::Box && item.element->hasAttribute(PropertyID::Box_Shadow)) {
            for(const auto& shadow : parseShadows(item.element, PropertyID::Box_Shadow, Color::Black)) {
                auto around = item.rect;
                around.move(shadow.x, shadow.y);
                around.inflate(std::max(0.f, shadow.spread) + shadow.blur * 1.5f);
                rect.unite(around);
            }
        }

        if(item.isClipped)
            rect.intersect(item.clip);
        rect.move(origin);
        box.unite(rect);
    }

    return box;
}

void SVGForeignObjectElement::layout(SVGLayoutState& state)
{
    SVGLayoutState newState(state, this);
    layoutElement(newState);
    layoutChildren(newState);
    m_style = makeHtmlStyle(this, newState);
    m_style.background = Color::Transparent;
    m_box = HtmlBox();
    if(isDisplayNone())
        return;
    const auto box = fillBoundingBox();
    if(!box.isEmpty()) {
        m_box = layoutHtml(this, box.w, box.h);
        for(const auto& item : m_box.items) {
            if(item.type != HtmlItem::Type::Image)
                continue;
            if(const auto svg = static_cast<const HTMLElement*>(item.element)->drawing()) {
                svg->setSize(item.rect.size());
            }
        }
    }
}

// The opacity of the elements around, which is applied to each color.
static float opacityInside(const SVGElement* element)
{
    auto opacity = 1.f;
    for(; element && isHtmlElement(element->id()); element = element->parentElement())
        opacity *= element->opacity();
    return opacity;
}

static StrokeData dashedStroke(const HtmlBorder& border)
{
    StrokeData stroke(border.width);
    if(border.style == HtmlBorderStyle::Dashed) {
        const auto dash = border.width * (border.width >= 3.f ? 2.f : 3.f);
        stroke.setDashArray({dash, border.width >= 3.f ? border.width : dash});
    } else if(border.width < 3.f) {
        stroke.setDashArray({border.width, border.width});
    } else {
        stroke.setLineCap(LineCap::Round);
        stroke.setDashArray({0.f, border.width * 2.f});
    }

    return stroke;
}

static float radiusOf(const HtmlStyle& style, const Rect& rect)
{
    const auto side = std::max(0.f, std::min(rect.w, rect.h));
    return std::clamp(style.radius + side * style.radiusPercent / 100.f, 0.f, side / 2.f);
}

static Path roundRect(const Rect& rect, float radius)
{
    Path path;
    radius = std::clamp(radius, 0.f, std::max(0.f, std::min(rect.w, rect.h) / 2.f));
    path.addRoundRect(rect.x, rect.y, rect.w, rect.h, radius, radius);
    return path;
}

void renderShadow(const HtmlShadow& shadow, const Rect& bounds, Canvas& canvas, const Transform& transform, const std::function<void(Canvas&)>& draw)
{
    if(shadow.blur <= 0.f) {
        draw(canvas);
        return;
    }

    const auto deviationX = shadow.blur / 2.f * transform.xScale();
    const auto deviationY = shadow.blur / 2.f * transform.yScale();
    auto area = canvas.extents();
    area.inflate(deviationX * 3.f + 2.f, deviationY * 3.f + 2.f);
    area.intersect(transform.mapRect(bounds));
    if(area.isEmpty())
        return;
    const auto source = Canvas::create(area);
    draw(*source);
    if(const auto blurred = blurCanvas(*source, canvas.extents(), deviationX, deviationY)) {
        canvas.blendCanvas(*blurred, BlendMode::Src_Over, 1.f);
    }
}

static StrokeData dashedLine(bool isDashed, float width, float length, bool isClosed)
{
    StrokeData stroke(width);
    auto bestGap = [&](float dash, float gap) {
        const auto available = isClosed ? length : length + gap;
        const auto count = std::max(1.f, std::floor(available / (dash + gap)));
        const auto more = count + 1.f;
        const auto gaps = isClosed ? count : count - 1.f, moreGaps = isClosed ? more : more - 1.f;
        const auto large = gaps > 0.f ? (length - count * dash) / gaps : 0.f, small = (length - more * dash) / moreGaps;
        return gaps > 0.f && (small <= 0.f || std::abs(large - gap) < std::abs(small - gap)) ? large : std::max(small, 0.01f);
    };

    if(isDashed || width <= 3.f) {
        auto dash = isDashed ? width * (width >= 3.f ? 2.f : 3.f) : width;
        auto gap = isDashed ? width * (width >= 3.f ? 1.f : 2.f) : width;
        if(length <= dash * 2.f)
            return stroke;
        if(length <= dash * 2.f + gap) {
            const auto scale = length / (dash * 2.f + gap);
            dash *= scale;
            gap *= scale;
        } else {
            gap = bestGap(dash, gap);
        }

        stroke.setDashArray({dash, gap});
        return stroke;
    }

    stroke.setLineCap(LineCap::Round);
    stroke.setDashArray({0.f, length < width * 2.f ? width * 2.f : bestGap(width, width) + width - 0.01f});
    return stroke;
}

static Path decorationPath(TextDecorationStyle style, float x, float y, float width, float thickness, bool isAbove, std::optional<StrokeData>& stroke)
{
    constexpr float kMaxPieces = 10000.f; // the ones of a longer line can't be seen
    Path path;
    if(width <= 0.f)
        return path;
    if(style != TextDecorationStyle::Double && !(width <= std::max(1.f, thickness) * kMaxPieces))
        style = TextDecorationStyle::Solid;
    if(style == TextDecorationStyle::Dotted || style == TextDecorationStyle::Dashed) {
        const auto isDashed = style == TextDecorationStyle::Dashed;
        const auto inset = !isDashed && thickness > 3.f ? thickness / 2.f : 0.f;
        path.moveTo(x + inset, y + thickness / 2.f);
        path.lineTo(x + width - inset, y + thickness / 2.f);
        stroke = dashedLine(isDashed, thickness, width - inset * 2.f, false);
        return path;
    }

    if(style == TextDecorationStyle::Wavy) {
        // The curves of two waves of each side, which go up and down as much as three lines.
        const auto step = std::max(2.f, thickness) + 1.f;
        const auto height = 0.5f + std::round(3.f * std::max(1.f, thickness) + 0.5f);
        const auto middle = y + thickness / 2.f + (isAbove ? -height / 2.f : height / 2.f);
        path.moveTo(x - step, middle);
        for(auto left = x - step; left < x + width + step; left += step * 2.f)
            path.cubicTo(left + step, middle + height, left + step, middle - height, left + step * 2.f, middle);
        stroke = StrokeData(thickness);
        return path;
    }

    path.addRect(x, y, width, thickness);
    if(style == TextDecorationStyle::Double)
        path.addRect(x, y + (isAbove ? -1.f : 1.f) * (thickness + 1.f), width, thickness);
    return path;
}

void paintDecoration(TextDecorationStyle style, const Rect& line, bool isAbove, const GlyphRun* glyphs, const Point& origin, float scale, Canvas& canvas, const Transform& transform, const std::function<void(const Path&, const StrokeData*)>& paint)
{
    std::optional<StrokeData> stroke;
    const auto path = decorationPath(style, line.x, line.y, line.w, line.h, isAbove, stroke);
    if(path.isEmpty())
        return;
    auto band = path.boundingRect();
    const auto isWavy = style == TextDecorationStyle::Wavy;
    if(isWavy) // the curve is flatter than its control points
        band.inflate(0.f, -band.h * 0.355f);
    if(stroke)
        band.inflate(line.h / 2.f);
    std::vector<std::pair<float, float>> gaps;
    if(glyphs)
        gaps = glyphs->intercepts(origin, band.y, band.bottom());
    for(auto& [from, to] : gaps) {
        from = origin.x + (from - origin.x) * scale;
        to = origin.x + (to - origin.x) * scale;
    }

    if(gaps.empty() && !isWavy) {
        paint(path, stroke ? &*stroke : nullptr);
        return;
    }

    // The pieces between the letters.
    Path clip;
    const auto margin = std::min(line.h, 13.f);
    const auto visible = transform.inverse().mapRect(canvas.extents());
    auto left = std::max(line.x, visible.x);
    auto addPiece = [&](float right) {
        right = std::min(right, visible.right());
        if(right > left) {
            clip.addRect(left, band.y - 1.f, right - left, band.h + 2.f);
        }
    };

    for(const auto& [from, to] : gaps) {
        addPiece(std::min(from - margin, line.right()));
        left = std::max(left, to + margin);
    }

    addPiece(line.right());
    if(clip.isEmpty())
        return;
    canvas.save();
    canvas.clipPath(clip, FillRule::NonZero, transform);
    paint(path, stroke ? &*stroke : nullptr);
    canvas.restore();
}

// The ones outside are not seen through the box, and the ones inside are over its background. The first one is above the rest.
static void renderBoxShadows(const HtmlStyle& style, const std::vector<HtmlShadow>& shadows, bool isInside, const Rect& rect, float opacity, Canvas& canvas, const Transform& transform)
{
    auto box = rect;
    auto radius = style.radius;
    if(isInside) {
        const auto& borders = style.borders;
        box = Rect(rect.x + borders[HtmlLeft].width, rect.y + borders[HtmlTop].width, rect.w - borders[HtmlLeft].width - borders[HtmlRight].width, rect.h - borders[HtmlTop].width - borders[HtmlBottom].width);
        radius = std::max(0.f, radius - borders[HtmlTop].width);
    }

    if(box.isEmpty())
        return;
    for(auto shadow = shadows.rbegin(); shadow != shadows.rend(); ++shadow) {
        if(shadow->isInside != isInside)
            continue;
        auto shape = box;
        shape.move(shadow->x, shadow->y);
        shape.inflate(isInside ? -shadow->spread : shadow->spread);
        if(shape.isEmpty() && !isInside)
            continue;
        const auto shapeRadius = radius > 0.f ? std::max(0.f, radius + (isInside ? -shadow->spread : shadow->spread)) : 0.f;
        auto bounds = shape;
        auto path = shape.isEmpty() ? Path() : roundRect(shape, shapeRadius);
        canvas.save();
        if(isInside) {
            canvas.clipPath(roundRect(box, radius), FillRule::NonZero, transform);
            bounds = box;
            bounds.unite(shape);
            bounds.inflate(shadow->blur * 2.f + 1.f);
            path.addRect(bounds);
        } else {
            auto outside = roundRect(box, radius);
            auto around = box;
            around.unite(shape);
            around.inflate(shadow->blur * 2.f + 1.f);
            outside.addRect(around);
            canvas.clipPath(outside, FillRule::EvenOdd, transform);
        }

        renderShadow(*shadow, bounds, canvas, transform, [&](Canvas& target) {
            target.setColor(shadow->color.colorWithAlpha(opacity));
            target.fillPath(path, FillRule::EvenOdd, transform);
        });

        canvas.restore();
    }
}

static void renderBox(const SVGElement* element, const std::vector<HtmlShadow>& shadows, const HtmlStyle& style, const Rect& rect, float opacity, Canvas& canvas, const Transform& transform)
{
    const auto& borders = style.borders;
    const auto radius = radiusOf(style, rect);
    renderBoxShadows(style, shadows, false, rect, opacity, canvas, transform);
    if(style.background.isVisible()) {
        Path path;
        path.addRoundRect(rect.x, rect.y, rect.w, rect.h, radius, radius);
        canvas.setColor(style.background.colorWithAlpha(opacity));
        canvas.fillPath(path, FillRule::NonZero, transform);
    }

    if(!style.gradients.empty()) {
        canvas.save();
        canvas.clipPath(roundRect(rect, radius), FillRule::NonZero, transform);
        fillCssGradients(style.gradients, element, style.color, rect, opacity, canvas, transform);
        canvas.restore();
    }

    if(const auto& outline = style.outline; outline.width > 0.f && outline.color.isVisible()) {
        auto around = rect;
        around.inflate(style.outlineOffset + outline.width / 2.f);
        StrokeData stroke(outline.width);
        if(outline.style == HtmlBorderStyle::Dashed || outline.style == HtmlBorderStyle::Dotted)
            stroke = dashedStroke(outline);
        canvas.setColor(outline.color.colorWithAlpha(opacity));
        if(around.w > 0.f && around.h > 0.f) {
            canvas.strokePath(roundRect(around, radius > 0.f ? radius + style.outlineOffset + outline.width / 2.f : 0.f), stroke, transform);
        }
    }

    renderBoxShadows(style, shadows, true, rect, opacity, canvas, transform);
    const Rect inner(rect.x + borders[HtmlLeft].width, rect.y + borders[HtmlTop].width, rect.w - borders[HtmlLeft].width - borders[HtmlRight].width,
        rect.h - borders[HtmlTop].width - borders[HtmlBottom].width);
    if(std::all_of(borders, borders + 4, [&](const auto& border) { return border.width == borders[0].width && border.color.value() == borders[0].color.value(); })) {
        const auto& border = borders[0];
        if(border.width <= 0.f || !border.color.isVisible())
            return;
        Path path;
        canvas.setColor(border.color.colorWithAlpha(opacity));
        if(border.style == HtmlBorderStyle::Dashed || border.style == HtmlBorderStyle::Dotted) {
            const auto half = border.width / 2.f;
            const auto middle = std::max(0.f, radius - half);
            path.addRoundRect(rect.x + half, rect.y + half, std::max(0.f, rect.w - border.width), std::max(0.f, rect.h - border.width), middle, middle);
            canvas.strokePath(path, dashedStroke(border), transform);
            return;
        }

        if(border.style == HtmlBorderStyle::Double && border.width >= 3.f && !inner.isEmpty()) {
            const auto third = border.width / 3.f;
            const auto middle = std::max(0.f, radius - third);
            path.addRoundRect(rect.x + third, rect.y + third, rect.w - third * 2.f, rect.h - third * 2.f, middle, middle);
            path.addRoundRect(rect.x + third * 2.f, rect.y + third * 2.f, rect.w - third * 4.f, rect.h - third * 4.f, std::max(0.f, middle - third), std::max(0.f, middle - third));
        }

        path.addRoundRect(rect.x, rect.y, rect.w, rect.h, radius, radius);
        if(!inner.isEmpty()) {
            const auto innerRadius = std::max(0.f, radius - borders[0].width);
            path.addRoundRect(inner.x, inner.y, inner.w, inner.h, innerRadius, innerRadius);
        }

        canvas.fillPath(path, FillRule::EvenOdd, transform);
        return;
    }

    // Each side goes from the outer corners to the inner ones.
    const Point outside[] = {{rect.x, rect.y}, {rect.right(), rect.y}, {rect.right(), rect.bottom()}, {rect.x, rect.bottom()}};
    const Point inside[] = {{inner.x, inner.y}, {inner.right(), inner.y}, {inner.right(), inner.bottom()}, {inner.x, inner.bottom()}};
    for(int side = 0; side < 4; ++side) {
        if(borders[side].width <= 0.f || !borders[side].color.isVisible())
            continue;
        const auto next = (side + 1) % 4;
        Path path;
        canvas.setColor(borders[side].color.colorWithAlpha(opacity));
        if(borders[side].style == HtmlBorderStyle::Dashed || borders[side].style == HtmlBorderStyle::Dotted) {
            path.moveTo((outside[side].x + inside[side].x) / 2.f, (outside[side].y + inside[side].y) / 2.f);
            path.lineTo((outside[next].x + inside[next].x) / 2.f, (outside[next].y + inside[next].y) / 2.f);
            canvas.strokePath(path, dashedStroke(borders[side]), transform);
            continue;
        }

        path.moveTo(outside[side].x, outside[side].y);
        path.lineTo(outside[next].x, outside[next].y);
        path.lineTo(inside[next].x, inside[next].y);
        path.lineTo(inside[side].x, inside[side].y);
        path.close();
        canvas.fillPath(path, FillRule::NonZero, transform);
    }
}

static void renderText(const HtmlStyle& style, const HtmlItem& item, float opacity, Canvas& canvas, const Transform& transform)
{
    const auto& glyphs = item.glyphs;
    const auto origin = item.rect.origin();
    const auto color = style.color.colorWithAlpha(opacity);
    const auto thickness = std::max(1.f, style.font.size() / 10.f);
    // It is inherited.
    auto shadowed = item.element;
    while(shadowed && isHtmlElement(shadowed->id()) && !shadowed->hasAttribute(PropertyID::Text_Shadow))
        shadowed = shadowed->parentElement();
    if(shadowed && shadowed->hasAttribute(PropertyID::Text_Shadow)) {
        const auto shadows = parseShadows(shadowed, PropertyID::Text_Shadow, style.color);
        for(auto shadow = shadows.rbegin(); shadow != shadows.rend(); ++shadow) {
            const auto size = style.font.size();
            const Rect bounds(origin.x + shadow->x - size, origin.y + shadow->y - size * 2.f, item.rect.w + size * 2.f, size * 3.f);
            renderShadow(*shadow, bounds, canvas, transform, [&](Canvas& target) {
                target.setColor(shadow->color.colorWithAlpha(opacity));
                glyphs.fill(target, Point(origin.x + shadow->x, origin.y + shadow->y), transform);
            });
        }
    }

    auto drawLine = [&](float y, bool skipsInk) {
        const Rect line(origin.x, origin.y + y, item.rect.w, thickness);
        canvas.setColor(color);
        paintDecoration(TextDecorationStyle::Solid, line, false, skipsInk ? &glyphs : nullptr, origin, 1.f, canvas, transform, [&](const Path& path, const StrokeData*) {
            canvas.fillPath(path, FillRule::NonZero, transform);
        });
    };

    if(style.decoration & TextDecorationUnderline)
        drawLine(thickness, true);
    if(style.decoration & TextDecorationOverline)
        drawLine(-style.font.ascent(), true);
    canvas.setColor(color);
    if(glyphs.hasColors()) {
        glyphs.drawColors(canvas, nullptr, color.alphaF(), color.opaqueColor(), origin, transform);
    } else {
        glyphs.fill(canvas, origin, transform);
    }

    if(style.decoration & TextDecorationLineThrough) {
        drawLine(-style.font.ascent() / 3.f - thickness / 2.f, false);
    }
}

void SVGForeignObjectElement::renderItem(const HtmlItem& item, SVGRenderState& state) const
{
    if(item.element->isVisibilityHidden())
        return;
    const auto& transform = state.currentTransform();
    const auto isHtml = isHtmlElement(item.element->id());
    const auto& style = isHtml ? static_cast<const HTMLElement*>(item.element)->style() : m_style;
    const auto opacity = opacityInside(item.element);
    if(item.isClipped) {
        state->save();
        state->clipRect(item.clip, FillRule::NonZero, transform);
    }

    switch(item.type) {
    case HtmlItem::Type::Box:
        if(style.backdropBlur > 0.f || item.element->clipper()) {
            // What is behind, blurred as if it went on beyond the box, and only in the shape of the clip.
            SVGRenderState boxState(item.element, state, Transform::translated(item.rect.x, item.rect.y));
            boxState->save();
            boxState->clipRect(item.rect, FillRule::NonZero, transform);
            if(item.element->clipper() && !item.element->clipper()->requiresMasking())
                item.element->clipper()->applyClipPath(boxState);
            if(const auto blurred = blurCanvas(*state.canvas(), state->extents(), style.backdropBlur * transform.xScale(), style.backdropBlur * transform.yScale()))
                boxState->blendCanvas(*blurred, BlendMode::Src_Over, opacity);
            renderBox(item.element, {}, style, item.rect, opacity, *boxState, transform);
            boxState->restore();
            break;
        }

        renderBox(item.element, style.hasShadow ? parseShadows(item.element, PropertyID::Box_Shadow, style.color) : std::vector<HtmlShadow>(), style, item.rect, opacity, *state, transform);
        break;
    case HtmlItem::Type::Text:
        renderText(style, item, opacity, *state, transform);
        break;
    case HtmlItem::Type::Bullet: {
        Path path;
        if(style.listStyle.find("square") != std::string::npos)
            path.addRect(item.rect);
        else
            path.addEllipse(item.rect.x + item.rect.w / 2.f, item.rect.y + item.rect.h / 2.f, item.rect.w / 2.f, item.rect.h / 2.f);
        state->setColor(style.color.colorWithAlpha(opacity));
        if(style.listStyle.find("circle") != std::string::npos)
            state->strokePath(path, StrokeData(1.f), transform);
        else
            state->fillPath(path, FillRule::NonZero, transform);
        break;
    }

    case HtmlItem::Type::Image: {
        const auto element = static_cast<const HTMLElement*>(item.element);
        const auto size = element->imageSize();
        if(item.rect.isEmpty() || size.isEmpty())
            break;
        if(const auto svg = element->drawing()) {
            SVGRenderState newState(this, state, Transform::translated(item.rect.x, item.rect.y));
            svg->render(newState);
            break;
        }

        state->save();
        if(const auto radius = radiusOf(style, item.rect); radius > 0.f)
            state->clipPath(roundRect(item.rect, radius), FillRule::NonZero, transform);
        if(const auto document = element->imageDocument()) {
            auto imageTransform = transform;
            imageTransform.translate(item.rect.x, item.rect.y);
            imageTransform.scale(item.rect.w / size.w, item.rect.h / size.h);
            state->save();
            state->clipRect(item.rect, FillRule::NonZero, transform);
            SVGRenderState imageState(nullptr, nullptr, imageTransform, SVGRenderMode::Painting, state.canvas());
            document->rootElement()->render(imageState);
            state->restore();
        } else {
            state->drawImage(element->image(), item.rect, Rect(size), transform);
        }

        state->restore();
        break;
    }

    case HtmlItem::Type::Positioned:
        break;
    }

    if(item.isClipped) {
        state->restore();
    }
}

void SVGForeignObjectElement::render(SVGRenderState& state) const
{
    if(isDisplayNone() || m_box.items.empty() || state.mode() == SVGRenderMode::Clipping)
        return;
    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, localTransform());
    newState.beginGroup(blendInfo);
    const auto box = fillBoundingBox();
    if(isOverflowHidden())
        newState->clipRect(box, FillRule::NonZero, newState.currentTransform());
    SVGRenderState contentState(this, newState, Transform::translated(box.x, box.y));
    for(const auto& item : m_box.items)
        renderItem(item, contentState);
    newState.endGroup(blendInfo);
}

} // namespace lunasvg
