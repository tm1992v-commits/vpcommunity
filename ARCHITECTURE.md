# VPCommunity architecture

VPCommunity is VPX 10.9.0 plus three additions. For VPX itself start from [docs/README.md](docs/README.md) and
[docs/LiveUI.md](docs/LiveUI.md). This page explains only what we added. See all our changes with:

```bash
git diff 5779a6f216b9ba3ed7bb87b04d7b17aa36e68544 vpcommunity -- src make
```

## The idea

```
 PC (Linux)                                                   small device
 ┌──────────────────────────────────────────┐                 ┌───────────────────────────────┐
 │ table.vpx ──► VPX 3D renderer            │                 │ table.vpx + table_2d/         │
 │              │  (Export2D, bake steps)   │   copy both     │ VPX physics + table script    │
 │              ▼                           │ ──────────────► │ Play2D: draws baked images    │
 │ table_2d/ : fondo.png, sopra.png, atlas, │                 │ (no 3D pipeline)              │
 │             depth, sprites, play2d.json  │                 └───────────────────────────────┘
 └──────────────────────────────────────────┘
```

Physics, script, sounds and events are never changed: only the drawing is replaced.

## 1. Export2D — `src/renderer/Export2D.h/.cpp`

Enabled by environment variables, read once:

| Variable | Meaning |
|---|---|
| `VPX_EXPORT2D=<folder>` | work folder; VPX plays the table, bakes, and quits |
| `VPX_EXPORT2D_PASSO=<step>` | step: `fondo`, `palette`, `luci`, `pezzi`, `palla`, `tutti`, `misura`, `esporta` |
| `VPX_EXPORT2D_USCITA=<folder>` | optional destination of the final folder (default `<table>_2d` next to the table) |
| `VPX_EXPORT2D_LUCI=0` | skip the lights |

Flow of one bake:
1. `SnapshotFingerprints()` stores a fingerprint of each part and of the script *before* the script runs (timers
   excluded). The **asset register** (`registro.json`) compares them later to know which step must be redone.
2. `RequestCapture()` is called when the static prepass is fully accumulated: color (RGBA16F) + depth (D32F) +
   camera are read back → background (`fondo`).
3. Sprite jobs: `BeforeRender()` puts one part in one state (flipper angle, light on, spinner angle, target down…),
   `SkipPart()` hides everything else, `AfterDynamics()` reads back the pixels **in front of** the static depth and
   saves them cropped. Flippers: 24 angles. Lights: each light alone, compared with the same frame with all lights
   off. Parts attached to flippers by the script are found by comparing primitives at rest and raised.
4. `esporta`: checks the register, then writes the final folder: tonemapped background (VPX AgX), `sopra.png`
   (static parts above the ball: ramps, wire rails), sprite atlases, depth map, `play2d.json`.
   Also **table weight** (`src/renderer/Export2DWeight.h`, `peso.json` + one log line "Peso del tavolo: ..."): the same
   summary as the Pinball Editor 2D CHECK (memory, lights, images on the playfield, collision shapes, same thresholds
   and text). Collision shapes are exact; lights match the editor when every visible light is baked; images on the
   playfield and memory are estimates (`peso.json` says which).
5. `misura` + Screen & Framing settings (`Player.Export2DZoom/OffsetX/OffsetY/StretchX/StretchY`,
   `Player.PlayfieldTopBand`, `ScreenPlayerZ`, `ScreenInclination`) fit the table to the target screen.

## 2. Play2D — `src/renderer/Play2D.h/.cpp`

Setting `Player.Play2DMode = 2` and a folder `<table>_2d` next to the table. `RenderView` calls `Play2D::Render()`
instead of the 3D pipeline: background → moving-part sprites chosen from the **live physics state** (flipper angle,
spinner angle, target state, light intensity) → balls with exact per-pixel occlusion against the baked depth →
`sopra.png` → live flashers (score/DMD) → backglass in the top band. `Play2DMode = 1` is a performance test (only
balls and flippers over the static prepass).

## 3. Editor additions — `src/ui/live/editor/EditorChrome.cpp`, `src/ui/live/EditorUI.cpp`

- **Export 2D menu**: each step runs in a **separate VPX process** (`std::system`, POSIX shell), with a status line.
  Base profile: `<program>/export2d/cabinet.ini`.
- **Screen & Framing panel**: writes `<table>_2d_lavoro/schermo_2d.json` and a generated profile; color sample from
  `Export2D::LoadColorSample/TonemapColorSample`.
- `EditorUI::OnTableOpened`: on the first open of a table, parts hidden by the old Win32 editor but visible in game
  are shown, and each view is framed once per table.

## Small hooks in VPX files

`player.cpp` (top band, autofit mode 3, Export2D calls), `RenderDevice.cpp` (frame hook), `RenderView.cpp`
(Play2D switch, framing matrix), `ViewSetup.cpp`, `Renderer.cpp`, `flasher/light.cpp` and part headers (small
accessors for the sprite states), `Settings_properties.inl` (new settings), `make/CMakeLists_sources.txt`.

## Italian names (glossary)

The project started in Italian. Step names and JSON keys are still Italian, because exported folders already use
them. Renaming them is a welcome task, keeping compatibility.

| Italian | English |
|---|---|
| fondo | background |
| sopra | above (layer over the ball) |
| palette | flippers |
| luci / luce | lights / light |
| pezzi | (moving) parts |
| palla / pallina | ball |
| tutti | all |
| esporta | export |
| misura | measure / fit |
| passo / passi | step / steps |
| registro | register |
| controllo | check |
| lavoro | work (folder) |
| schermo | screen |
| uscita | output |
| larghezza / altezza | width / height |
| formato_versione | format version |
