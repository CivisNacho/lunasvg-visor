#ifndef LUNASVG_TEXTSHAPING_H
#define LUNASVG_TEXTSHAPING_H

#include "graphics.h"

#include <string_view>

namespace lunasvg {

struct TextGlyph {
    uint32_t index;
    float x;
    float y;
};

// A feature of OpenType, such as the small capitals.
struct FontFeature {
    uint32_t tag;
    uint32_t value;
};

// The ones for some variants, which are flags, and for the list of font-feature-settings.
std::vector<FontFeature> fontFeatures(int variant, bool hasKerning, std::string_view settings);

// Whether a font has small capitals. Otherwise they are made with the ones it has.
bool hasSmallCapitals(const Font& font);

// What a font of the document says that it is, whatever its file says.
void describeFace(const FontFace& face, bool isBold, bool isItalic);

// Before a font of the document goes away.
void forgetFace(const FontFace& face);

char32_t changeCase(char32_t character, bool isUpper);

struct TextStyle {
    uint32_t script = 0;
    float weight = 400.f; // done by the outline, as isItalic, if it is not how the font is
    bool isItalic = false;
    bool isRightToLeft = false;
    bool isColor = false; // whether to use the colors of the font
    const std::vector<FontFeature>* features = nullptr;
};

struct ShapingFace;

// The glyphs of a piece of text with a single font, script and direction, from left to right.
class GlyphRun {
public:
    GlyphRun() = default;

    // The piece is part of a longer text, because the shape of a letter can depend on the ones around it, from contextOffset on.
    // The spacing has a value for every character of the whole text, and so do the advances, which are added to the first character of each letter.
    GlyphRun(std::u32string_view text, size_t contextOffset, size_t offset, size_t length, const Font& font, const TextStyle& style, const float* spacing, float* advances = nullptr);

    bool isEmpty() const { return m_glyphs.empty(); }
    float width() const { return m_width; } // without the spacing after the last character
    float trailingSpacing() const { return m_trailingSpacing; }
    const Font& font() const { return m_font; }

    void fill(Canvas& canvas, const Point& origin, const Transform& transform) const;
    void stroke(Canvas& canvas, const StrokeData& strokeData, const Point& origin, const Transform& transform) const;

    // Whether some glyphs have colors of their own, which are also the ones of the stroke. The others are filled or stroked with the current paint.
    bool hasColors() const { return m_hasColors; }
    void drawColors(Canvas& canvas, const StrokeData* strokeData, float opacity, const Color& foreground, const Point& origin, const Transform& transform) const;

    // The parts of a horizontal band that the letters cross, from left to right.
    std::vector<std::pair<float, float>> intercepts(const Point& origin, float top, float bottom) const;

private:
    Path path(const Point& origin) const;
    Font m_font;
    ShapingFace* m_face = nullptr;
    std::vector<TextGlyph> m_glyphs;
    float m_width = 0.f;
    float m_trailingSpacing = 0.f;
    bool m_hasColors = false;
};

// The font for the letter that starts at a character: the given one or, if it lacks something, another one of the system.
Font fontForText(const Font& font, float weight, bool isItalic, std::u32string_view text, size_t offset);

// The script of a character, or zero if it is used in several ones, as digits and punctuation are.
uint32_t scriptOfCharacter(char32_t character);

// Whether the letters of a script are joined, so they can not be spaced.
bool isCursiveScript(uint32_t script);

// The level of every character: the even ones go from left to right. It is empty if they all do.
std::vector<uint8_t> bidiLevels(std::u32string_view text, bool isRightToLeft);

// Whether a character is part of the same letter or symbol as the previous one, as accents are.
bool isClusterContinuation(std::u32string_view text, size_t offset);

// Whether the symbol that starts at a character is an emoji in colors, and not one drawn as the text.
bool isColorEmoji(std::u32string_view text, size_t offset);

} // namespace lunasvg

#endif // LUNASVG_TEXTSHAPING_H
