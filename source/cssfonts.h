#ifndef LUNASVG_CSSFONTS_H
#define LUNASVG_CSSFONTS_H

#include "graphics.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace lunasvg {

// The fonts that a document brings with it, in the rules @font-face of its styles.
class DocumentFonts {
public:
    DocumentFonts() = default;
    ~DocumentFonts();

    void add(const std::map<std::string, std::string>& descriptors);
    bool isEmpty() const { return m_faces.empty(); }

    // The most similar one of a family. With a character, only the ones that have it.
    FontFace findFace(std::string_view family, float weight, bool isItalic, char32_t character) const;

private:
    struct Face {
        std::string family;
        std::string source; // until it is needed
        float minWeight = 400.f;
        float maxWeight = 400.f;
        bool isItalic = false;
        bool isOwn = false; // and not one of the system
        std::vector<std::pair<uint32_t, uint32_t>> ranges; // of characters, or none if it is for all of them
        FontFace face;
    };

    void load(Face& face) const;
    mutable std::vector<Face> m_faces;
};

// Where the fonts of a text are looked for.
struct FontSource {
    std::string families;
    float weight = 400.f;
    bool isItalic = false;
    const DocumentFonts* fonts = nullptr;

    // The first one of the list or, with a character, the first one that has it.
    FontFace findFace(char32_t character = 0) const;
};

} // namespace lunasvg

#endif // LUNASVG_CSSFONTS_H
