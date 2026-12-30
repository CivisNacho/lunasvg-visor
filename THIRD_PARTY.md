# Credits and third-party code

This repository is a modified copy of [LunaSVG](https://github.com/sammycage/lunasvg) 3.5.0. It is not the official
project and its author does not endorse it. The history keeps the original commits with their authors.

## Included in this repository

| Part | Where | Author | License |
| --- | --- | --- | --- |
| [LunaSVG](https://github.com/sammycage/lunasvg) 3.5.0 | everything not listed below | Copyright (c) 2020-2025 Samuel Ugochukwu | MIT, see [LICENSE](LICENSE) |
| [PlutoVG](https://github.com/sammycage/plutovg) 1.3.3, modified | `plutovg/` | Copyright (c) 2020-2026 Samuel Ugochukwu | MIT, see [plutovg/LICENSE](plutovg/LICENSE) |
| Rasterizer, stroker and maths of [FreeType](https://freetype.org), as modified by PlutoVG | `plutovg/source/plutovg-ft-*` | David Turner, Robert Wilhelm and Werner Lemberg | FreeType License, see [FTL.TXT](plutovg/source/FTL.TXT) |
| [stb](https://github.com/nothings/stb) `stb_image`, `stb_image_write` and `stb_truetype` | `plutovg/source/plutovg-stb-*` | Sean Barrett and contributors | MIT or public domain, at the end of each file |
| [Filters, pull request #263 of LunaSVG](https://github.com/sammycage/lunasvg/pull/263) | starting point of `source/svgfilterelement.*` and of its properties | [Randalphwa](https://github.com/Randalphwa) | MIT, as LunaSVG |
| `feTurbulence`, derived from the reference code of the specification | `Turbulence` in `source/svgfilterelement.cpp` | W3C | W3C Software and Document License, below |
| Changes of this fork | the commits after those of Randalphwa | Copyright (c) 2026 [CivisNacho](https://github.com/CivisNacho) | MIT, see [LICENSE](LICENSE) |

Portions of this software are copyright (c) 1996-2020 The FreeType Project (www.freetype.org). All rights reserved.

This software includes material derived from
[Filter Effects Module Level 1](https://www.w3.org/TR/filter-effects-1/) and
[Scalable Vector Graphics (SVG) 1.1](https://www.w3.org/TR/SVG11/filters.html#feTurbulenceElement).
Copyright (c) W3C(R) (MIT, ERCIM, Keio, Beihang). It has been rewritten in C++ for this library. License:
<https://www.w3.org/copyright/software-license-2023/>.

## Not included, but needed to build it

| Library | Used for | License |
| --- | --- | --- |
| [HarfBuzz](https://github.com/harfbuzz/harfbuzz) | shaping of text and color glyphs | Old MIT |
| [SheenBidi](https://github.com/Tehreer/SheenBidi) | bidirectional text | Apache 2.0 |

A program that uses this library has to include their notices too.
