# Dependencies

Every third-party library is vendored under `third_party/` at an exact revision and never fetched during configure or build. Vendored files are upstream's, unchanged except for a build file the engine adds beside some of them; the format, size and documentation checks skip them.

## Contents

- [Pins](#pins)
- [Moving a pin](#moving-a-pin)
- [Notes per library](#notes-per-library)

## Pins

| Library | Upstream | Revision | License | What is vendored |
|---|---|---|---|---|
| Kest | `Rawframe-Project/kest` | `44e3437426328417d2cfbd5ddec5eeed4ab8ad0f` | MIT; parts of its library under fdlibm's notice and musl's MIT | `include/`, `src/` except `main.c`, `lib/`, `LICENSE`, `LICENSES/` |
| Maul2D 1.15.0 | `Rawframe-Project/maul2d` release archive `maul2d-1.15.0.tar.gz`, SHA-256 `e002ef85c4f6bdeef891aacd30855cc137b4dfb6110ae8caed2d49e55b51772e` | `d483077bf813e7fdde3acaa22bb1c51cbd3dcdae` (`v1.15.0`) | MIT; parts under MIT of others and Zlib | `include/`, `src/`, `LICENSE`, `LICENSES/`; the build file is the engine's |
| Maul3D 1.16.0 | `Rawframe-Project/maul3d` release archive `maul3d-1.16.0.tar.gz`, SHA-256 `0f424a8c6a596b7117614aad708be710d0f0742605417d1677e7dc58cf2c7478` | `642e71b9d07330ce5a1695b130f101fe6c33ab17` (`v1.16.0`) | MIT; parts under MIT of others | `include/`, `src/`, `LICENSE`, `LICENSES/`; the build file is the engine's |
| Maul Unicode 1.3.9 | `Rawframe-Project/maul-unicode` release archive `maul-unicode-1.3.9.tar.gz`, SHA-256 `249dbb946560ad814c7137ce2e4a3cf7741f5dc1d46f149756aa230f8675369c` | `34b7d50374c06dc17630ccfd0f77b59a57c45d8e` (`v1.3.9`) | MIT; its Unicode tables Unicode-3.0; parts after ICU4C under Unicode-3.0 and the ICU License | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE`, `LICENSES/` |
| Maul Window 0.18.3 | `Rawframe-Project/maul-window` release archive `maul-window-0.18.3.tar.gz`, SHA-256 `34918383a195e43cc5e1c4dfaa6515d8b3037cffb3d4f00d39fd2dc6ff289484` | `95a405ea9a704658c3b105600679b6e47e287b8e` (`v0.18.3`) | MIT; parts under Apache-2.0, BSD-3-Clause, Zlib and the Wayland protocols' MIT | `include/`, `src/`, `cmake/`, `protocols/`, `java/`, `tools/gen_web_glue.py`, `CMakeLists.txt`, `LICENSE`, `LICENSES/` |
| Maul RHI 0.52.0 | `Rawframe-Project/maul-rhi` release archive `maul-rhi-0.52.0.tar.gz`, SHA-256 `932883a2cca5c5caa2f39b79d75d78cf1be05a7affbba511094e6595d3f9f71b` | `f2f6278cfb837565bcb00c54a0ef1cdff2d52cfe` (`v0.52.0`) | MIT; parts under BSD-3-Clause and MIT of others; Khronos headers Apache-2.0 or MIT; DirectX headers MIT | `include/`, `src/`, `khronos/`, `directx/`, `cmake/`, the container, MSL and DXIL tools with the pass they share (`tools/spirv_loads.py`) and the two that keep a shader's names apart from the native languages' (`tools/shader_names.py`, `tools/shader_words.py`), the checks of what a shader samples together (`tools/shader_pairs.py`), of the stages that use a binding (`tools/shader_stages.py`) and of what a shader asks of a device (`tools/shader_capabilities.py`), the toolchain pins they read (`tools/shader_tools.py`) and the fetcher of the pinned tools (`tools/fetch_shader_tools.py`), `contract/mrhi.json`, `tools/gen_web_glue.py`, `CMakeLists.txt`, `LICENSE`, `LICENSES/` |
| Maul UI 1.4.0 | `Rawframe-Project/maul-ui` release archive `maul-ui-1.4.0.tar.gz`, SHA-256 `4affa5ed7614b0498f87c493e556b5c353443506029052698bd1260ebe83faa3` | `c3a0a70878dbc36e9b50507bff7291bfd9589f93` (`v1.4.0`) | MIT | `include/`, `src/`, `cmake/`, `java/`, `tools/gen_web_glue.py`, `CMakeLists.txt`, `LICENSE`, `docs/user/licenses.md` |
| Maul Tween 1.4.0 | `Rawframe-Project/maul-tween` release archive `maul-tween-1.4.0.tar.gz`, SHA-256 `f729c3cd9d227d19c2e66c029e48d3fafee2191fe499aeffe327111af31a8dc3` | `64adf517d6b87818fa347f59bbce7e590686b68b` (`v1.4.0`) | MIT; parts under MIT, BSD-2-Clause, Apache-2.0, ISC, the W3C license and fdlibm's notice of others | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE`, `LICENSES/` |
| Maul Nav 1.8.1 | `Rawframe-Project/maul-nav` release archive `maul-nav-1.8.1.tar.gz`, SHA-256 `9fba617c2661950a11d1f479c3998707601be90fd7a3232068480b5d1f35f156` | `c990e96321d4855c36d7c3e1e974888de04599ab` (`v1.8.1`) | MIT; parts under Apache-2.0 and Zlib | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE`, `LICENSES/` |
| Maul Audio 0.11.0 | `Rawframe-Project/maul-audio` release archive `maul-audio-0.11.0.tar.gz`, SHA-256 `d0e04df19a4fd5269877260d49df2de90315ecfe587a22e533d402fabe5bad4b` | `7462a86568201b7f1bf0b03c916bbee948448cdd` (`v0.11.0`) | MIT; parts under Apache-2.0, BSD-3-Clause, ISC, MIT of others, the Cephes notice and fdlibm's; the HRTF set Apache-2.0 | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE`, `LICENSES/`, and of `data/hrtf/` the SADIE II KU100 set at 48 kHz (`sadie2-ku100-48k.maudhrtf`), its notice and the Apache-2.0 license |
| Maul VFX 0.27.0 | `Rawframe-Project/maul-vfx` release archive `maul-vfx-0.27.0.tar.gz`, SHA-256 `818afa579f0e4ed8ef7b1833b0adfc925e8f9e39e4300aeec16e7836c625c85b` | `29d5031873aeba95180296891b53666ba30ecf68` (`v0.27.0`) | MIT | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE`; not its GPU part |
| FreeType 2.14.3 | release archive, SHA-256 `36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f` | 2.14.3 | FreeType License | the modules Maul UI builds, `LICENSE.TXT`, `docs/FTL.TXT` |
| HarfBuzz 14.5.1 | release archive, SHA-256 `7e2fa4e8c7c98e8d8140671f5772542afaaa6acccfbd746506886b6d85f7f8d6` | 14.5.1 | MIT | `src/` without build files, scripts and generators, `COPYING` |
| OpenType Sanitizer 9.3.0 | release archive, SHA-256 `23814f8e90ee77379f54e86a012c09bba2d133940e5257546b29cf087a73beec` | 9.3.0 | BSD-3-Clause | `include/`, `src/` without Graphite's tables, `LICENSE`, `README.md`; the build file and `rawframe/` are the engine's |
| miniaudio 0.11.25 | `mackron/miniaudio` | `9634bedb5b5a2ca38c1ee7108a9358a4e233f14d` | public domain or MIT-0 | `miniaudio.h`, `miniaudio.c`, `LICENSE`, `extras/stb_vorbis.c` with two [engine changes](#engine-changes-to-vendored-code) |
| MsQuic 2.6.1 | `microsoft/msquic` | `a01333cf7c2659cce0ff03ef3f21e1ff15bb5b83` | MIT | build files, `src/` without tests, tools or PGO data, notices; with `tools/msquic.patch` |
| XDP for Windows | `microsoft/xdp-for-windows` | `d372b52577a724e04fa4c06acb90bbfa4719fc25`, MsQuic's pin | MIT | `published/external`, `LICENSE` |
| OpenSSL 3.5 | `openssl/openssl` | `453eaaa9e6bb1304730abacfbb73d51868cb6ab9` | Apache-2.0 | all but tests, demos, sample keys and documentation |
| Opus 1.5.2 | `xiph/opus` | `ddbe48383984d56acd9e1ab6a090c54ca6b735a6` | BSD-3-Clause | `include/`, `src/`, `celt/`, `silk/`, the source lists, `COPYING` |
| Zstandard 1.5.7 | `facebook/zstd` | `f8745da6ff1ad1e7bab384bd1f9d742439278e99` | BSD-3-Clause | `lib/common`, `lib/compress`, `lib/decompress`, the two headers, `LICENSE` |
| Wuffs 0.4.0-alpha.10 | `google/wuffs-mirror-release-c` | `7411f488fe2e2c205c3d3b3d28638b7356522930` | Apache-2.0 | `release/c/wuffs-v0.4.c` with one [engine change](#engine-changes-to-vendored-code), the licenses; `wuffs.cpp` is the engine's |
| bc7enc_rdo | `richgel999/bc7enc_rdo` | `b9438627eef73a1157e84201b6fa6eb2ffd6d9f0` | MIT | the encoder and decoder, `LICENSE` |
| astc-encoder 5.7.1 | `ARM-software/astc-encoder` | `0affb51aaf0e0de3a8b038fa32487d59754a1eed` (`5.7.1`) | Apache-2.0 | the library's `Source/astcenc*.cpp` and `.h`, `LICENSE.txt` |
| etcpak 2.1 | `wolfpld/etcpak` | `7f15da4739cc5f8562311bdbb800436986d268ca` (`2.1`) | BSD-3-Clause; `bcdec.h` MIT or Unlicense | ETC2 and EAC compression (`ProcessRGB`, `Tables`, `Dither` and the headers they include), the decoder (`Decode`, `bcdec`), `LICENSE.txt` |
| meshoptimizer 1.3 | `zeux/meshoptimizer` | `9e1f07b159d3cb777f1c67ed31fc11fd117986f4` (`v1.3`) | MIT | the simplifier, the allocator, the header, `LICENSE.md` |
| cgltf 1.15 | `jkuhlmann/cgltf` | `360db1a95480fe102ae9c69b27c5d101167ff5ba` | MIT | `cgltf.h`, `LICENSE`; `cgltf.c` and `rawframe_gltf_checks.c` and `.h` are the engine's |
| CLDR 48.1.0 (JSON) | `unicode-org/cldr-json` | `d2988851207ba643d9ccc4c2e895e5ca1f4fbaf3` | Unicode-3.0 | the core supplements the localization tables are made from, every modern-coverage locale's `numbers.json`, `LICENSE` |
| OpenXR SDK 1.1.63 | `KhronosGroup/OpenXR-SDK` | `f2448a8797c85814aa892efc1ab8707900fbcc78` | Apache-2.0 | the loader, its headers and jsoncpp, the licenses |
| wasi-libc 0.0~git20230113.4362b18-3 | `WebAssembly/wasi-libc`, as Ubuntu packages it | `4362b18` | MIT, BSD-2-Clause, CC0-1.0 and others | its notice, `COPYRIGHT`, alone: the web client links the package's library |
| IBM Plex Sans 3.005 and Mono 2.3 | `IBM/plex` | as named | OFL-1.1 | in `modules/studio/fonts`: Studio's three fonts and `IBMPlex-LICENSE.txt` |
| Shader tools | `microsoft/DirectXShaderCompiler`, `KhronosGroup/SPIRV-Cross`, `KhronosGroup/SPIRV-Tools` | the [toolchain's pins](development.md) | NCSA with parts under others; Apache-2.0 | `shader-tools/`: their license texts alone, for Studio's package |
| Rawframe Engine | this repository | | [its own](../../LICENSE) | nothing: what its own code follows of others is in `cmake/licenses/engine/` |

`cmake/licenses.cmake` names each library's license texts, and lays beside every program those of what it links. The configure stops at a folder here without one, at a library it does not find in this table, and at a vendored library linked without a notice: a new pin is not done before it has its line there. What a library holds of other authors is in its own `LICENSES/`, or in `cmake/licenses/<library>/` until it brings one: no check finds a part that nobody named, so look through the new files for copyright lines of others as you move a pin.

## Moving a pin

Each library has an update script that replaces its folder from a checkout or archive. After it runs: build, run `tools/check.sh full`, update the table above, and commit both in one pull request with the `deps` scope.

| Library | Command |
|---|---|
| Kest | `tools/update_kest.sh <checkout> <revision>` |
| A Maul library | `tools/update_maul.sh <library> <release archive>`, with its `SHA256SUMS` beside it, or `tools/update_maul.sh <library> <checkout> <revision>` for one without a release; `<library>` is `maul2d`, `maul3d`, `maul-unicode`, `maul-window`, `maul-rhi`, `maul-ui`, `maul-tween`, `maul-nav`, `maul-audio` or `maul-vfx` |
| MsQuic and OpenSSL | `tools/update_quic.sh <msquic revision> <openssl revision>`, then the two revisions in `third_party/quic.cmake` |
| astc-encoder, cgltf, etcpak, meshoptimizer, miniaudio, Opus, Wuffs, Zstandard | `tools/update_astcenc.sh`, `update_cgltf.sh`, `update_etcpak.sh`, `update_meshoptimizer.sh`, `update_miniaudio.sh`, `update_opus.sh`, `update_wuffs.sh`, `update_zstd.sh` with `<checkout> <revision>` |
| FreeType and HarfBuzz | `tools/update_text_deps.sh`, checked against the SHA-256 Maul UI's `cmake/TextDependencies.cmake` pins |
| OpenType Sanitizer | `tools/update_ots.sh`, from its release archive checked by SHA-256 |
| CLDR | `tools/update_cldr.sh <cldr-json commit>`, then `tools/generate_cldr.py` |

A Maul library that publishes a release is taken from its release archive, which `tools/update_maul.sh` checks against the release's `SHA256SUMS` before it extracts anything, and its archive digest goes in the table.

## Engine changes to vendored code

Vendored code is upstream's, with these changes only. Each is a patch in `tools/patches/<library>/` that the library's update script applies after it extracts a revision, so a move carries it or stops where it no longer applies; a change upstream has taken is deleted with the move. In the source, each starts with a comment `Rawframe engine change:` that says why. MsQuic's lies in `tools/msquic.patch` and its comments say `Changed by Rawframe`, until MsQuic moves: its content names the built library, so to change it is to build MsQuic and OpenSSL anew on every machine.

| Library | Patch | Why |
|---|---|---|
| miniaudio | `stb_vorbis-codeword-mask.patch` | stb_vorbis's linear search of a small codebook masks the bits it holds with `(1 << length) - 1` as `int`. A codeword may be 31 bits long (stb_vorbis refuses 32), and at 31 the mask overflows; it is worked unsigned. |
| miniaudio | `stb_vorbis-list-count.patch` | stb_vorbis multiplies a list codebook's (lookup type 2) entries by its dimensions as `int`. Within the import budget, the product can pass what an `int` holds, which is undefined; such a codebook is refused before the product is taken. |
| MsQuic | `tools/msquic.patch` | A listener binds to every network of the machine and compares the address afterwards, also one on 127.x or ::1. So other machines' packets reached the parser of a game played alone, and Windows asked at its first start whether to let it be reached. On a loopback address it now binds to that address alone, and a server on another address of the same port has a socket of its own. Upstream has no setting for it (2.6.5). |
| Wuffs | `bmp-rle-empty-row.patch` | Wuffs's BMP decoder clears the rest of a row past the image when an RLE8 or RLE4 image ends its last row and then the bitmap, as encoders commonly write it. Past the image the row is an empty slice with a null pointer, and clearing it calls `memset(NULL, 0, 0)`, which is undefined; an empty destination is now left alone. Upstream's main branch had the same code when the patch was written, so a move checks whether it is fixed there before dropping the patch. |

## Notes per library

- **Maul RHI** cooks the engine's shader containers: a move that changes its tools or the container's format runs `tools/gen_shaders.py` with the shader toolchain and commits the containers and their stamps; `tools/gen_shaders.py --check` says whether it is needed, and one of the driver alone needs none ([development.md](development.md#generated-files)).
- **Maul2D and Maul3D** keep the engine's own `CMakeLists.txt` beside their sources; bring its source list in line with upstream's when it changes. The other Maul libraries build with their own CMake, configured by `third_party/maul_*.cmake`.
- **Maul UI, Maul Window, Maul Unicode and Maul Tween** move together: Maul UI and Maul Window both build against the vendored Maul Unicode (`third_party/maul_ui.cmake`, included first, configures it with its HarfBuzz functions), and Maul UI builds the vendored Maul Tween into its core. Each names the release of the others it was built against: Maul Window its Maul Unicode, Maul UI its Maul Window, Maul Unicode, Maul Tween and Maul RHI. Maul Tween may be a later release of the same major version than the one Maul UI names: `third_party/maul_ui.cmake` points at ours, whatever Maul UI asks for, and Maul UI builds it with its own sources, so the headers are always those of the code. Maul Window may go ahead of the one it names, up to 0.18: only Maul UI's Window glue uses it there, which the engine never builds. Maul RHI goes ahead too, as the scene needs it: only Maul UI's renderer uses it, and the engine draws the UI with its own (`render_canvas_gpu`). Maul Unicode may be a later release of the same major version: from 1.0.0 it makes no breaking release within a major version, and its CMake package takes a request for any earlier release of it. No check in the engine's build stops that. `third_party/maul_ui.cmake` points FetchContent's `maul-unicode` at `third_party/maul-unicode`, which Maul UI's text component and Maul Window both take whatever tag they declare. The check that refuses a Maul Unicode differing from Maul Window's, in Maul UI's `cmake/Window.cmake`, belongs to Maul UI's Window glue, which only `MAUL_UI_WINDOW` builds, off by default and never turned on here, since the engine drives Maul Window itself. A later Maul Unicode is still built and checked with the others, which then run on it inside the engine. A move of any of them is built and checked with the others. Maul snapshots and journals refuse another build, so both sides of anything that exchanges them need the same pins.
- **MsQuic and OpenSSL** move together: the OpenSSL revision is the one MsQuic pins as its submodule. Configure builds both once per machine with `tools/build_quic.sh` into `~/.cache/rawframe` (or `$RAWFRAME_DEPENDENCY_CACHE`), and again only when the revisions, `tools/msquic.patch`, the script or the compiler change. For the web build, OpenSSL's libcrypto alone is built for wasm32-wasi by `tools/build_openssl_wasm.sh`.
- **Zstandard** is part of the packing format: a new revision may change compressed bytes, so moving it is a new packer generation, never a silent change. Runtimes link the decoder only.
- **cgltf, meshoptimizer, miniaudio's decoders, stb_vorbis and the Opus encoder** are import tooling: they are linked into the cook, never into a runtime. The runtime builds only Maul Audio's device layer and the Opus decoder.
- **OpenType Sanitizer** rebuilds every font the cook takes. WOFF and WOFF 2.0 are refused before it.
- **CLDR** is data: `tools/generate_cldr.py` turns it into `modules/localization/src/generated/`, and no CLDR file is read at run time.
