# VPX dependencies
*Index: [README.md](README.md). VPX's dependencies (the Pinball Editor 2D engine (Godot) uses **none** of them, §4). Licences marked "read" were read in the library's own source at the pinned
commit (2026-11-29); "project licence" = known licence of the project, not re-read. Not legal advice.*

## 1. Downloaded and built (`platforms/config.sh` r. 5-29, `platforms/*/external.sh`)
| Library | Pinned commit / version | Licence | Evidence | Linking | Notes | Used by the Pinball Editor 2D engine (Godot) |
|---|---|---|---|---|---|---|
| SDL3, SDL3_image, SDL3_ttf | `f00dc919`, `0891fc30`, `a1ce3670` (3.x) | zlib | SPDX in headers | dynamic | — | not used (Godot) |
| bgfx / bx / bimg | bgfx.cmake 1.171 + VPX patch `f532697e` | BSD-2-Clause | headers | dynamic | — | not used |
| FreeImage | `d29c9699` (3.19) | FIPL or GPLv2/GPLv3 (used as GPL-3) + internal LibJXR, OpenJPEG, LibTIFF, LibRaw (CDDL or LGPL), zlib, libpng, OpenEXR/Imath, libwebp | read | dynamic | internal libraries to cite | not used |
| FFmpeg (avcodec, avformat, avutil, swresample, swscale) | `946fcce0` | LGPL-2.1+ (built **without** `--enable-gpl`, `external.sh` r. 504-511) | read | dynamic | — | not used |
| OpenXR loader | `2b99fec9` (1.1.63) | Apache-2.0 / MIT | project licence | dynamic | — | not used |
| libwinevbs (VBScript from Wine) | `db90ea99` (0.10.4) | LGPL-2.1 (Wine) + ReactOS ATL: 4 headers LGPL-2.1+, `atldef.h` GPL-2.0+ (upstream headers read 2026-11-28); `atlsafe.h` unknown | read | dynamic | `atlsafe.h` origin unknown | not used |
| libdmdutil | `6b8f711a` (0.14.0) | GPL-3.0-or-later | read | plugin | — | not used |
| libzedmd | 0.11.1 | GPL-3 ("or later" not verified) | README | plugin | "or later" not verified | not used |
| libdof | `3d0ad20a` (0.5.4) | GPL-3.0-or-later | read | plugin | — | not used |
| libaltsound | `d1af7d8f` (0.6.7) | BSD-3-Clause | read | plugin | plugin `common.*` without licence | not used |
| libpupdmd | `64f98eab` (0.4.1) | GPL-3 | read | plugin | — | not used |
| **libserum** | `295cba2a` (2.8.2) | **GPL-2.0 only** | read | plugin | incompatible with GPLv3 | not used |
| **libvni** | `eb910403` (0.1.0) | **GPL-2.0 only** | read | plugin | incompatible with GPLv3 | not used |
| **PinMAME** + memory maps, game defs | `309a17d8` (3.7.0), `f0c42209`, `3ae41153` | BSD-3 + old-MAME (781 of 1,190 source files without the BSD line), "strictly non-profit" | read | plugin | not usable commercially; ROMs belong to manufacturers | never |
| libspatialaudio | `d149ed97` | LGPL-2.1+ (also commercial VideoLabs licence) | read | static/dynamic | LGPL obligations if linked statically | not used |
| libmysofa | `6cc5b15a` | BSD-3-Clause | read | static | — | not used |
| libogg, libopus, opusfile | `be05b13e`, `ddbe4838`, `6dfd29e7` | BSD | project licence | static | — | not used |
| libbacktrace | `0b9b49cf` | BSD-3-Clause | read | static | — | not used |
| zlib | `51b7f2ab` | zlib | project licence | static | — | not used |
| libusb, libftdi1, hidapi, libserialport, sockpp, cargs | 1.0 / 1.5 / 0.15 / 0.1.1 / 1.0 / N/A | LGPL-2.1+ / LGPL-2.1 / BSD-GPL3-HIDAPI choice / LGPL-3+ / BSD-3 / MIT | project licences | plugin (dynamic) | — | not used |

## 2. Inside the repository (`third-party/include`, 321 files)
Permissive and usable with notices: imgui 1.90 (MIT), implot, ImGuizmo, mINI, miniz, nlohmann json, plog, qoi,
simple-uri-parser, sse2neon, tinygltf, unordered_dense, hid-report-parser, textedit, doctest (MIT); imgui_markdown,
tinyxml2, forsyth (zlib); xxHash (BSD-2); pole (BSD-3); stb_image (MIT/PD); miniaudio 0.11.25 (PD/MIT-0);
RSJparser (GPL-3+); bc6h, bc7f, glad, Khronos headers, Haze (Apache-2.0); fonts Droid Sans, Liberation Sans,
JetBrains Mono, ForkAwesome (Apache-2.0 / OFL-1.1); win32xx (permissive, Windows); gpuprofiler, compat (BSD).
**Not usable / unclear:** mongoose (GPL-2.0-only or commercial; Inspector plugin); `progmesh*` (Stan
Melax 1998, licence not written in the file; used by `src/parts/primitive.cpp`); `serial.*`, `minid3d9.h`, `stl.h`;
Scintilla headers (own permissive licence not in the files, Windows); `winsdk/*` (Microsoft, all rights reserved);
D3DX9/DxErr/dinput/hid/nvapi `.lib` and `.dll` (Windows); OpenVR; BAM (closed); some Vulkan files with
vendor notices.

## 3. Build-only tools
CMake, WIDL 11.1 (Wine, LGPL; its output is not covered), Gradle/AndroidX (Apache-2.0), Xcode/Visual Studio
(proprietary, not distributed), compilers. GPL "Corresponding Source" includes our build scripts.

## 4. Godot side
| Component | Licence | Notes |
|---|---|---|
| Godot engine 4.x (editor and export templates) | MIT (+ bundled third-party libraries with their own permissive licences, listed by Godot in `COPYRIGHT.txt`) | exported games must carry Godot's notices |
| godot-cpp `4.5-stable` | MIT | GDExtension bindings for `motore_cpp` |
| our plugin + engine | GPL-3.0-or-later | — |
| VPX libraries | none | the Godot engine uses **no** VPX library |
