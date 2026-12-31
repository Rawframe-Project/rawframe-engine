# Licenses

Maul UI is under the MIT license ([LICENSE](../../LICENSE)). Some of its files follow other projects' code and stay under those projects' licenses too; their texts are in [LICENSES/](../../LICENSES).

## What a program ships

A program that contains Maul UI carries `LICENSE` and the texts in `LICENSES/`, whichever parts it builds. An installed package has them in `share/licenses/maul-ui/`, and in a folder of its own there the license of each library built into it.

| From | What | License |
|---|---|---|
| [Android](https://source.android.com) | Directional focus, scrolling before it, and moving through text with TalkBack | Apache License 2.0 |
| [puff](https://github.com/madler/zlib/tree/master/contrib/puff) | Reading compressed images in fonts | zlib |
| [msdfgen](https://github.com/Chlumsky/msdfgen) | Multi-channel distance fields | MIT |
| [AccessKit](https://github.com/AccessKit/accesskit), derived from [Chromium](https://www.chromium.org) | Accessibility roles and their platforms' equivalents, what screen readers are shown, and the macOS adapter's notifications | MIT, and BSD 3-Clause |
| [Flutter](https://github.com/flutter/flutter) | VoiceOver's traits on iOS, and announcements on the web | BSD 3-Clause |
| [Oklab](https://bottosson.github.io/posts/oklab/) | Color conversion | MIT |
| [Yoga](https://github.com/facebook/yoga) | A rule of the layout cache | MIT |
| [fdlibm](https://www.netlib.org/fdlibm/) | Constants of the library's math | Sun's notice |
| [Inigo Quilez](https://iquilezles.org/articles/distfunctions2d/) | A rounded box, in the reference renderer only | MIT |
| [Evan Wallace](https://madebyevan.com/shaders/fast-rounded-rectangle-shadows/) | Shadows, in the reference renderer only | CC0 1.0 |

[Where the code comes from](../internals/overview.md#where-the-code-comes-from) names the files.

The library always contains [Maul Tween](https://github.com/Rawframe-Project/maul-tween) 1.4.0, fetched at its release tag ([Tween.cmake](../../cmake/Tween.cmake)). It is under the MIT license, and parts of it follow other projects' code, such as Robert Penner's easing equations; an installed package has their texts in `maul-tween/`.

With the text component (`MAUL_UI_TEXT`, on by default), the library contains two outside libraries, built from their release archives, each checked by its SHA-256 at configure time ([TextDependencies.cmake](../../cmake/TextDependencies.cmake)), and Maul Unicode. None is kept in this repository.

| Library | Version | License |
|---|---|---|
| [FreeType](https://freetype.org) | 2.15.0 | FreeType License (BSD-style, with credit), or GPL 2 |
| [HarfBuzz](https://harfbuzz.github.io) | 15.2.0 | MIT ("Old MIT") |
| [Maul Unicode](https://github.com/Rawframe-Project/maul-unicode) | 1.3.9 | MIT, and Unicode License v3 with ICU's license for its data and the code that follows ICU |

A program that ships Maul UI with text carries their license texts (`freetype/`, `harfbuzz/` and `maul-unicode/` in the installed folder) and FreeType's credit, for example in its about box or its notices:

> Portions of this software are copyright © The FreeType Project (https://freetype.org). All rights reserved.

With the text component off, the library contains none of these three. The library contains no font: fonts are the program's, under their own licenses.

The reference renderer links [Maul RHI](https://github.com/Rawframe-Project/maul-rhi) 0.52.1, under the MIT license, and the window glue [Maul Window](https://github.com/Rawframe-Project/maul-window) 0.18.5, under it too. Maul RHI's allocator of GPU memory follows Matt Conte's TLSF, so a program with the renderer also carries the BSD 3-Clause text in [Maul RHI's LICENSES/](https://github.com/Rawframe-Project/maul-rhi/blob/v0.52.1/LICENSES/BSD-3-Clause-tlsf.txt).

Maul Window follows other projects' code too, so a program with the glue also carries these texts of [Maul Window's LICENSES/](https://github.com/Rawframe-Project/maul-window/tree/v0.18.5/LICENSES):

- `Zlib-SDL.txt` on every platform but the web;
- `Apache-2.0-android.txt` and `BSD-3-Clause-chromium.txt` on Android;
- `Wayland-protocols.txt` on Linux with the Wayland backend.

## What the repository holds

- The test fonts in [test/fonts](../../test/fonts) are listed with their sources and licenses in [Test fonts](../operations/test-fonts.md). Liberation Sans is under the SIL Open Font License 1.1, Ahem is in the public domain, and the fonts made by the scripts beside them are MIT. The samples embed Liberation Sans in their programs.
- The layout fixtures in `test/layout/` hold rectangles measured in Chrome, data under this repository's license.
