# lunasvg-visor

A fork of **[LunaSVG](https://github.com/sammycage/lunasvg)** 3.5.0, by [Samuel Ugochukwu](https://github.com/sammycage),
with what an image viewer needs to open any SVG. It is the SVG engine of [Visor](https://github.com/CivisNacho/Visor-Imagen), an image viewer for Windows.

> [!NOTE]
> This is not the official project. For the original library go to
> [sammycage/lunasvg](https://github.com/sammycage/lunasvg), and please support its author there. Report here, not there,
> what fails in this fork.

## What it adds

- **Filters:** all the `<filter>` primitives and the CSS filter functions. They started from
  [pull request #263](https://github.com/sammycage/lunasvg/pull/263), by [Randalphwa](https://github.com/Randalphwa), with
  the pixel maths rewritten.
- **Text:** Arabic, Hebrew, Indic scripts and color emoji, with HarfBuzz and SheenBidi; embedded fonts, vertical text, text
  on a path, OpenType features, shadows and decorations.
- **Animations:** SMIL and CSS, also the ones that start with a click.
- **CSS:** `transform`, `mix-blend-mode`, `clip-path` shapes, gradient masks, variables, `calc()`, nesting, media queries,
  modern color functions, and light and dark colors.
- **Embedded HTML:** the paragraphs, lists, tables and simple boxes that Mermaid, draw.io and Figma write inside
  `<foreignObject>`. It is not an HTML engine: no forms, scrollbars, grid, floats, columns or MathML.
- **Others:** `<switch>`, entities, SVG inside SVG, `context-fill`, `vector-effect`, font and viewport units.
- **Untrusted files:** nothing outside the document is read, and work is bounded for hostile files.

Scripts and external files are not supported on purpose.

## Differences in use

- It needs [HarfBuzz](https://github.com/harfbuzz/harfbuzz) and [SheenBidi](https://github.com/Tehreer/SheenBidi).
- It uses the PlutoVG in `plutovg/`, which is modified: the official one is not enough.
- As in LunaSVG 3.5.0, documents have to be UTF-8 without a byte order mark. Visor converts the others, and unpacks
  `.svgz`, before it calls the library.
- Only CMake is supported; the Meson files were removed.
- It is only built and tested on Windows with Visual Studio 2022 or later. WOFF and WOFF2 fonts are unpacked by Windows, so
  elsewhere they are not used.

## Building

With [vcpkg](https://github.com/microsoft/vcpkg), which brings the two libraries:

```bash
cmake -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

## Usage

The API is that of [LunaSVG](https://github.com/sammycage/lunasvg#readme), plus some functions:

```cpp
#include <lunasvg.h>

using namespace lunasvg;

int main()
{
    auto document = Document::loadFromFile("drawing.svg");
    if(document == nullptr)
        return -1;
    if(document->isAnimated())
        document->setTime(1.5); // seconds
    document->renderToBitmap().writeToPng("drawing.png");
    return 0;
}
```

- `Document::loadFromData(data, length, isDark)` chooses between light and dark colors.
- `Document::isAnimated`, `setTime`, `click` and `forgetClicks` play the animations.
- `setImageLoader` lets the program decode the WebP and AVIF images inside a document.

## License

MIT, as the original: see [LICENSE](LICENSE). The authors and licenses of every part are in
[THIRD_PARTY.md](THIRD_PARTY.md).
