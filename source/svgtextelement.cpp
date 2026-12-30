#include "svgtextelement.h"
#include "svglayoutstate.h"
#include "svgrenderstate.h"
#include "svggeometryelement.h"
#include "svgparserutils.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <numeric>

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

using SVGTextFragmentIterator = SVGTextFragmentList::iterator;

float SVGTextFragment::start() const
{
    return (element->isVerticalWritingMode() ? y : x) - startOffset;
}

void SVGTextFragment::setStart(float value)
{
    (element->isVerticalWritingMode() ? y : x) = value + startOffset;
}

Transform SVGTextFragment::transform() const
{
    auto transform = Transform::rotated(angle, x, y);
    if(lengthScale != 1.f) {
        transform.translate(x, y);
        transform.scale(isUpright ? 1.f : lengthScale, isUpright ? lengthScale : 1.f);
        transform.translate(-x, -y);
    }

    return transform;
}

static float calculateTextChunkLength(SVGTextFragmentIterator begin, SVGTextFragmentIterator end)
{
    float chunkLength = 0;
    const SVGTextFragment* lastFragment = nullptr;
    for(auto it = begin; it != end; ++it) {
        const SVGTextFragment& fragment = *it;
        chunkLength += fragment.advance;
        if(lastFragment)
            chunkLength += fragment.start() - (lastFragment->start() + lastFragment->advance);
        lastFragment = &fragment;
    }

    if(lastFragment)
        chunkLength += lastFragment->glyphs.trailingSpacing();
    return chunkLength;
}

// Puts the fragments in the order they are seen, which is not the one they are written when some of them go from right to left.
static void reorderFragments(SVGTextFragmentIterator begin, SVGTextFragmentIterator end)
{
    const auto count = static_cast<size_t>(end - begin);
    // How far each one is moved from where the previous one ends, which also moves the ones that follow it in the text.
    std::vector<float> shifts(count, 0.f);
    std::vector<size_t> order(count);
    uint8_t highest = 0;
    uint8_t lowestOdd = 255;
    for(size_t i = 0; i < count; ++i) {
        order[i] = i;
        if(i > 0)
            shifts[i] = shifts[i - 1] + begin[i].start() - begin[i - 1].start() - begin[i - 1].advance - begin[i - 1].glyphs.trailingSpacing();
        highest = std::max(highest, begin[i].level);
        if(begin[i].level % 2 == 1) {
            lowestOdd = std::min(lowestOdd, begin[i].level);
        }
    }

    if(highest == 0)
        return;
    for(auto level = highest; level >= lowestOdd; --level) {
        for(size_t i = 0; i < count; ++i) {
            const auto start = i;
            while(i < count && begin[order[i]].level >= level)
                ++i;
            std::reverse(order.begin() + start, order.begin() + i);
        }
    }

    auto current = begin->start();
    const auto startsNewTextChunk = begin->startsNewTextChunk;
    std::vector<SVGTextFragment> fragments;
    fragments.reserve(count);
    for(auto i : order) {
        auto& fragment = begin[i];
        // The space that goes after a letter is to its left when they go from right to left.
        const auto spacing = fragment.glyphs.trailingSpacing();
        const auto isRightToLeft = fragment.level % 2 == 1;
        fragment.setStart(current + shifts[i] + (isRightToLeft ? spacing : 0.f));
        current += fragment.advance + spacing;
        fragment.startsNewTextChunk = false;
        fragments.push_back(std::move(fragment));
    }

    fragments.front().startsNewTextChunk = startsNewTextChunk;
    std::move(fragments.begin(), fragments.end(), begin);
}

static void handleTextChunk(SVGTextFragmentIterator begin, SVGTextFragmentIterator end)
{
    // The first one in the text, whose attributes are used for all of them.
    const auto element = begin->element;
    for(auto it = begin; it != end;) {
        auto next = std::find_if(it + 1, end, [](const auto& fragment) { return fragment.isPositioned; });
        reorderFragments(it, next);
        it = next;
    }

    const auto origin = begin->start();
    if(element->hasAttribute(PropertyID::TextLength)) {
        LengthContext lengthContext(element);
        auto textLength = lengthContext.valueForLength(element->textLength());
        auto chunkLength = calculateTextChunkLength(begin, end);
        if(textLength > 0.f && chunkLength > 0.f) {
            size_t numCharacters = 0;
            for(auto it = begin; it != end; ++it)
                numCharacters += it->length;
            if(element->lengthAdjust() == LengthAdjust::SpacingAndGlyphs) {
                const auto scale = textLength / chunkLength;
                for(auto it = begin; it != end; ++it) {
                    const auto start = origin + (it->start() - origin) * scale;
                    it->startOffset *= scale;
                    it->advance *= scale;
                    it->lengthScale = scale;
                    it->setStart(start);
                }
            } else if(numCharacters > 1) {
                assert(element->lengthAdjust() == LengthAdjust::Spacing);
                size_t characterOffset = 0;
                auto textLengthShift = (textLength - chunkLength) / (numCharacters - 1);
                for(auto it = begin; it != end; ++it) {
                    it->setStart(it->start() + textLengthShift * characterOffset);
                    characterOffset += it->length;
                }
            }
        }
    }

    // Some can go back, beyond the start, and that also counts.
    auto first = origin;
    auto last = origin;
    for(auto it = begin; it != end; ++it) {
        const auto spacing = it->glyphs.trailingSpacing() * it->lengthScale;
        const auto isRightToLeft = it->level % 2 == 1;
        const auto start = it->start() - (isRightToLeft ? spacing : 0.f);
        const auto stop = it->start() + it->advance + (isRightToLeft ? 0.f : spacing);
        first = std::min({it == begin ? start : first, start, stop});
        last = std::max({it == begin ? stop : last, start, stop});
    }

    const auto isLeftToRight = element->direction() == Direction::Ltr;
    const auto anchor = element->text_anchor();
    const auto shift = origin - (anchor == TextAnchor::Middle ? (first + last) / 2.f : (anchor == TextAnchor::Start) == isLeftToRight ? first : last);
    for(auto it = begin; it != end && shift != 0.f; ++it) {
        it->setStart(it->start() + shift);
    }
}

// The path of a <textPath>, with the distance where the text starts.
class TextPathGeometry : public PathMeasure {
public:
    TextPathGeometry(const Path& path, const SVGElement* target, const SVGTextPathElement* element);

    static std::unique_ptr<TextPathGeometry> create(const SVGTextPathElement* element);

    float startOffset() const { return m_startOffset; }

    // As the one of the path, which can be followed on its other side.
    bool pointAt(float distance, Point& point, float& angle) const;

private:
    float m_startOffset = 0.f;
    bool m_isReversed = false;
};

TextPathGeometry::TextPathGeometry(const Path& path, const SVGElement* target, const SVGTextPathElement* element)
    : PathMeasure(path, target ? target->localTransform() : Transform::Identity)
    , m_isReversed(element->getAttribute(PropertyID::Side) == "right")
{
    const auto& offset = element->startOffset();
    if(offset.isPercent()) {
        m_startOffset = offset.value().value() * length() / 100.f;
    } else {
        LengthContext lengthContext(element);
        m_startOffset = lengthContext.valueForLength(offset);
        std::string_view pathLength(target ? target->getAttribute(PropertyID::PathLength) : emptyString);
        if(float value = 0.f; parseNumber(pathLength, value))
            m_startOffset = value > 0.f ? m_startOffset * length() / value : length() + 1.f;
    }
}

std::unique_ptr<TextPathGeometry> TextPathGeometry::create(const SVGTextPathElement* element)
{
    Path path;
    const SVGElement* target = nullptr;
    if(const auto& data = element->getAttribute(PropertyID::Path); !data.empty())
        path.parse(data.data(), data.length()); // what goes before an error is used
    if(path.isNull() || path.isEmpty()) {
        path = Path();
        const auto shape = element->getTargetElement(element->document());
        if(shape && shape->isGeometryElement())
            static_cast<SVGGeometryElement*>(shape)->updateShape(path);
        target = shape;
    }

    return path.isNull() ? nullptr : std::make_unique<TextPathGeometry>(path, target, element); // without it, the text is not drawn
}

bool TextPathGeometry::pointAt(float distance, Point& point, float& angle) const
{
    if(!PathMeasure::pointAt(m_isReversed ? length() - distance : distance, point, angle))
        return false;
    if(m_isReversed)
        angle += PLUTOVG_PI;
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
            geometry = TextPathGeometry::create(element);
        }

        // The line is turned around the middle of the character, which is the point that is on the path.
        const auto isVerticalText = fragment.element->isVerticalWritingMode();
        const auto middle = fragment.start() + fragment.advance / 2.f;
        Point point;
        float angle = 0.f;
        if(geometry == nullptr || !geometry->pointAt(geometry->startOffset() + middle, point, angle)) {
            if(geometry)
                geometry->pointAt(0.f, point, angle);
            fragment.x = point.x;
            fragment.y = point.y;
            fragment.width = 0.f;
            fragment.height = 0.f;
            fragment.glyphs = GlyphRun();
            continue;
        }

        if(isVerticalText)
            angle -= PLUTOVG_PI / 2.f;
        const auto cos = std::cos(angle);
        const auto sin = std::sin(angle);
        const auto dx = fragment.x - (isVerticalText ? 0.f : middle);
        const auto dy = fragment.y - (isVerticalText ? middle : 0.f);
        fragment.x = point.x + dx * cos - dy * sin;
        fragment.y = point.y + dx * sin + dy * cos;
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
    const auto levels = bidiLevels(wholeText, textElement->direction() == Direction::Rtl);
    std::vector<float> spacing(m_text.length(), 0.f);
    const SVGTextPathElement* currentPath = nullptr;
    uint32_t script = 0;
    size_t contextOffset = 0;
    for(size_t positionIndex = 0; positionIndex < m_textPositions.size(); ++positionIndex) {
        const auto& textPosition = m_textPositions[positionIndex];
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
            if(textPath) {
                m_x = 0.f;
                m_y = 0.f;
            } else if(const auto geometry = TextPathGeometry::create(currentPath)) {
                // The text goes on where the path ends.
                Point point;
                float angle;
                geometry->pointAt(geometry->length(), point, angle);
                m_x = point.x;
                m_y = point.y;
            }

            currentPath = textPath;
        }

        const auto baselineOffset = calculateBaselineOffset(element);
        SVGTextFragment fragment(element);
        auto isColor = false;
        auto isSmallCapital = false;
        auto recordTextFragment = [&](auto startOffset, auto endOffset, bool isJoined) {
            fragment.length = 0;
            for(auto offset = startOffset; offset < endOffset; ++offset) {
                if(offset == startOffset || !isClusterContinuation(wholeText, offset)) {
                    ++fragment.length;
                }
            }

            fragment.level = levels.empty() ? 0 : levels[startOffset];
            // The letters are not joined to the ones of another place.
            auto next = m_characterPositions.find(endOffset);
            const auto isNextPositioned = !textPath && next != m_characterPositions.end() && (next->second.x || next->second.y);
            TextStyle style;
            style.script = script;
            style.weight = element->fontWeight();
            style.isItalic = element->isItalic();
            style.isRightToLeft = fragment.level % 2 == 1;
            style.isColor = isColor || font.face().get() == elementFont.face().get();
            style.features = &element->fontFeatures();
            std::vector<FontFeature> verticalFeatures;
            if(fragment.isUpright && !isUprightText) {
                verticalFeatures = element->fontFeatures();
                verticalFeatures.push_back({0x76657274, 1}); // 'vert', the forms that marks have in a vertical text
                style.features = &verticalFeatures;
            }

            fragment.glyphs = GlyphRun(isNextPositioned ? wholeText.substr(0, endOffset) : wholeText, contextOffset, startOffset, endOffset - startOffset, font, style, spacing.data());
            fragment.width = fragment.glyphs.width();
            if(isJoined && !style.isRightToLeft) {
                // Two letters can be closer than others, even if each one is drawn apart.
                auto nextEnd = endOffset + 1;
                while(nextEnd < wholeText.length() && isClusterContinuation(wholeText, nextEnd))
                    ++nextEnd;
                m_advances.resize(wholeText.length());
                std::fill(m_advances.begin() + startOffset, m_advances.begin() + nextEnd, 0.f);
                GlyphRun(wholeText, contextOffset, startOffset, nextEnd - startOffset, font, style, spacing.data(), m_advances.data());
                if(m_advances[endOffset] != 0.f) {
                    fragment.width = std::accumulate(m_advances.begin() + startOffset, m_advances.begin() + endOffset, -fragment.glyphs.trailingSpacing());
                }
            }

            fragment.height = font.height() + font.lineGap();
            fragment.decorationOffset = 0.f;
            if(fragment.isUpright && !isUprightText) {
                fragment.x -= fragment.width / 2.f;
                fragment.decorationOffset = m_x - fragment.x;
            }

            fragment.decorationOffset += baselineOffset;
            fragment.advance = !fragment.isUpright ? fragment.width : isUprightText ? fragment.height : font.size();
            (isVerticalText ? m_y : m_x) += fragment.advance + fragment.glyphs.trailingSpacing();
            m_fragments.push_back(fragment);
        };

        auto needsTextLengthSpacing = element->lengthAdjust() == LengthAdjust::Spacing && element->hasAttribute(PropertyID::TextLength);
        auto startOffset = textPosition.startOffset;
        auto textOffset = textPosition.startOffset;
        auto didStartTextFragment = false;
        auto lastCharacter = 0u;
        auto lastAngle = 0.f;
        while(textOffset < textPosition.endOffset) {
            SVGCharacterPosition characterPosition;
            if(auto it = m_characterPositions.find(m_characterOffset); it != m_characterPositions.end()) {
                characterPosition = it->second;
                // Along a path there is only one dimension.
                if(textPath && (isVerticalText || !characterPosition.isOnPath))
                    characterPosition.x.reset();
                if(textPath && (!isVerticalText || !characterPosition.isOnPath)) {
                    characterPosition.y.reset();
                }
            }

            auto currentCharacter = wholeText.at(textOffset);
            const auto isUpright = isVerticalText && (isUprightText || isUprightCharacter(currentCharacter));
            auto angle = characterPosition.rotate.value_or(0);
            auto dx = characterPosition.dx.value_or(0);
            auto dy = characterPosition.dy.value_or(0);

            auto shouldStartNewFragment = textPath || needsTextLengthSpacing || isUpright || (isVerticalText && fragment.isUpright)
                || characterPosition.x || characterPosition.y || dx || dy || angle || angle != lastAngle;
            // Accents stay with their letter.
            const auto isContinuation = textOffset > textPosition.startOffset && isClusterContinuation(wholeText, textOffset);
            auto nextFont = isContinuation ? font : fontForText(elementFont, element->fontWeight(), element->isItalic(), wholeText, textOffset);
            if(isContinuation) {
                if(isSmallCapital)
                    m_text[textOffset] = changeCase(currentCharacter, true);
            } else {
                // The capitals of the font, smaller, if it does not have others.
                const auto capital = changeCase(currentCharacter, true);
                isSmallCapital = (element->fontVariant() & FontVariantSmallCaps) && (capital != currentCharacter || (element->fontVariant() & FontVariantAllSmallCaps)) && !hasSmallCapitals(nextFont);
                if(isSmallCapital) {
                    m_text[textOffset] = capital;
                    nextFont = Font(nextFont.face(), elementFont.size() * 0.7f);
                }
            }

            const auto isFontChange = nextFont.face().get() != font.face().get() || nextFont.size() != font.size();
            const auto nextScript = scriptOfCharacter(currentCharacter);
            const auto isScriptChange = nextScript && script && nextScript != script;
            const auto isLevelChange = !levels.empty() && textOffset > 0 && levels[textOffset] != levels[textOffset - 1];
            auto isJoined = !isFontChange && !characterPosition.x && !characterPosition.y;
            if(isContinuation) {
                shouldStartNewFragment = false;
            } else if(isScriptChange || isLevelChange || isColorEmoji(wholeText, textOffset) != isColor) {
                shouldStartNewFragment = true;
                isJoined = false;
            }

            shouldStartNewFragment = shouldStartNewFragment || isFontChange;
            if(shouldStartNewFragment && didStartTextFragment) {
                recordTextFragment(startOffset, textOffset, isJoined);
                startOffset = textOffset;
            }

            if(isFontChange)
                font = nextFont;
            if(nextScript)
                script = nextScript;
            if(!isContinuation)
                isColor = isColorEmoji(wholeText, textOffset);
            auto startsNewTextChunk = (characterPosition.x || characterPosition.y || isPathStart) && textOffset == textPosition.startOffset;
            if(startsNewTextChunk || shouldStartNewFragment || !didStartTextFragment) {
                m_x = dx + characterPosition.x.value_or(m_x);
                m_y = dy + characterPosition.y.value_or(m_y);
                fragment.x = isVerticalText ? m_x + baselineOffset : m_x;
                fragment.y = isVerticalText ? m_y : m_y - baselineOffset;
                fragment.angle = angle;
                fragment.isUpright = isUpright;
                fragment.startOffset = 0.f;
                if(isUpright) {
                    fragment.startOffset = isUprightText ? font.height() : font.size() * 0.88f;
                    fragment.y += fragment.startOffset;
                    if(!isUprightText)
                        fragment.x = m_x + (font.ascent() + font.descent() - elementFont.ascent() - elementFont.descent()) / 2.f; // the middle of the character
                } else if(isVerticalText) {
                    fragment.angle += 90.f;
                }

                fragment.startsNewTextChunk = startsNewTextChunk;
                if(characterPosition.x || characterPosition.y)
                    contextOffset = textOffset;
                fragment.isPositioned = characterPosition.x || characterPosition.y || startsNewTextChunk;
                didStartTextFragment = true;
            }

            if(!isCursiveScript(nextScript))
                spacing[textOffset] = element->letter_spacing();
            if(currentCharacter == ' ' && lastCharacter && lastCharacter != ' ')
                spacing[textOffset] += element->word_spacing();

            lastAngle = angle;
            lastCharacter = currentCharacter;
            ++textOffset;
            ++m_characterOffset;
        }

        // The letters of the next element can also be closer.
        auto isJoined = false;
        for(auto next = positionIndex + 1; next < m_textPositions.size() && textPosition.endOffset < wholeText.length(); ++next) {
            const auto& nextPosition = m_textPositions[next];
            if(!nextPosition.node->isTextNode() || nextPosition.startOffset == nextPosition.endOffset)
                continue;
            const auto nextElement = toSVGTextPositioningElement(nextPosition.node->parentElement());
            const auto it = m_characterPositions.find(nextPosition.startOffset);
            isJoined = !isSmallCapital && nextElement->font().face().get() == font.face().get() && nextElement->font().size() == font.size()
                && nextElement->fontWeight() == element->fontWeight() && nextElement->isItalic() == element->isItalic() && enclosingTextPath(nextElement) == textPath
                && (it == m_characterPositions.end() || (!it->second.x && !it->second.y));
            break;
        }

        recordTextFragment(startOffset, textOffset, isJoined);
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
        if(currentCharacter == '\t' || currentCharacter == '\n' || currentCharacter == '\r')
            currentCharacter = ' ';
        if(currentCharacter == ' ' && lastCharacter == ' ' && element->white_space() == WhiteSpace::Default)
            continue;
        const auto isWordStart = lastCharacter == ' ';
        lastCharacter = currentCharacter;
        const auto textTransform = element->textTransform();
        if(textTransform == TextTransform::Uppercase || (textTransform == TextTransform::Capitalize && isWordStart)) {
            if(currentCharacter == 0xDF) // the German one that is two letters
                m_text.push_back('S');
            currentCharacter = currentCharacter == 0xDF ? 'S' : changeCase(currentCharacter, true);
        } else if(textTransform == TextTransform::Lowercase) {
            currentCharacter = changeCase(currentCharacter, false);
        }

        m_text.push_back(currentCharacter);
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

    // The ones of the <textPath> itself are not used.
    const auto isPath = element->id() == ElementID::TextPath;
    const auto isOnPath = !isPath && enclosingTextPath(element);
    LengthContext lengthContext(element);
    std::optional<float> lastRotation;
    for(auto offset = position.startOffset; offset < position.endOffset; ++offset) {
        auto index = offset - position.startOffset;
        if(index >= xListSize && index >= yListSize && index >= dxListSize && index >= dyListSize && index >= rotateListSize)
            break;
        auto& characterPosition = m_characterPositions[offset];
        if((index < xListSize || index < yListSize) && !isPath)
            characterPosition.isOnPath = isOnPath;
        if(index < xListSize && !isPath)
            characterPosition.x = lengthContext.valueForLength(xList[index], LengthDirection::Horizontal);
        if(index < yListSize && !isPath)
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

static TextDecorationStyle parseTextDecorationStyle(std::string_view input)
{
    return input == "double" ? TextDecorationStyle::Double : input == "dotted" ? TextDecorationStyle::Dotted : input == "dashed" ? TextDecorationStyle::Dashed
        : input == "wavy" ? TextDecorationStyle::Wavy : TextDecorationStyle::Solid;
}

void SVGTextPositioningElement::layoutElement(const SVGLayoutState& state)
{
    m_font = state.font();
    m_font_weight = state.font_weight_number();
    m_italic = state.font_style() == FontStyle::Italic;
    m_fill = getPaintServer(state.fill(), state.fill_opacity());
    m_stroke = getPaintServer(state.stroke(), state.stroke_opacity());
    SVGGraphicsElement::layoutElement(state);

    LengthContext lengthContext(this);
    m_strokeData = getStrokeData(state);
    m_paint_order = state.paint_order();
    m_fontVariant = state.font_variant();
    m_fontFeatures = lunasvg::fontFeatures(m_fontVariant, state.font_kerning(), state.font_feature_settings());
    m_decorations.clear();
    if(state.text_decoration()) {
        for(auto current = &state; current; current = current->parent()) {
            if(current->own_text_decoration()) {
                // In the text of SVG the lines have the color of the letters.
                const auto element = current->element();
                auto style = TextDecorationStyle::Solid;
                auto thickness = m_font.size() / 10.f;
                for(auto id : {PropertyID::Text_Decoration, PropertyID::Text_Decoration_Style, PropertyID::Text_Decoration_Thickness}) {
                    for(auto word : splitCss(element->getAttribute(id))) {
                        Length length;
                        if(word == "solid" || parseTextDecorationStyle(word) != TextDecorationStyle::Solid)
                            style = parseTextDecorationStyle(word);
                        else if(length.parse(word, LengthNegativeMode::Forbid)) {
                            thickness = length.units() == LengthUnits::Percent ? length.value() * m_font.size() / 100.f : LengthContext(element).valueForLength(length, LengthDirection::Diagonal);
                        }
                    }
                }

                m_decorations.push_back({current->own_text_decoration(), style, thickness, getPaintServer(current->fill(), current->fill_opacity()), getPaintServer(current->stroke(), current->stroke_opacity()), getStrokeData(*current)});
            }
        }

        std::reverse(m_decorations.begin(), m_decorations.end());
    }

    const SVGElement* shadowed = this;
    while(shadowed && !shadowed->hasAttribute(PropertyID::Text_Shadow))
        shadowed = shadowed->parentElement();
    m_shadows.clear();
    if(shadowed)
        m_shadows = parseShadows(shadowed, PropertyID::Text_Shadow, state.color());
    m_text_transform = state.text_transform();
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

static const SVGElement* textOf(const SVGElement* element)
{
    while(element && element->id() != ElementID::Text)
        element = element->parentElement();
    return element;
}

Rect SVGTextPositioningElement::fillBoundingBox() const
{
    const auto text = textOf(this);
    return text ? text->fillBoundingBox() : Rect::Empty;
}

Rect SVGTextPositioningElement::strokeBoundingBox() const
{
    const auto text = textOf(this);
    return text ? text->strokeBoundingBox() : Rect::Empty;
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
        return length.value() * m_font.xHeight();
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

    renderFragments(newState, 0, m_fragments.size(), this);
    newState.endGroup(blendInfo);
}

void SVGTextElement::renderFragments(SVGRenderState& state, size_t begin, size_t end, const SVGElement* container) const
{
    // The element inside the container, if any, that has effects of its own.
    auto groupOf = [&](const SVGTextFragment& fragment) {
        const SVGElement* group = nullptr;
        for(const SVGElement* element = fragment.element; element && element != container; element = element->parentElement()) {
            if(element->clipper() || element->hasClipShape() || SVGBlendInfo(element).requiresCompositing(state.mode())) {
                group = element;
            }
        }

        return group;
    };

    for(auto index = begin; index < end;) {
        const auto group = groupOf(m_fragments[index]);
        if(group == nullptr) {
            renderFragment(state, index++);
            continue;
        }

        const auto first = index;
        while(index < end && groupOf(m_fragments[index]) == group)
            ++index;
        SVGBlendInfo blendInfo(group);
        SVGRenderState newState(group, state, Transform::Identity);
        newState.beginGroup(blendInfo);
        if(newState.mode() == SVGRenderMode::Clipping)
            newState->setColor(Color::White);
        renderFragments(newState, first, index, group);
        newState.endGroup(blendInfo);
    }
}

void SVGTextElement::renderFragment(SVGRenderState& state, size_t index) const
{
    const auto& fragment = m_fragments[index];
    if(fragment.element->isVisibilityHidden())
        return;
    const auto transform = state.currentTransform() * fragment.transform();
    const auto origin = Point(fragment.x, fragment.y);
    const auto& glyphs = fragment.glyphs;
    const auto& font = glyphs.font();
    if(state.mode() == SVGRenderMode::Clipping) {
        if(glyphs.hasColors())
            glyphs.drawColors(*state, nullptr, 1.f, Color::White, origin, transform);
        else
            glyphs.fill(*state, origin, transform);
        return;
    }

    const auto& fill = fragment.element->fill();
    const auto& stroke = fragment.element->stroke();
    const auto order = fragment.element->paint_order();
    const auto isVertical = fragment.element->isVerticalWritingMode();

    // The first one is above the rest.
    auto drawShadows = [&](const Rect& bounds, const Transform& shapeTransform, float opacity, const std::function<void(Canvas&, const Transform&, const Color*)>& draw) {
        const auto& shadows = fragment.element->shadows();
        for(auto shadow = shadows.rbegin(); shadow != shadows.rend(); ++shadow) {
            const auto shadowTransform = shapeTransform * Transform::translated(shadow->x, shadow->y);
            const auto color = shadow->color.colorWithAlpha(opacity);
            renderShadow(*shadow, bounds, *state, shadowTransform, [&](Canvas& canvas) {
                canvas.setColor(color);
                draw(canvas, shadowTransform, &color);
            });
        }
    };

    auto drawLines = [&](int line) {
        for(const auto& decoration : fragment.element->decorations()) {
            if(glyphs.isEmpty() || !(decoration.lines & line))
                continue;
            // Up to the next fragment, which can be separated by the letter spacing.
            auto width = fragment.advance + fragment.glyphs.trailingSpacing() * fragment.lengthScale;
            if(index + 1 < m_fragments.size()) {
                const auto& next = m_fragments[index + 1];
                const auto isSameLine = isVertical ? next.x + next.decorationOffset == fragment.x + fragment.decorationOffset || next.isUpright != fragment.isUpright : next.y == fragment.y;
                if(next.element == fragment.element && !next.startsNewTextChunk && isSameLine && next.start() > fragment.start() && fragment.angle == (isVertical && !fragment.isUpright ? 90.f : 0.f)) {
                    width = next.start() - fragment.start();
                }
            }

            // In a vertical text it goes beyond what hangs below the baseline of the letters lying down.
            const auto thickness = decoration.thickness;
            auto y = -font.ascent() / 3.f - thickness / 2.f;
            if(line == TextDecorationUnderline)
                y = isVertical ? -font.descent() : thickness / 2.f;
            else if(line == TextDecorationOverline)
                y = isVertical ? -font.ascent() : -font.ascent() - thickness;
            auto start = origin;
            auto lineTransform = state.currentTransform() * Transform::rotated(fragment.angle, fragment.x, fragment.y);
            if(fragment.isUpright) {
                start = Point(fragment.x + fragment.decorationOffset, fragment.y - fragment.startOffset);
                lineTransform = lineTransform * Transform::rotated(90.f, start.x, start.y);
            }

            const Rect rect(start.x, start.y + y, width, thickness);
            const auto skipsInk = line != TextDecorationLineThrough && !isVertical;
            auto draw = [&](Canvas& canvas, const Transform& transform, const StrokeData* outline) {
                paintDecoration(decoration.style, rect, line == TextDecorationOverline, skipsInk ? &glyphs : nullptr, origin, fragment.lengthScale, canvas, transform, [&](const Path& path, const StrokeData* stroke) {
                    if(stroke || outline)
                        canvas.strokePath(path, stroke ? *stroke : *outline, transform);
                    else {
                        canvas.fillPath(path, FillRule::NonZero, transform);
                    }
                });
            };

            for(auto phase : order) {
                const auto isFill = phase == PaintPhase::Fill;
                const auto& paint = isFill ? decoration.fill : decoration.stroke;
                if((!isFill && phase != PaintPhase::Stroke) || !paint.isRenderable())
                    continue;
                const auto outline = isFill ? nullptr : &decoration.strokeData;
                auto bounds = rect;
                bounds.inflate(thickness * 6.f + 4.f + (outline ? outline->lineWidth() * 2.f : 0.f));
                drawShadows(bounds, lineTransform, paint.opacity(), [&](Canvas& canvas, const Transform& transform, const Color*) { draw(canvas, transform, outline); });
                if(paint.applyPaint(state)) {
                    draw(*state, lineTransform, outline);
                }
            }
        }
    };

    drawLines(TextDecorationUnderline);
    drawLines(TextDecorationOverline);
    auto isFirst = true; // the shadow is that of the first one of the fill and the stroke
    for(auto phase : order) {
        const auto isFill = phase == PaintPhase::Fill;
        const auto& paint = isFill ? fill : stroke;
        if((!isFill && phase != PaintPhase::Stroke) || !paint.isRenderable())
            continue;
        const auto outline = isFill ? nullptr : &fragment.element->strokeData();
        auto draw = [&](Canvas& canvas, const Transform& glyphTransform, const Color* shadow) {
            if(glyphs.hasColors())
                glyphs.drawColors(canvas, outline, shadow ? shadow->alphaF() : paint.opacity(), shadow ? shadow->opaqueColor() : paint.color(), origin, glyphTransform);
            else if(outline)
                glyphs.stroke(canvas, *outline, origin, glyphTransform);
            else {
                glyphs.fill(canvas, origin, glyphTransform);
            }
        };

        Rect bounds(origin.x, origin.y - font.size(), fragment.width, font.size());
        bounds.inflate(font.size() + (outline ? outline->lineWidth() * 2.f : 0.f));
        if(std::exchange(isFirst, false))
            drawShadows(bounds, transform, paint.opacity(), draw);
        if(paint.applyPaint(state)) {
            draw(*state, transform, nullptr);
        }
    }

    drawLines(TextDecorationLineThrough);
}

Rect SVGTextElement::boundingBox(bool includeStroke) const
{
    auto boundingBox = Rect::Invalid;
    for(const auto& fragment : m_fragments) {
        const auto& font = fragment.glyphs.font();
        const auto& stroke = fragment.element->stroke();
        auto fragmentRect = Rect(fragment.x, fragment.y - font.ascent(), fragment.width, fragment.height);
        if(includeStroke && stroke.isRenderable())
            fragmentRect.inflate(fragment.element->strokeData().lineWidth() / 2.f);
        for(const auto& shadow : fragment.element->shadows()) {
            if(includeStroke) {
                fragmentRect.inflate(std::max(std::abs(shadow.x), std::abs(shadow.y)) + shadow.blur * 1.5f);
            }
        }

        boundingBox.unite(fragment.transform().mapRect(fragmentRect));
    }

    if(!boundingBox.isValid())
        boundingBox = Rect::Empty;
    return boundingBox;
}

} // namespace lunasvg
