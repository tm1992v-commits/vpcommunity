# Understanding the VPX code base — notes for contributors
*Prepared 2026-11-29. Reference: Visual Pinball X 10.9.0, `github.com/vpinball/vpinball`, commit `5779a6f2`
(2026-11-23) — the base of this fork. These notes are for anybody who wants to read, fix or extend the VPX code:
how it is organised, which files are under which licence, which libraries it uses. They complement
[`../../ARCHITECTURE.md`](../../ARCHITECTURE.md), which describes only what this fork adds. Not legal advice.*

## Documents
| Document | Content |
|---|---|
| [VPX_ARCHITECTURE.md](VPX_ARCHITECTURE.md) | technical map of VPX: subsystems, files, interfaces, how they work together, porting notes |
| [VPX_LICENSE_SUMMARY.md](VPX_LICENSE_SUMMARY.md) | VPX's mixed licence explained; counts per licence class; what may be reused |
| [`vpx_files_licences.tsv`](vpx_files_licences.tsv) | all 4,132 files of `5779a6f2`: licence class, SHA-256 (to see if a file changed), use in the Pinball Editor 2D engine |
| [VPX_DEPENDENCIES.md](VPX_DEPENDENCIES.md) | external libraries at their pinned commits, licences, linking |
| [VPX_NON_GPL_COMPONENTS.md](VPX_NON_GPL_COMPONENTS.md) | the parts without a GPL header: what they do, known interfaces, how a rebuild could be tested, status |
| [VPX_TESTS.md](VPX_TESTS.md) | VPX doctest suite on Linux (baseline 235/246 with 11 known failures), start and stability checks |

## Why these notes exist
The physics of VPX was translated, from its GPL files only, into a Godot engine: the **Pinball Editor 2D** plugin
([repository](https://github.com/tm1992v-commits/pinball-editor-2d), how the port was made:
[`VPX_ENGINE_PORT.md`](https://github.com/tm1992v-commits/pinball-editor-2d/blob/main/docs/licensing/VPX_ENGINE_PORT.md)).
While doing it we mapped the whole VPX code base and its licences; these notes keep that knowledge in one place,
next to the VPX code.

## The one rule to remember
VPX is **not** entirely GPL. A file is GPL-3.0-or-later only when its first line is `// license:GPLv3+`; every other
file stays under the older VPX licence, which forbids commercial use. Check the first line (and the
[per-file list](vpx_files_licences.tsv)) before reusing anything.

## Options that were considered for using this knowledge
1. **Clean up VPX itself** (rebuild every file without a GPL header, see [VPX_NON_GPL_COMPONENTS.md](VPX_NON_GPL_COMPONENTS.md)):
   keeps full VPX compatibility, but the script bridge and the community script library need a rebuild by somebody
   who never studied the originals.
2. **Native Godot engine** that translates only the GPL physics and designs everything else natively: this is what
   the Pinball Editor 2D does; VPX community tables (VBScript) do not run on it.
3. **Hybrid** (Godot front end linking VPX's GPL physics as a C++ library): possible, but the physics depends on
   VPX's part classes, COM-style interfaces and headers that pull non-GPL files; extraction would need a refactor.

## Limits and open points
- Licence classes are a technical classification, not legal advice; the GPL status of 2010 code relies on the VPX
  team's relicensing statement; the rule for recent files without header is ambiguous in VPX's own `LICENSE`.
- Still to clarify: origin of `third-party/include/libwinevbs/atl/include/atlsafe.h` (the other ReactOS ATL headers
  are LGPL-2.1+ / GPL-2.0+); licence of `third-party/include/progmesh*` (not written in the files); a few code
  fragments of unclear origin inside GPL files.
- Not examined in depth: the original FlexDMD (C#) licence; libraries not re-read in their own source (listed in
  [VPX_DEPENDENCIES.md](VPX_DEPENDENCIES.md)).

## Labels
**DATA** = read in a file or measured · **ESTIMATE** = automatic count · **HYPOTHESIS** = to be verified · **N/A**.
