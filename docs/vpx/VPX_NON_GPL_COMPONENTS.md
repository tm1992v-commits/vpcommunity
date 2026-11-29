# VPX components without a GPL header — what they do and how they could be rebuilt
*Index: [README.md](README.md). For contributors who would like VPX to become fully GPL by rebuilding these parts.
Written from GPL files that call them, public standards and observed behaviour; **no code, comment or internal
structure of the original files is reproduced here.** These are functional outlines, not complete specifications:
where behaviour still has to be measured, the card says how. Nothing here has been reviewed by a lawyer, and a
rebuild has legal value only if whoever writes it has not studied the original (see the last section).*

| Component | Files (`5779a6f2`) | Size | What it does | Interfaces known from GPL files | How to test a rebuild |
|---|---|---|---|---|---|
| Script API description | `src/core/vpinball.idl` | 2,793 lines | lists, for the table and each part, properties, methods, events and their numbers | member names and types in the GPL part headers (`STDMETHOD(get_X)`…, ~756 names); event numbers in `src/core/dispid.h` | name/type dump of the rebuilt list equals the original; test table calling every member gives the same results |
| Generated proxy + generator | `src/core/generated/*`, `tools/idl/parser/*` | ~46,800 generated lines | maps script names/numbers to C++ methods; script pane metadata | the public C++ declarations used by GPL code | regenerate with WIDL + a new generator; compiles; same names exposed |
| Script bridge and collections | `src/core/Scriptable.*`, `ScriptInterpreter.*`, `src/parts/Collection.*`, `src/utils/eventproxy.h` | ~1,400 lines | loads the table script into the interpreter, registers parts by name, delivers events to `Sub Name_Event`, timers, errors, collections (named groups that receive members' events with an index) | GPL callers: `src/core/player.cpp`, `src/core/ieditable.h` (`IFireEvents::FireGroupEvent`), `DynamicScript.*`, `ScriptGlobalTable.*` | event-logging test tables (every event type, collections, missing subs, runtime errors, timers) played on both versions: identical logs |
| Settings list | `src/core/Settings_properties.inl` | 1,571 lines | every option: section, key, type, default, limits, label | `src/core/Settings.h/.cpp` (GPL) | existing `.ini` files load/save without loss; menus show the same options and defaults |
| Analog sensors | `src/input/PlungerHandler.h`, `PlungerKalmanFilter.h`, `src/physics/cabinet/NudgeHandler.h`, `MotionGainCalibratorAxis.h` | small headers | filtering and calibration of analog plunger and accelerometer | GPL `PlungerHandler.cpp`, `hitplunger.*`, `CabinetNudgeSensor.*`, `MotionKalmanAxis.*`; public Kalman filter theory | recorded sensor traces replayed: same position curve and release speed within a justified tolerance |
| Editor property panels | `src/ui/live/editor/parts/*UIPart` (46), `PropertyPane.*`, `EditorTheme.h`, `src/ui/live/ImGuiHelpers.h` | ~7,800 lines | one panel per part type to edit its properties, with undo | GPL part headers, `JSONSerializer.cpp`, the rest of LiveEdit | every property edited, saved, reloaded identical |
| Small utilities | `src/math/ExponentialMovingAverage.h`, `src/utils/hash.h`, `src/core/vpversion.h`, `git_version.h`, `src/utils/lzwreader.*`, `ushock_output.*` | small | moving average; hash/equality for lookup tables; version macros and file-format numbers; LZW decoder for images in pre-10.9 tables (GIF-style LZW); output to Open Pinball Device | GPL call sites | black-box comparison (same inputs → same outputs; for LZW: encoded test streams decoded identically) |
| Shaders | `src/shaders/bgfx/vs_pp_smaa_*.sc` (3), `SMAA.sh`, `shaders.sh/.cmake/.ps1` | small | SMAA vertex stages and shader build scripts | public SMAA paper and MIT reference | render tests, pixel comparison |
| Community script library | `src/scripts/*.vbs` (74) | large | helper classes used by many table scripts (magnets, troughs, saucers, ball stacks, drop target banks, turntables, mechs, timers) | none in GPL files; usage visible in tables | per class, test tables compared on both versions |
| Mobile/desktop apps | `apps/android`, `apps/ios`, macOS, web | — | app wrappers | `lib/include/vpinball/VPinballLib_C.h` (GPL) | app starts and plays a table |
| Plugins without licence | FlexDMD, B2S segments, PUP media player, AltSound common, WMP, UpscaleDMD (scalefx) | — | displays, backglass, media | plugin API (GPL) | file-format based tests |
| Assets | `src/assets/*` | 889 files | default textures, sample tables, sounds, displays (some with manufacturer names) | — | replace with free assets of the same size/format |

## Status
In this public fork **no** VPX file has been rebuilt. Rebuilds of a few small utilities from the table above were
prototyped locally by AI-assisted work with separated roles (one AI instance wrote the specification from GPL call
sites and black-box tests, another instance wrote the code from the specification only); they matched the originals
in black-box tests, but their independence is **not demonstrated** and they have not been reviewed by an
independent programmer or a lawyer, so they are not published. Our Godot engine does not need any of these components.

## For anybody who wants to rebuild one
1. Do not read the file you are replacing, nor ports of it in other projects.
2. Work from GPL files, public standards and measured behaviour; keep notes of what you read.
3. Start every new file with `// license:GPLv3+`.
4. Have the comparison tests run by somebody else, and record the results.
5. An AI assistant may help, but its output cannot be presented as an independent ("clean room") rewrite.
