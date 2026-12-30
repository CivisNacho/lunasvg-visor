#ifndef LUNASVG_CSSPARSER_H
#define LUNASVG_CSSPARSER_H

#include "svganimation.h"
#include "svgelement.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lunasvg {

struct CssStyleSheet;

// What the conditions of @media are checked with.
struct CssMedia {
    float width = 300.f;
    float height = 150.f;
    bool isDark = false;
};

class CssParser {
public:
    explicit CssParser(const CssMedia& media);
    ~CssParser();

    void parse(std::string_view input);

    // Sets the styles of the rules in an element and in the ones inside it, and makes the ones of ::before and ::after.
    void apply(SVGElement* root) const;

    // The descriptors of each @font-face, by name.
    const std::vector<std::map<std::string, std::string>>& fontFaces() const;
    std::map<std::string, std::vector<KeyframeRule>>& keyframes();

private:
    std::unique_ptr<CssStyleSheet> m_sheet;
};

std::vector<SVGElement*> querySelectors(SVGElement* root, std::string_view input);

void parseInlineStyle(std::string_view input, SVGElement* element, int baseSpecificity = 0x100);
void removeStyleComments(std::string& value);

} // namespace lunasvg

#endif // LUNASVG_CSSPARSER_H
