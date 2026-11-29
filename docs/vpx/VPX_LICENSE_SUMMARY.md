# VPX licence summary (technical classification — not legal advice)
*Index: [README.md](README.md). Per-file list: [`vpx_files_licences.tsv`](vpx_files_licences.tsv)
(4,132 files, SHA-256 at `5779a6f2`, so anyone can check whether a file changed). Our own licence rules:
[`LICENSE_AUDIT.md`](https://github.com/tm1992v-commits/pinball-editor-2d/blob/main/docs/licensing/LICENSE_AUDIT.md).*

## 1. VPX's licence rule
VPX's `LICENSE`: since October 2020 the old MAME-like licence is being replaced by GPLv3+; a file is GPLv3+ when its
**first line** is `// license:GPLv3+`; **every file without an explicit licence stays under the old licence**, which
forbids use in commercial products. The same file also says that new contributions are automatically GPLv3+, so
recent files without the line are ambiguous. **Our rule:** a file without the line is treated as not usable, even if
it looks recent.

## 2. Counts on the 4,132 files (ESTIMATE: automatic scan, flagged cases checked by hand)
| Class | Files | For this project |
|---|---|---|
| GPLv3+ on line 1 | 906 | may be studied and translated (credit kept) |
| permissive licence declared in the file (MIT, BSD, zlib, ISC, Apache) | 28 | usable with notices; not needed so far |
| code without any licence header (old MAME-like) | 410 | **never studied or translated** (a few declaration lines of 2 files and the header of `core.vbs` were seen during the audit; nothing copied) |
| specific licences (case by case) | 6 | not used |
| third-party folder | 321 | not used (Godot has its own libraries) |
| assets and binaries without readable licence | 867 | not used |
| data, configuration and documents without header | 1,594 | not used |
Main groups without the GPL line: the script bridge and its API description, settings list, analog sensor headers,
the LiveEdit property panels, mobile apps, the community script library `src/scripts/*.vbs`, several plugins.

## 3. What the Pinball Editor 2D engine (Godot) uses
Only the 17 GPL source files listed in [`VPX_ENGINE_PORT.md`](https://github.com/tm1992v-commits/pinball-editor-2d/blob/main/docs/licensing/VPX_ENGINE_PORT.md) (plus their headers and two mesh data
headers), translated into GDScript/C++ and credited. Their Git history shows that most of that code dates back to the
2010 import of Visual Pinball 8/9, later relicensed to GPL by the VPX team; we rely on their public statement.
Interface names read for interoperability (for example script object names used in table scripts) and a few default
values are declared in the same document.

## 4. Not used, and why
- Files without the GPL line (rule above) and the community script library (no licence).
- PinMAME (old-MAME, non-profit only) and ROMs (owned by manufacturers); libserum and libvni (GPL-2.0-only,
  incompatible with GPLv3); mongoose (GPL-2.0-only or commercial); closed-source plugin BAM.
- Assets of VPX (no licence; some show manufacturer names).
- Unresolved code fragments of unclear origin inside some GPL files (none of them is used by our engine).
