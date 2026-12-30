#include "svgtextelement.h"
#include "svglayoutstate.h"
#include "svgrenderstate.h"
#include "svggeometryelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace lunasvg {

inline const SVGTextNode* toSVGTextNode(const SVGNode* node)
{
    assert(node && node->isTextNode());
    return static_cast<const SVGTextNode*>(node);
}

inline const SVGTextPositioningElement* toSVGTextPositioningElement(const SVGNode* node)
{
    assert(node && node->isTextPositioningElement());
    return static_cast<const SVGTextPositioningElement*>(node);
}

static AlignmentBaseline resolveDominantBaseline(const SVGTextPositioningElement* element)
{
    switch(element->dominant_baseline()) {
    case DominantBaseline::Auto:
        if(element->isVerticalWritingMode())
            return AlignmentBaseline::Central;
        return AlignmentBaseline::Alphabetic;
    case DominantBaseline::UseScript:
    case DominantBaseline::NoChange:
    case DominantBaseline::ResetSize:
        return AlignmentBaseline::Auto;
    case DominantBaseline::Ideographic:
        return AlignmentBaseline::Ideographic;
    case DominantBaseline::Alphabetic:
        return AlignmentBaseline::Alphabetic;
    case DominantBaseline::Hanging:
        return AlignmentBaseline::Hanging;
    case DominantBaseline::Mathematical:
        return AlignmentBaseline::Mathematical;
    case DominantBaseline::Central:
        return AlignmentBaseline::Central;
    case DominantBaseline::Middle:
        return AlignmentBaseline::Middle;
    case DominantBaseline::TextAfterEdge:
        return AlignmentBaseline::TextAfterEdge;
    case DominantBaseline::TextBeforeEdge:
        return AlignmentBaseline::TextBeforeEdge;
    default:
        assert(false);
    }

    return AlignmentBaseline::Auto;
}

static float calculateBaselineOffset(const SVGTextPositioningElement* element)
{
    auto offset = element->baseline_offset();
    auto parent = element->parentElement();
    while(parent->isTextPositioningElement()) {
        offset += toSVGTextPositioningElement(parent)->baseline_offset();
        parent = parent->parentElement();
    }

    auto baseline = element->alignment_baseline();
    if(baseline == AlignmentBaseline::Auto || baseline == AlignmentBaseline::Baseline) {
        baseline = resolveDominantBaseline(element);
    }

    const auto& font = element->font();
    switch(baseline) {
    case AlignmentBaseline::BeforeEdge:
    case AlignmentBaseline::TextBeforeEdge:
        offset -= font.ascent();
        break;
    case AlignmentBaseline::Middle:
        offset -= font.xHeight() / 2.f;
        break;
    case AlignmentBaseline::Central:
        offset -= (font.ascent() + font.descent()) / 2.f;
        break;
    case AlignmentBaseline::AfterEdge:
    case AlignmentBaseline::TextAfterEdge:
    case AlignmentBaseline::Ideographic:
        offset -= font.descent();
        break;
    case AlignmentBaseline::Hanging:
        offset -= font.ascent() * 8.f / 10.f;
        break;
    case AlignmentBaseline::Mathematical:
        offset -= font.ascent() / 2.f;
        break;
    default:
        break;
    }

    return offset;
}

static bool needsTextAnchorAdjustment(const SVGTextPositioningElement* element)
{
    auto direction = element->direction();
    switch(element->text_anchor()) {
    case TextAnchor::Start:
        return direction == Direction::Rtl;
    case TextAnchor::Middle:
        return true;
    case TextAnchor::End:
        return direction == Direction::Ltr;
    default:
        assert(false);
    }

    return false;
}

static float calculateTextAnchorOffset(const SVGTextPositioningElement* element, float width)
{
    auto direction = element->direction();
    switch(element->text_anchor()) {
    case TextAnchor::Start:
        if(direction == Direction::Ltr)
            return 0.f;
        return -width;
    case TextAnchor::Middle:
        return -width / 2.f;
    case TextAnchor::End:
        if(direction == Direction::Ltr)
            return -width;
        return 0.f;
    default:
        assert(false);
    }

    return 0.f;
}

using SVGTextFragmentIterator = SVGTextFragmentList::iterator;

static float calculateTextChunkLength(SVGTextFragmentIterator begin, SVGTextFragmentIterator end, bool isVerticalText)
{
    float chunkLength = 0;
    const SVGTextFragment* lastFragment = nullptr;
    for(auto it = begin; it != end; ++it) {
        const SVGTextFragment& fragment = *it;
        chunkLength += isVerticalText ? fragment.height : fragment.width;
        if(!lastFragment) {
            lastFragment = &fragment;
            continue;
        }

        if(isVerticalText) {
            chunkLength += fragment.y - (lastFragment->y + lastFragment->height);
        } else {
            chunkLength += fragment.x - (lastFragment->x + lastFragment->width);
        }

        lastFragment = &fragment;
    }

    return chunkLength;
}

static void handleTextChunk(SVGTextFragmentIterator begin, SVGTextFragmentIterator end)
{
    const SVGTextFragment& firstFragment = *begin;
    const auto isVerticalText = firstFragment.element->isVerticalWritingMode();
    if(firstFragment.element->hasAttribute(PropertyID::TextLength)) {
        LengthContext lengthContext(firstFragment.element);
        auto textLength = lengthContext.valueForLength(firstFragment.element->textLength());
        auto chunkLength = calculateTextChunkLength(begin, end, isVerticalText);
        if(textLength > 0.f && chunkLength > 0.f) {
            size_t numCharacters = 0;
            for(auto it = begin; it != end; ++it) {
                const SVGTextFragment& fragment = *it;
                numCharacters += fragment.length;
            }

            if(firstFragment.element->lengthAdjust() == LengthAdjust::SpacingAndGlyphs) {
                auto textLengthScale = textLength / chunkLength;
                auto lengthAdjustTransform = Transform::translated(firstFragment.x, firstFragment.y);
                if(isVerticalText) {
                    lengthAdjustTransform.scale(1.f, textLengthScale);
                } else {
                    lengthAdjustTransform.scale(textLengthScale, 1.f);
                }

                lengthAdjustTransform.translate(-firstFragment.x, -firstFragment.y);
                for(auto it = begin; it != end; ++it) {
                    SVGTextFragment& fragment = *it;
                    fragment.lengthAdjustTransform = lengthAdjustTransform;
                }
            } else if(numCharacters > 1) {
                assert(firstFragment.element->lengthAdjust() == LengthAdjust::Spacing);
                size_t characterOffset = 0;
                auto textLengthShift = (textLength - chunkLength) / (numCharacters - 1);
                for(auto it = begin; it != end; ++it) {
                    SVGTextFragment& fragment = *it;
                    if(isVerticalText) {
                        fragment.y += textLengthShift * characterOffset;
                    } else {
                        fragment.x += textLengthShift * characterOffset;
                    }

                    characterOffset += fragment.length;
                }
            }
        }
    }

    if(needsTextAnchorAdjustment(firstFragment.element)) {
        auto chunkLength = calculateTextChunkLength(begin, end, isVerticalText);
        auto chunkOffset = calculateTextAnchorOffset(firstFragment.element, chunkLength);
        for(auto it = begin; it != end; ++it) {
            SVGTextFragment& fragment = *it;
            if(isVerticalText) {
                fragment.y += chunkOffset;
            } else {
                fragment.x += chunkOffset;
            }
        }
    }
}

// The path of a <textPath>, as segments with the distance to their start.
class TextPathGeometry {
public:
    explicit TextPathGeometry(const SVGTextPathElement* element);

    bool isEmpty() const { return m_segments.empty(); }
    float startOffset() const { return m_startOffset; }

    // Returns false beyond the ends.
    bool pointAt(float distance, Point& point, float& angle) const;

private:
    struct Segment {
        Point from;
        Point to;
        float start;
        float length;
    };

    static void traverse(void* closure, plutovg_path_command_t command, const plutovg_point_t* points, int npoints);
    std::vector<Segment> m_segments;
    Point m_first;
    Point m_current;
    float m_length = 0.f;
    float m_startOffset = 0.f;
};

void TextPathGeometry::traverse(void* closure, plutovg_path_command_t command, const plutovg_point_t* points, int)
{
    auto self = static_cast<TextPathGeometry*>(closure);
    if(command == PLUTOVG_PATH_COMMAND_MOVE_TO) {
        self->m_first = self->m_current = Point(points[0].x, points[0].y);
        return;
    }

    const auto to = command == PLUTOVG_PATH_COMMAND_CLOSE ? self->m_first : Point(points[0].x, points[0].y);
    const auto length = std::hypot(to.x - self->m_current.x, to.y - self->m_current.y);
    if(length > 0.f) {
        self->m_segments.push_back({self->m_current, to, self->m_length, length});
        self->m_length += length;
    }

    self->m_current = to;
}

TextPathGeometry::TextPathGeometry(const SVGTextPathElement* element)
{
    auto target = element->getTargetElement(element->document());
    if(target == nullptr || !target->isGeometryElement())
        return;
    Path path;
    static_cast<SVGGeometryElement*>(target)->updateShape(path);
    if(path.isNull())
        return;
    // Its own copy, because the path of an element is shared.
    auto copy = plutovg_path_clone(path.data());
    auto transform = target->localTransform();
    plutovg_path_transform(copy, &transform.matrix());
    plutovg_path_traverse_flatten(copy, traverse, this);
    plutovg_path_destroy(copy);

    const auto& offset = element->startOffset();
    if(offset.isPercent()) {
        m_startOffset = offset.value().value() * m_length / 100.f;
    } else {
        LengthContext lengthContext(element);
        m_startOffset = lengthContext.valueForLength(offset);
        std::string_view pathLength(target->getAttribute(PropertyID::PathLength));
        if(float value = 0.f; parseNumber(pathLength, value))
            m_startOffset = value > 0.f ? m_startOffset * m_length / value : m_length + 1.f;
    }
}

bool TextPathGeometry::pointAt(float distance, Point& point, float& angle) const
{
    if(m_segments.empty() || distance < 0.f || distance > m_length)
        return false;
    auto it = std::upper_bound(m_segments.begin(), m_segments.end(), distance, [](float value, const Segment& segment) { return value < segment.start; });
    const auto& segment = *std::prev(it);
    const auto t = std::min(1.f, (distance - segment.start) / segment.length);
    point = Point(segment.from.x + (segment.to.x - segment.from.x) * t, segment.from.y + (segment.to.y - segment.from.y) * t);
    angle = std::atan2(segment.to.y - segment.from.y, segment.to.x - segment.from.x);
    return true;
}

static const SVGTextPathElement* enclosingTextPath(const SVGElement* element)
{
    for(; element && element->isTextPositioningElement(); element = element->parentElement()) {
        if(element->id() == ElementID::TextPath) {
            return static_cast<const SVGTextPathElement*>(element);
        }
    }

    return nullptr;
}

// Moves every character, laid out on a horizontal line that starts at zero, to its place on the path.
static void placeOnPaths(SVGTextFragmentList& fragments)
{
    const SVGTextPathElement* current = nullptr;
    std::unique_ptr<TextPathGeometry> geometry;
    for(auto& fragment : fragments) {
        auto element = enclosingTextPath(fragment.element);
        if(element == nullptr)
            continue;
        if(element != current) {
            current = element;
            geometry = std::make_unique<TextPathGeometry>(element);
        }

        Point point;
        float angle = 0.f;
        const auto half = fragment.width / 2.f;
        if(!geometry->pointAt(geometry->startOffset() + fragment.x + half, point, angle)) {
            geometry->pointAt(0.f, point, angle);
            fragment.x = point.x;
            fragment.y = point.y;
            fragment.width = 0.f;
            fragment.length = 0;
            continue;
        }

        const auto cos = std::cos(angle);
        const auto sin = std::sin(angle);
        const auto normal = fragment.y;
        fragment.x = point.x - half * cos - normal * sin;
        fragment.y = point.y - half * sin + normal * cos;
        fragment.angle += angle * 180.f / PLUTOVG_PI;
    }
}

// Characters that stay upright in the middle of a vertical line: Chinese, Japanese, Korean and most of the symbols they use.
static bool isUprightCharacter(char32_t c)
{
    return (c >= 0x1100 && c <= 0x11FF) || (c >= 0x2E80 && c <= 0xA4CF && !(c >= 0x3008 && c <= 0x301F) && c != 0x30FC) || (c >= 0xAC00 && c <= 0xD7FF)
        || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF01 && c <= 0xFF60 && c != 0xFF08 && c != 0xFF09) || (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFF);
}

SVGTextFragmentsBuilder::SVGTextFragmentsBuilder(std::u32string& text, SVGTextFragmentList& fragments)
    : m_text(text), m_fragments(fragments)
{
    m_text.clear();
    m_fragments.clear();
}

void SVGTextFragmentsBuilder::build(const SVGTextElement* textElement)
{
    handleElement(textElement);
    // The space at the end, usually the indentation of the closing tag, is not part of the text.
    for(auto it = m_textPositions.rbegin(); it != m_textPositions.rend(); ++it) {
        if(!it->node->isTextNode() || it->startOffset == it->endOffset)
            continue;
        if(m_text.back() == ' ' && toSVGTextPositioningElement(it->node->parentElement())->white_space() == WhiteSpace::Default) {
            m_text.pop_back();
            for(auto& position : m_textPositions) {
                position.startOffset = std::min(position.startOffset, m_text.length());
                position.endOffset = std::min(position.endOffset, m_text.length());
            }
        }

        break;
    }

    for(const auto& position : m_textPositions) {
        fillCharacterPositions(position);
    }

    std::u32string_view wholeText(m_text);
    const SVGTextPathElement* currentPath = nullptr;
    for(const auto& textPosition : m_textPositions) {
        if(!textPosition.node->isTextNode() || textPosition.startOffset == textPosition.endOffset)
            continue;
        auto element = toSVGTextPositioningElement(textPosition.node->parentElement());
        const auto isVerticalText = element->isVerticalWritingMode();
        const auto isUprightText = element->isUprightTextOrientation();
        const auto& elementFont = element->font();
        auto font = elementFont;
        const auto textPath = enclosingTextPath(element);
        const auto isPathStart = textPath != currentPath;
        if(isPathStart) {
            currentPath = textPath;
            if(textPath) {
                m_x = 0.f;
                m_y = 0.f;
            }
        }

        SVGTextFragment fragment(element);
        auto isUprightFragment = false;
        auto recordTextFragment = [&](auto startOffset, auto endOffset) {
            auto text = wholeText.substr(startOffset, endOffset - startOffset);
            fragment.offset = startOffset;
            fragment.length = text.length();
            fragment.font = font;
            fragment.width = font.measureText(text);
            fragment.height = font.height() + font.lineGap();
            if(isVerticalText) {
                m_y += isUprightFragment ? font.size() : isUprightText ? fragment.height : fragment.width;
            } else {
                m_x += fragment.width;
            }

            m_fragments.push_back(fragment);
        };

        auto needsTextLengthSpacing = element->lengthAdjust() == LengthAdjust::Spacing && element->hasAttribute(PropertyID::TextLength);
        auto baselineOffset = calculateBaselineOffset(element);
        auto startOffset = textPosition.startOffset;
        auto textOffset = textPosition.startOffset;
        auto didStartTextFragment = false;
        auto applySpacingToNextCharacter = false;
        auto lastCharacter = 0u;
        auto lastAngle = 0.f;
        while(textOffset < textPosition.endOffset) {
            SVGCharacterPosition characterPosition;
            if(auto it = m_characterPositions.find(m_characterOffset); it != m_characterPositions.end()) {
                characterPosition = it->second;
                if(textPath) {
                    characterPosition.x.reset();
                    characterPosition.y.reset();
                }
            }

            auto currentCharacter = wholeText.at(textOffset);
            auto angle = characterPosition.rotate.value_or(0);
            auto dx = characterPosition.dx.value_or(0);
            auto dy = characterPosition.dy.value_or(0);

            auto shouldStartNewFragment = textPath || needsTextLengthSpacing || isVerticalText || applySpacingToNextCharacter
                || characterPosition.x || characterPosition.y || dx || dy || angle || angle != lastAngle;
            // Accents stay with their letter.
            const auto isMark = (currentCharacter >= 0x300 && currentCharacter <= 0x36F) || (currentCharacter >= 0x20D0 && currentCharacter <= 0x20F0);
            auto nextFont = isMark && textOffset > textPosition.startOffset ? font : element->fontForCharacter(currentCharacter);
            const auto isFontChange = nextFont.face().get() != font.face().get();
            shouldStartNewFragment = shouldStartNewFragment || isFontChange;
            if(shouldStartNewFragment && didStartTextFragment) {
                recordTextFragment(startOffset, textOffset);
                applySpacingToNextCharacter = false;
                startOffset = textOffset;
            }

            if(isFontChange)
                font = nextFont;
            auto startsNewTextChunk = (characterPosition.x || characterPosition.y || isPathStart) && textOffset == textPosition.startOffset;
            if(startsNewTextChunk || shouldStartNewFragment || !didStartTextFragment) {
                m_x = dx + characterPosition.x.value_or(m_x);
                m_y = dy + characterPosition.y.value_or(m_y);
                fragment.x = isVerticalText ? m_x + baselineOffset : m_x;
                fragment.y = isVerticalText ? m_y : m_y - baselineOffset;
                fragment.angle = angle;
                isUprightFragment = isVerticalText && !isUprightText && isUprightCharacter(currentCharacter);
                if(isVerticalText) {
                    if(isUprightFragment) {
                        fragment.x = m_x - font.measureText(wholeText.substr(textOffset, 1)) / 2.f;
                        fragment.y += font.size() * 0.88f;
                    } else if(isUprightText) {
                        fragment.y += font.height();
                    } else {
                        fragment.angle += 90.f;
                    }
                }

                fragment.startsNewTextChunk = startsNewTextChunk;
                didStartTextFragment = true;
            }

            auto spacing = element->letter_spacing();
            if(currentCharacter && lastCharacter && element->word_spacing()) {
                if(currentCharacter == ' ' && lastCharacter != ' ') {
                    spacing += element->word_spacing();
                }
            }

            if(spacing) {
                applySpacingToNextCharacter = true;
                if(isVerticalText) {
                    m_y += spacing;
                } else {
                    m_x += spacing;
                }
            }

            lastAngle = angle;
            lastCharacter = currentCharacter;
            ++textOffset;
            ++m_characterOffset;
        }

        recordTextFragment(startOffset, textOffset);
    }

    if(m_fragments.empty())
        return;
    auto it = m_fragments.begin();
    auto begin = m_fragments.begin();
    auto end = m_fragments.end();
    for(++it; it != end; ++it) {
        const SVGTextFragment& fragment = *it;
        if(!fragment.startsNewTextChunk)
            continue;
        handleTextChunk(begin, it);
        begin = it;
    }

    handleTextChunk(begin, it);
    placeOnPaths(m_fragments);
}

void SVGTextFragmentsBuilder::handleText(const SVGTextNode* node)
{
    const auto& text = node->data();
    if(text.empty())
        return;
    auto element = toSVGTextPositioningElement(node->parentElement());
    const auto startOffset = m_text.length();
    uint32_t lastCharacter = ' ';
    if(!m_text.empty()) {
        lastCharacter = m_text.back();
    }

    plutovg_text_iterator_t it;
    plutovg_text_iterator_init(&it, text.data(), text.length(), PLUTOVG_TEXT_ENCODING_UTF8);
    while(plutovg_text_iterator_has_next(&it)) {
        auto currentCharacter = plutovg_text_iterator_next(&it);
        // These have no shape of their own, they only change how others are joined or laid out.
        if(currentCharacter == 0xAD || (currentCharacter >= 0x200B && currentCharacter <= 0x200F) || (currentCharacter >= 0x202A && currentCharacter <= 0x202E)
            || (currentCharacter >= 0x2060 && currentCharacter <= 0x206F) || (currentCharacter >= 0xFE00 && currentCharacter <= 0xFE0F) || currentCharacter == 0xFEFF) {
            continue;
        }

        if(currentCharacter == '\t' || currentCharacter == '\n' || currentCharacter == '\r')
            currentCharacter = ' ';
        if(currentCharacter == ' ' && lastCharacter == ' ' && element->white_space() == WhiteSpace::Default)
            continue;
        m_text.push_back(currentCharacter);
        lastCharacter = currentCharacter;
    }

    if(startOffset < m_text.length()) {
        m_textPositions.emplace_back(node, startOffset, m_text.length());
    }
}

void SVGTextFragmentsBuilder::handleElement(const SVGTextPositioningElement* element)
{
    if(element->isDisplayNone())
        return;
    const auto itemIndex = m_textPositions.size();
    m_textPositions.emplace_back(element, m_text.length(), m_text.length());
    for(const auto& child : element->children()) {
        if(child->isTextNode()) {
            handleText(toSVGTextNode(child.get()));
        } else if(child->isTextPositioningElement()) {
            handleElement(toSVGTextPositioningElement(child.get()));
        }
    }

    auto& position = m_textPositions[itemIndex];
    assert(position.node == element);
    position.endOffset = m_text.length();
}

void SVGTextFragmentsBuilder::fillCharacterPositions(const SVGTextPosition& position)
{
    if(!position.node->isTextPositioningElement())
        return;
    auto element = toSVGTextPositioningElement(position.node);
    const auto& xList = element->x();
    const auto& yList = element->y();
    const auto& dxList = element->dx();
    const auto& dyList = element->dy();
    const auto& rotateList = element->rotate();

    auto xListSize = xList.size();
    auto yListSize = yList.size();
    auto dxListSize = dxList.size();
    auto dyListSize = dyList.size();
    auto rotateListSize = rotateList.size();
    if(!xListSize && !yListSize && !dxListSize && !dyListSize && !rotateListSize) {
        return;
    }

    LengthContext lengthContext(element);
    std::optional<float> lastRotation;
    for(auto offset = position.startOffset; offset < position.endOffset; ++offset) {
        auto index = offset - position.startOffset;
        if(index >= xListSize && index >= yListSize && index >= dxListSize && index >= dyListSize && index >= rotateListSize)
            break;
        auto& characterPosition = m_characterPositions[offset];
        if(index < xListSize)
            characterPosition.x = lengthContext.valueForLength(xList[index], LengthDirection::Horizontal);
        if(index < yListSize)
            characterPosition.y = lengthContext.valueForLength(yList[index], LengthDirection::Vertical);
        if(index < dxListSize)
            characterPosition.dx = lengthContext.valueForLength(dxList[index], LengthDirection::Horizontal);
        if(index < dyListSize)
            characterPosition.dy = lengthContext.valueForLength(dyList[index], LengthDirection::Vertical);
        if(index < rotateListSize) {
            characterPosition.rotate = rotateList[index];
            lastRotation = characterPosition.rotate;
        }
    }

    if(lastRotation == std::nullopt)
        return;
    auto offset = position.startOffset + rotateList.size();
    while(offset < position.endOffset) {
        m_characterPositions[offset++].rotate = lastRotation;
    }
}

SVGTextPositioningElement::SVGTextPositioningElement(Document* document, ElementID id)
    : SVGGraphicsElement(document, id)
    , m_x(PropertyID::X, LengthDirection::Horizontal, LengthNegativeMode::Allow)
    , m_y(PropertyID::Y, LengthDirection::Vertical, LengthNegativeMode::Allow)
    , m_dx(PropertyID::Dx, LengthDirection::Horizontal, LengthNegativeMode::Allow)
    , m_dy(PropertyID::Dy, LengthDirection::Vertical, LengthNegativeMode::Allow)
    , m_rotate(PropertyID::Rotate)
    , m_textLength(PropertyID::TextLength, LengthDirection::Horizontal, LengthNegativeMode::Forbid)
    , m_lengthAdjust(PropertyID::LengthAdjust, LengthAdjust::Spacing)
{
    addProperty(m_x);
    addProperty(m_y);
    addProperty(m_dx);
    addProperty(m_dy);
    addProperty(m_rotate);
    addProperty(m_textLength);
    addProperty(m_lengthAdjust);
}

void SVGTextPositioningElement::layoutElement(const SVGLayoutState& state)
{
    m_font = state.font();
    m_bold = state.font_weight() == FontWeight::Bold;
    m_italic = state.font_style() == FontStyle::Italic;
    m_fill = getPaintServer(state.fill(), state.fill_opacity());
    m_stroke = getPaintServer(state.stroke(), state.stroke_opacity());
    SVGGraphicsElement::layoutElement(state);

    LengthContext lengthContext(this);
    m_strokeData = getStrokeData(state);
    m_paint_order = state.paint_order();
    m_text_decoration = state.text_decoration();
    auto spacing = [&](const Length& length) {
        if(length.units() == LengthUnits::Percent)
            return length.value() * m_font.size() / 100.f;
        return lengthContext.valueForLength(length, LengthDirection::Diagonal);
    };

    m_letter_spacing = spacing(state.letter_spacing());
    m_word_spacing = spacing(state.word_spacing());

    m_baseline_offset = convertBaselineOffset(state.baseline_shit());
    m_alignment_baseline = state.alignment_baseline();
    m_dominant_baseline = state.dominant_baseline();
    m_text_anchor = state.text_anchor();
    m_white_space = state.white_space();
    m_writing_mode = state.writing_mode();
    m_text_orientation = state.text_orientation();
    m_direction = state.direction();
}

float SVGTextPositioningElement::convertBaselineOffset(const BaselineShift& baselineShift) const
{
    if(baselineShift.type() == BaselineShift::Type::Baseline)
        return 0.f;
    if(baselineShift.type() == BaselineShift::Type::Sub)
        return -m_font.height() / 2.f;
    if(baselineShift.type() == BaselineShift::Type::Super) {
        return m_font.height() / 2.f;
    }

    const auto& length = baselineShift.length();
    if(length.units() == LengthUnits::Percent)
        return length.value() * m_font.size() / 100.f;
    if(length.units() == LengthUnits::Ex)
        return length.value() * m_font.size() / 2.f;
    if(length.units() == LengthUnits::Em)
        return length.value() * m_font.size();
    return length.value();
}

SVGTextPathElement::SVGTextPathElement(Document* document)
    : SVGTextPositioningElement(document, ElementID::TextPath)
    , SVGURIReference(this)
    , m_startOffset(PropertyID::StartOffset, LengthDirection::Horizontal, LengthNegativeMode::Allow, 0.f, LengthUnits::None)
{
    addProperty(m_startOffset);
}

SVGTSpanElement::SVGTSpanElement(Document* document)
    : SVGTextPositioningElement(document, ElementID::Tspan)
{
}

SVGTextElement::SVGTextElement(Document* document)
    : SVGTextPositioningElement(document, ElementID::Text)
{
}

void SVGTextElement::layout(SVGLayoutState& state)
{
    SVGTextPositioningElement::layout(state);
    SVGTextFragmentsBuilder(m_text, m_fragments).build(this);
}

void SVGTextElement::render(SVGRenderState& state) const
{
    if(m_fragments.empty() || isVisibilityHidden() || isDisplayNone())
        return;
    SVGBlendInfo blendInfo(this);
    SVGRenderState newState(this, state, localTransform());
    newState.beginGroup(blendInfo);
    if(newState.mode() == SVGRenderMode::Clipping) {
        newState->setColor(Color::White);
    }

    std::u32string_view wholeText(m_text);
    for(const auto& fragment : m_fragments) {
        if(fragment.element->isVisibilityHidden())
            continue;
        auto transform = newState.currentTransform() * Transform::rotated(fragment.angle, fragment.x, fragment.y) * fragment.lengthAdjustTransform;
        auto text = wholeText.substr(fragment.offset, fragment.length);
        auto origin = Point(fragment.x, fragment.y);

        const auto& font = fragment.font;
        if(newState.mode() == SVGRenderMode::Clipping) {
            newState->fillText(text, font, origin, transform);
        } else {
            const auto& fill = fragment.element->fill();
            const auto& stroke = fragment.element->stroke();
            const auto decoration = fragment.element->isVerticalWritingMode() ? 0 : fragment.element->text_decoration();
            const auto thickness = font.size() / 10.f;
            auto drawLine = [&](float y) {
                // Up to the next fragment, which can be separated by the letter spacing.
                auto width = fragment.width;
                if(auto next = &fragment + 1; next < m_fragments.data() + m_fragments.size() && next->element == fragment.element
                    && next->y == fragment.y && !next->startsNewTextChunk && next->x > fragment.x && fragment.angle == 0.f) {
                    width = next->x - fragment.x;
                }

                Path path;
                path.addRect(fragment.x, fragment.y + y, width, thickness);
                if(fragment.length > 0 && fill.applyPaint(newState)) {
                    newState->fillPath(path, FillRule::NonZero, transform);
                }
            };

            if(decoration & TextDecorationUnderline)
                drawLine(thickness / 2.f);
            if(decoration & TextDecorationOverline)
                drawLine(-font.ascent());
            for(auto phase : fragment.element->paint_order()) {
                if(phase == PaintPhase::Fill && fill.applyPaint(newState)) {
                    newState->fillText(text, font, origin, transform);
                } else if(phase == PaintPhase::Stroke && stroke.applyPaint(newState)) {
                    newState->strokeText(text, fragment.element->strokeData(), font, origin, transform);
                }
            }

            if(decoration & TextDecorationLineThrough) {
                drawLine(-font.ascent() / 3.f - thickness / 2.f);
            }
        }
    }

    newState.endGroup(blendInfo);
}

Rect SVGTextElement::boundingBox(bool includeStroke) const
{
    auto boundingBox = Rect::Invalid;
    for(const auto& fragment : m_fragments) {
        const auto& font = fragment.font;
        const auto& stroke = fragment.element->stroke();
        auto fragmentTranform = Transform::rotated(fragment.angle, fragment.x, fragment.y) * fragment.lengthAdjustTransform;
        auto fragmentRect = Rect(fragment.x, fragment.y - font.ascent(), fragment.width, fragment.height);
        if(includeStroke && stroke.isRenderable())
            fragmentRect.inflate(fragment.element->strokeData().lineWidth() / 2.f);
        boundingBox.unite(fragmentTranform.mapRect(fragmentRect));
    }

    if(!boundingBox.isValid())
        boundingBox = Rect::Empty;
    return boundingBox;
}

} // namespace lunasvg
