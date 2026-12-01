# VPCommunity: current state

Short snapshot. Details live in [README.md](../../../README.md), [ROADMAP.md](../../../ROADMAP.md) and
[ARCHITECTURE.md](../../../ARCHITECTURE.md): do not copy them here, update the links instead.

## What the fork is
Independent public fork of Visual Pinball X 10.9.0 (upstream base commit `5779a6f`, 2026-11-23), branch
`vpcommunity` of `tm1992v-commits/vpcommunity`. Not affiliated with the VPX team. Source only: no prebuilt download.
Idea: bake a table once on a PC into images (Export2D), then draw only those images on small hardware (Play2D),
while VPX physics and table script stay unchanged.

## Parts added by the fork
| Part | Where |
|---|---|
| Export2D (bake steps, asset register, final export) | `src/renderer/Export2D.cpp/.h` |
| Play2D (lightweight 2D player, `Player.Play2DMode = 2`) | `src/renderer/Play2D.cpp/.h` |
| LiveEdit "Export 2D" menu and Screen & Framing panel | `src/ui/live/editor/EditorChrome.cpp`, `src/ui/live/EditorUI.cpp` |
| Small hooks in upstream files | listed in ARCHITECTURE.md ("Small hooks in VPX files") |
| Helper scripts | `scripts/vpcommunity/` (`editor.sh`, `export_2d.sh`, `play_2d.sh`, `profiles/`, `raspberry/`) |
| Public docs | repo root (`*.md`) and `docs/vpcommunity/` (pictures) |

## What works (per ROADMAP "Done" and README status table)
- Export 2D on our Linux PC test tables: background with depth, flippers (24 angles), lights, spinners, gates,
  bumper rings, drop/hit targets, plunger, ball; separate steps with asset register and check before export.
- Play2D: about 60 FPS on a Redmi Note 11 (older build); 3D on the same phone about 4.5 FPS.
- Export 2D menu and Screen & Framing panel in LiveEdit (panel only partly tested by hand).
- Verified build: Linux Mint 22.3, x86_64, GCC 13.3 (see BUILD.md).

## What is not verified
- Android build of the current version (only an older build was tested).
- `scripts/vpcommunity/raspberry/build_rpi.sh`: written, never run.
- Windows: the Export 2D menu uses POSIX shell commands.
- Automated tests for Export2D/Play2D: none (only upstream VPX tests exist).

## Planned
See ROADMAP.md "To do" and "Long term". The "Record" step is only partly present: `TrackMovingPrimitives()` in
`Export2D.cpp` detects primitives moved during baking and keeps them out of the static layer, but their states are
not recorded or baked yet.

## Known problems
See ROADMAP.md "Known problems" (script-driven parts not baked, Play2D differs from 3D, rare stall seen once,
LiveEdit is a preview upstream, AI-only contributions not accepted by upstream VPX).

## Repository housekeeping
- Branch `vpcommunity` is the fork; `master` mirrors upstream and receives no fork changes.
- `BUILD.md` no longer cites a missing Android commit; the Android build state is described there.
