# Dependencies

Every third-party library is vendored under `third_party/` at an exact revision and never fetched during configure or build. Vendored files are upstream's, unchanged except for a build file the engine adds beside some of them; the format, size and documentation checks skip them.

## Contents

- [Pins](#pins)
- [Moving a pin](#moving-a-pin)
- [Notes per library](#notes-per-library)

## Pins

| Library | Upstream | Revision | License | What is vendored |
|---|---|---|---|---|
| Kest | `Rawframe-Project/kest` | `4e751a1be887c3e9556ba4f1604626f18a8cf000` | MIT | `include/`, `src/` except `main.c`, `lib/`, `LICENSE` |
| Maul2D 1.4.0 | `Rawframe-Project/maul2d` release archive `maul2d-1.4.0.tar.gz`, SHA-256 `c0a98c4896563e296949db125f26cbb976169d32857e94b1886f33d1470e3f93` | `8115d5a257b198c61fb1a983f021f27f3b0a7f36` (`v1.4.0`) | MIT | `include/`, `src/`, `LICENSE`; the build file is the engine's |
| Maul3D 1.4.1 | `Rawframe-Project/maul3d` release archive `maul3d-1.4.1.tar.gz`, SHA-256 `6b5dce2bd87f3f2b4fcb48c456a11eefc773117a5badee420f824d174652447e` | `f5a817a24bb406e0d625dd0b3226d2a4f86efd1b` (`v1.4.1`) | MIT | `include/`, `src/`, `LICENSE`; the build file is the engine's |
| Maul Unicode 1.3.1 | `Rawframe-Project/maul-unicode` release archive `maul-unicode-1.3.1.tar.gz`, SHA-256 `35c6df8785605adbccacbc88609b5dd93f440e721721736375db18ba2e4f2c8d` | `a02f6d8cabff6f8979de3cec4e4ab99553f2f885` (`v1.3.1`) | MIT; its Unicode tables Unicode-3.0 | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE` |
| Maul Window 0.12.0 | `Rawframe-Project/maul-window` release archive `maul-window-0.12.0.tar.gz`, SHA-256 `389b522f338f9584c2d96e682ef60a0c0dd31a5939ef2770b52d7df2247e1764` | `f904519e6c8f86071862080bdbca6f14065f7ea1` (`v0.12.0`) | MIT | `include/`, `src/`, `cmake/`, `protocols/`, `java/`, `tools/gen_web_glue.py`, `CMakeLists.txt`, `LICENSE` |
| Maul RHI 0.15.0 | `Rawframe-Project/maul-rhi` release archive `maul-rhi-0.15.0.tar.gz`, SHA-256 `ef0e1ec5214cdfbdaa2bc3b31c1f5558cbfbfef07889192eda79f456bbb729fa` | `57f11cf50da9380dfa6af75eb49ff6612e7d3387` (`v0.15.0`) | MIT; Khronos headers Apache-2.0 or MIT; DirectX headers MIT | `include/`, `src/`, `khronos/`, `directx/`, `cmake/`, the container, MSL and DXIL tools, `contract/mrhi.json`, `tools/gen_web_glue.py`, `CMakeLists.txt`, `LICENSE` |
| Maul UI 1.3.3 | `Rawframe-Project/maul-ui` release archive `maul-ui-1.3.3.tar.gz`, SHA-256 `ba431b0f5b48dac01db208580a832ea44cb0792b4a9641186805630c2033d62f` | `713c044bf1a45fe0f537ae8ef0adba71abcff17c` (`v1.3.3`) | MIT | `include/`, `src/`, `cmake/`, `java/`, `tools/gen_web_glue.py`, `CMakeLists.txt`, `LICENSE`, `docs/user/licenses.md` |
| Maul Tween 1.0.0 | `Rawframe-Project/maul-tween` release archive `maul-tween-1.0.0.tar.gz`, SHA-256 `8c3776f79cf482adc98a9b220e5405d6c5dde0e48342c9ab06d89f74d72e10f4` | `990fc0ef60ffb672b968043125f7fcb23a8388fa` (`v1.0.0`) | MIT | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE` |
| Maul Nav 1.2.0 | `Rawframe-Project/maul-nav` release archive `maul-nav-1.2.0.tar.gz`, SHA-256 `11ea9be1f7773ba892da9a4c607f90b9e9052fa7c22fb319e9a0750e5b508ec3` | `13c05ac0f2f2a14a771bfd34921e72b8561335af` (`v1.2.0`) | MIT | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE` |
| Maul Audio 0.4.0 | `Rawframe-Project/maul-audio` release archive `maul-audio-0.4.0.tar.gz`, SHA-256 `572bf30ba89f56b6a32452585bf46265ece3a1ec285b5233c04cff110ff4926d` | `fbad1b28250657a2b5704830454c8bc097dbb590` (`v0.4.0`) | MIT | `include/`, `src/`, `cmake/`, `CMakeLists.txt`, `LICENSE` |
| FreeType 2.14.3 | release archive, SHA-256 `36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f` | 2.14.3 | FreeType License | the modules Maul UI builds, `LICENSE.TXT`, `docs/FTL.TXT` |
| HarfBuzz 14.5.1 | release archive, SHA-256 `7e2fa4e8c7c98e8d8140671f5772542afaaa6acccfbd746506886b6d85f7f8d6` | 14.5.1 | MIT | `src/` without build files, scripts and generators, `COPYING` |
| OpenType Sanitizer 9.3.0 | release archive, SHA-256 `23814f8e90ee77379f54e86a012c09bba2d133940e5257546b29cf087a73beec` | 9.3.0 | BSD-3-Clause | `include/`, `src/` without Graphite's tables, `LICENSE`, `README.md`; the build file and `rawframe/` are the engine's |
| miniaudio 0.11.25 | `mackron/miniaudio` | `9634bedb5b5a2ca38c1ee7108a9358a4e233f14d` | public domain or MIT-0 | `miniaudio.h`, `miniaudio.c`, `LICENSE`, `extras/stb_vorbis.c` with two [engine changes](#engine-changes-to-vendored-code) |
| MsQuic 2.6.1 | `microsoft/msquic` | `a01333cf7c2659cce0ff03ef3f21e1ff15bb5b83` | MIT | build files, `src/` without tests, tools or PGO data, notices |
| XDP for Windows | `microsoft/xdp-for-windows` | `d372b52577a724e04fa4c06acb90bbfa4719fc25`, MsQuic's pin | MIT | `published/external`, `LICENSE` |
| OpenSSL 3.5 | `openssl/openssl` | `453eaaa9e6bb1304730abacfbb73d51868cb6ab9` | Apache-2.0 | all but tests, demos, sample keys and documentation |
| Opus 1.5.2 | `xiph/opus` | `ddbe48383984d56acd9e1ab6a090c54ca6b735a6` | BSD-3-Clause | `include/`, `src/`, `celt/`, `silk/`, the source lists, `COPYING` |
| Zstandard 1.5.7 | `facebook/zstd` | `f8745da6ff1ad1e7bab384bd1f9d742439278e99` | BSD-3-Clause | `lib/common`, `lib/compress`, `lib/decompress`, the two headers, `LICENSE` |
| Wuffs 0.4.0-alpha.10 | `google/wuffs-mirror-release-c` | `7411f488fe2e2c205c3d3b3d28638b7356522930` | Apache-2.0 | `release/c/wuffs-v0.4.c` with one [engine change](#engine-changes-to-vendored-code), the licenses; `wuffs.cpp` is the engine's |
| bc7enc_rdo | `richgel999/bc7enc_rdo` | `b9438627eef73a1157e84201b6fa6eb2ffd6d9f0` | MIT | the encoder and decoder, `LICENSE` |
| astc-encoder 5.7.1 | `ARM-software/astc-encoder` | `0affb51aaf0e0de3a8b038fa32487d59754a1eed` (`5.7.1`) | Apache-2.0 | the library's `Source/astcenc*.cpp` and `.h`, `LICENSE.txt` |
| etcpak 2.1 | `wolfpld/etcpak` | `7f15da4739cc5f8562311bdbb800436986d268ca` (`2.1`) | BSD-3-Clause; `bcdec.h` MIT or Unlicense | ETC2 and EAC compression (`ProcessRGB`, `Tables`, `Dither` and the headers they include), the decoder (`Decode`, `bcdec`), `LICENSE.txt` |
| cgltf 1.15 | `jkuhlmann/cgltf` | `360db1a95480fe102ae9c69b27c5d101167ff5ba` | MIT | `cgltf.h`, `LICENSE`; `cgltf.c` and `rawframe_gltf_checks.c` and `.h` are the engine's |
| CLDR 48.1.0 (JSON) | `unicode-org/cldr-json` | `d2988851207ba643d9ccc4c2e895e5ca1f4fbaf3` | Unicode-3.0 | the core supplements the localization tables are made from, every modern-coverage locale's `numbers.json`, `LICENSE` |
| OpenXR SDK 1.1.63 | `KhronosGroup/OpenXR-SDK` | `f2448a8797c85814aa892efc1ab8707900fbcc78` | Apache-2.0 | the loader, its headers and jsoncpp, the licenses |

## Moving a pin

Each library has an update script that replaces its folder from a checkout or archive. After it runs: build, run `tools/check.sh full`, update the table above, and commit both in one pull request with the `deps` scope.

| Library | Command |
|---|---|
| Kest | `tools/update_kest.sh <checkout> <revision>` |
| A Maul library | `tools/update_maul.sh <library> <release archive>`, with its `SHA256SUMS` beside it, or `tools/update_maul.sh <library> <checkout> <revision>` for one without a release; `<library>` is `maul2d`, `maul3d`, `maul-unicode`, `maul-window`, `maul-rhi`, `maul-ui`, `maul-tween`, `maul-nav` or `maul-audio` |
| MsQuic and OpenSSL | `tools/update_quic.sh <msquic revision> <openssl revision>`, then the two revisions in `third_party/quic.cmake` |
| astc-encoder, cgltf, etcpak, miniaudio, Opus, Wuffs, Zstandard | `tools/update_astcenc.sh`, `update_cgltf.sh`, `update_etcpak.sh`, `update_miniaudio.sh`, `update_opus.sh`, `update_wuffs.sh`, `update_zstd.sh` with `<checkout> <revision>` |
| FreeType and HarfBuzz | `tools/update_text_deps.sh`, checked against the SHA-256 Maul UI's `cmake/TextDependencies.cmake` pins |
| OpenType Sanitizer | `tools/update_ots.sh`, from its release archive checked by SHA-256 |
| CLDR | `tools/update_cldr.sh <cldr-json commit>`, then `tools/generate_cldr.py` |

A Maul library that publishes a release is taken from its release archive, which `tools/update_maul.sh` checks against the release's `SHA256SUMS` before it extracts anything, and its archive digest goes in the table.

## Engine changes to vendored code

Vendored code is upstream's, with these changes only. Each is a patch in `tools/patches/<library>/` that the library's update script applies after it extracts a revision, so a move carries it or stops where it no longer applies; a change upstream has taken is deleted with the move. In the source, each starts with a comment `Rawframe engine change:` that says why.

| Library | Patch | Why |
|---|---|---|
| miniaudio | `stb_vorbis-codeword-mask.patch` | stb_vorbis's linear search of a small codebook masks the bits it holds with `(1 << length) - 1` as `int`. A codeword may be 31 bits long (stb_vorbis refuses 32), and at 31 the mask overflows; it is worked unsigned. |
| miniaudio | `stb_vorbis-list-count.patch` | stb_vorbis multiplies a list codebook's (lookup type 2) entries by its dimensions as `int`. Within the import budget, the product can pass what an `int` holds, which is undefined; such a codebook is refused before the product is taken. |
| Wuffs | `bmp-rle-empty-row.patch` | Wuffs's BMP decoder clears the rest of a row past the image when an RLE8 or RLE4 image ends its last row and then the bitmap, as encoders commonly write it. Past the image the row is an empty slice with a null pointer, and clearing it calls `memset(NULL, 0, 0)`, which is undefined; an empty destination is now left alone. Upstream's main branch had the same code when the patch was written, so a move checks whether it is fixed there before dropping the patch. |

## Notes per library

- **Maul RHI** cooks the engine's shader containers: a move runs `tools/gen_shaders.py` with the shader toolchain and commits the containers and their stamps, which the check refuses from another release ([development.md](development.md#generated-files)).
- **Maul2D and Maul3D** keep the engine's own `CMakeLists.txt` beside their sources; bring its source list in line with upstream's when it changes. The other Maul libraries build with their own CMake, configured by `third_party/maul_*.cmake`.
- **Maul UI, Maul Window, Maul Unicode and Maul Tween** move together: Maul UI and Maul Window both build against the vendored Maul Unicode (`third_party/maul_ui.cmake`, included first, configures it with its HarfBuzz functions), and Maul UI builds the vendored Maul Tween into its core. Each names the release of the others it was built against: Maul Window its Maul Unicode, Maul UI its Maul Window, Maul Unicode, Maul Tween and Maul RHI. Maul Window, Maul Tween and Maul RHI move to the releases Maul UI names. Maul Unicode may be a later release of the same major version: from 1.0.0 it makes no breaking release within a major version, and its CMake package takes a request for any earlier release of it. No check in the engine's build stops that. `third_party/maul_ui.cmake` points FetchContent's `maul-unicode` at `third_party/maul-unicode`, which Maul UI's text component and Maul Window both take whatever tag they declare. The check that refuses a Maul Unicode differing from Maul Window's, in Maul UI's `cmake/Window.cmake`, belongs to Maul UI's Window glue, which only `MAUL_UI_WINDOW` builds, off by default and never turned on here, since the engine drives Maul Window itself. A later Maul Unicode is still built and checked with the others, which then run on it inside the engine. A move of any of them is built and checked with the others. Maul snapshots and journals refuse another build, so both sides of anything that exchanges them need the same pins.
- **MsQuic and OpenSSL** move together: the OpenSSL revision is the one MsQuic pins as its submodule. Configure builds both once per machine with `tools/build_quic.sh` into `~/.cache/rawframe` (or `$RAWFRAME_DEPENDENCY_CACHE`), and again only when the revisions, the script or the compiler change. For the web build, OpenSSL's libcrypto alone is built for wasm32-wasi by `tools/build_openssl_wasm.sh`.
- **Zstandard** is part of the packing format: a new revision may change compressed bytes, so moving it is a new packer generation, never a silent change. Runtimes link the decoder only.
- **cgltf, miniaudio's decoders, stb_vorbis and the Opus encoder** are import tooling: they are linked into the cook, never into a runtime. The runtime builds only Maul Audio's device layer and the Opus decoder.
- **OpenType Sanitizer** rebuilds every font the cook takes. WOFF and WOFF 2.0 are refused before it.
- **CLDR** is data: `tools/generate_cldr.py` turns it into `modules/localization/src/generated/`, and no CLDR file is read at run time.
