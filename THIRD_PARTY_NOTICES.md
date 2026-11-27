# Third party notices

## Visual Pinball X (the base of this fork)
Copyright (C) Randy Davis and the Visual Pinball development team. See [LICENSE](LICENSE) and
[docs/license.txt](docs/license.txt). **Mixed license:** files whose first line is `// license:GPLv3+` are GPL-3.0 or
later; all other files stay under the older VPX ("MAME-like") license, which allows redistribution with source but
**forbids selling and any commercial use**. All copyright notices of the original files are kept unchanged.

## VPCommunity changes
Copyright (C) 2026 TheMelooh and VPCommunity contributors, **GPL-3.0-or-later**. Developed with the help of AI
(Claude, by Anthropic). VPCommunity added **no new third-party code, library or asset**: everything below comes from
upstream VPX.
The pictures in `docs/vpcommunity/` are renders of the VPX example table (`assets/exampleTable.vpz`) made with this
fork: they follow the license of that table, which is part of VPX.

## Libraries built by `external.sh` and shipped in the Linux release
The release folder contains the same shared libraries as an official VPX Linux build. Licenses as declared in
[third-party/README.md](third-party/README.md):

| Library (file in the release) | License (from upstream VPX list) |
|---|---|
| bgfx / bx / bimg (`libbgfx.so`) | BSD-2-Clause |
| FFmpeg (`libavcodec`, `libavformat`, `libavutil`, `libswresample`, `libswscale`) | LGPL / GPL (depends on build options) |
| FreeImage (`libfreeimage.so`) | FreeImage Public License or GPL |
| OpenXR loader (`libopenxr_loader.so`) | Apache-2.0 |
| SDL3, SDL3_ttf (`libSDL3.so`, `libSDL3_ttf.so`) | zlib (SDL project license; the upstream VPX list leaves it blank) |
| Wine VBScript engine (`libwinevbs.so`) | LGPL-2.1-or-later (Wine project license; not in the upstream VPX list) |
| Plugins in `plugins/` (PinMAME, DMD, Serum, PUP, DOF, AltSound…) | see [third-party/README.md](third-party/README.md); PinMAME is BSD-3 and old-MAME, libserum/libvni are GPLv2 |

Header-only and bundled libraries (imgui, implot, ImGuizmo, nlohmann json, miniaudio, stb_image, miniz, xxHash,
tinyxml2, fonts and others) are listed with their licenses in [third-party/README.md](third-party/README.md). Some
entries there are marked "?" or "unclear" by the VPX team itself.

## Assets
`src/assets/` (example tables, images, sounds, `fabian-hrir.sofa` under CC BY 4.0 — TU Berlin) come from upstream VPX
and are shipped as in official VPX builds. They are under the VPX license, not GPL.

## What we did *not* verify
We read the license headers of the files and the upstream lists, but we did not audit every binary dependency
ourselves. We do **not** claim full license compliance beyond what upstream VPX declares. If you find a problem,
please open an issue.

## Source code of the shipped binaries
The libraries above are built from source by `platforms/linux-x64/external.sh` at the exact commits listed in
[platforms/config.sh](platforms/config.sh). The source of VPCommunity itself is the tag of each release in this
repository. Together they are the corresponding source required by the GPL and LGPL.
