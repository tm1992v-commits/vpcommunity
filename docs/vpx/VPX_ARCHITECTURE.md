# VPX architecture — technical map (upstream `5779a6f2`, VPX 10.9.0)
*Index: [README.md](README.md). How VPX is organised and how its parts work
together, so a developer can understand the role of each subsystem. Built from: GPL source files (read), file and
class names, the project's earlier study (2026-11-24), the port document [`VPX_ENGINE_PORT.md`](https://github.com/tm1992v-commits/pinball-editor-2d/blob/main/docs/licensing/VPX_ENGINE_PORT.md), and our own VPX fork work. **Code files without the GPL line were
not studied**: for those, the description comes from the GPL code that calls them and from observed behaviour, and is
marked as such. The only exceptions (a few declaration lines of `src/input/PlungerHandler.h` and `src/utils/hash.h`,
and the header and class names of `src/scripts/core.vbs`, seen during the licence audit) are declared; nothing was
copied from them. Line counts are DATA (`wc -l` on `.cpp`/`.h`). Licence per file: [`vpx_files_licences.tsv`](vpx_files_licences.tsv).*

## 1. Big picture
```
             table file (.vpx = OLE compound file "BIFF" records | .vpz = folder/zip of JSON + assets)
                                   │ load / save (pintable.cpp, BiffReader/Writer, JSONSerializer)
                                   ▼
  PinTable ── owns ──► parts (IEditable: Wall/Surface, Flipper, Bumper, Ramp, Rubber, Kicker, Gate, Spinner,
     │                    Trigger, HitTarget, Plunger, Light, LightSeq, Flasher, Primitive, Decal, Timer, Textbox,
     │                    DispReel, Ball, PartGroup) + Collections + Materials + Textures + Sounds + script text
     │
     ├─ editor: LiveEdit (src/ui/live, ImGui, all platforms) | classic Win32 editor (src/ui/win, Windows only)
     │
     ▼ Play
  Player (src/core/player.cpp) ── main loop: input → physics (1 ms steps) → script events/timers → render → audio
     ├─ PhysicsEngine (src/physics): HitObjects built by each part (IHitable::PhysicSetup), quadtree/kd-tree,
     │                               earliest-hit loop, contacts, MoverObjects (ball, flipper, plunger, gate, spinner)
     ├─ script: VBScript interpreter (libwinevbs on non-Windows, Microsoft engine on Windows) + bridge
     │          (Scriptable/ScriptInterpreter/Collection — NOT GPL) + COM interface (vpinball.idl — NOT GPL)
     ├─ Renderer (src/renderer): bgfx (Vulkan/GL/Metal/DX) or GL/DX9 builds; shaders in src/shaders
     ├─ Audio (src/audio): miniaudio, Opus/Ogg, spatial audio
     ├─ Input (src/input): SDL3, keyboard/gamepad/HID, Open Pinball Device, analog plunger & nudge sensors
     └─ Plugins (plugins/*): DMD, backglass (B2S), PinMAME, DOF, PUP, AltSound… through a message-based plugin API
```

## 2. Subsystems
For each: **function** · **files** · **relations / dependencies** · **main structures & interfaces** · **how it
works** · **used by** · **reuse** · **issues** · **porting to Godot C++** · **licence (source)**.

### 2.1 Physics engine — `src/physics/` (39 files, 13,215 lines)
- **Function:** rigid-body pinball physics at a fixed step of 1 ms; continuous collision (time of impact inside the
  step), contacts, friction, spin.
- **Files:** `PhysicsEngine.cpp/.h` (loop), `collide.cpp/.h` (base `HitObject`, line segment, circle, 3D line, point,
  triangle, plane), `collideex.cpp/.h` (bumper, slingshot segment, spinner, gate, swing lamina, 3D poly, trigger
  shapes), `hitball.*` (the ball), `hitflipper.*`, `hitplunger.*`, `hittimer.*`, `hitable.h` (interface of parts),
  `quadtree.*`, `kdtree.*`, `AsyncDynamicQuadTree.*` (spatial search), `physconst.h` (constants),
  `cabinet/` (nudge, tilt plumb, cabinet motion).
- **Structures/interfaces (GPL, read):** `IHitable` (`PhysicSetup`, `PhysicUpdate`, `PhysicRelease`,
  `IsCollidable`); `HitObject` (hit test returns time of impact + `CollisionEvent`, `Collide` applies the response);
  `MoverObject` (`UpdateDisplacements(dt)`, `UpdateVelocities()`) for ball, flipper, plunger, gate, spinner;
  `CollisionEvent` (normal, distance, hit time, contact flag).
- **How it works:** each part builds static `HitObject`s from its geometry; per step: movers update, the engine
  searches the earliest collision among candidates of the spatial tree, advances to it, applies the response
  (elasticity with falloff, friction, scatter), repeats until the step ends; resting contacts are handled separately.
- **Used by:** `Player`; every part through `IHitable`.
- **Reuse:** GPL (37/39 files with the GPL line; the 2 exceptions are `cabinet/NudgeHandler.h` and
  `cabinet/MotionGainCalibratorAxis.h`). **Already translated** into the Godot engine (`motore_vpx/`), see
  `VPX_ENGINE_PORT.md`; quadtree replaced by a uniform grid.
- **Issues:** VPX resolves same-time hits by test order and adds random scatter on some hits: two VPX runs can
  differ (measured 1-13 mm on bumpers/slingshots). Origin of the code is the 2010 import, later relicensed by the VPX team (we rely on their public `LICENSE` statement).
- **Porting:** done for static shapes, ball, flippers, plunger, spinners, gates, kickers, targets, triggers, bumpers,
  slingshots; hit tests of static shapes also in C++ (`motore_cpp`, GDExtension). Not ported: cabinet nudge physics.
- **Licence:** GPL-3.0-or-later (line 1 of each file, checked 2026-11-28/29).

### 2.2 Collisions and geometry — `src/physics/collide*.cpp`, `src/math/` (17 files, 4,467 lines), `src/meshes/` (65 files)
- **Function:** geometric primitives and hit tests; curves of drag points; meshes of fixed parts.
- **Files:** `math/dragpoint.*` (points of walls/ramps/rubbers with `smooth` and `slingshot` flags, Catmull-Rom
  curves), `math/vector.h`, `matrix.h`, `bbox.h`, `Mesh*`, `meshes/*.h` (vertex data of bumpers, kickers, gates,
  spinners, flippers…; GPL) with twin `*.obj` files (no licence).
- **Reuse:** GPL headers usable (we use `kickerHitMesh.h`, `gateWireMesh.h`); `.obj` twins not usable.
  `math/ExponentialMovingAverage.h` has no licence (not used by our engine).
- **Porting:** formulas translated as needed; Godot has its own math types (32-bit `Vector3`), which explains small
  numeric differences (documented in the port).

### 2.3 Flippers and mechanical parts — `src/parts/` (51 files, 37,893 lines) + `src/physics/hit*.cpp`
- **Function:** each table element = an `IEditable` part with properties (saved), a physics setup, a renderer
  setup and a script interface.
- **Files:** `flipper.*`, `bumper.*`, `surface.*` (walls, slingshots), `rubber.*`, `ramp.*`, `kicker.*`, `gate.*`,
  `spinner.*`, `trigger.*`, `hittarget.*` (hit and drop targets), `plunger.*`, `light.*`, `lightseq.*`, `flasher.*`,
  `primitive.*` (3D meshes, toys), `decal.*`, `timer.*`, `textbox.*`, `dispreel.*`, `ball.*`, `PartGroup.*`,
  `Material.h`, `Sound.*`, `pinbinary.*`, `pintable.*` (the table) and `Collection.*` (**no GPL line**).
- **Structures:** each part has a data struct (`m_d`: position, sizes, materials, physics overrides), implements
  `IEditable` (`src/core/ieditable.h`, GPL: init, save/load, events through `IFireEvents::FireGroupEvent(dispid)`),
  `IHitable`, a renderable interface, and declares its script methods (`STDMETHOD(get_X)/(put_X)` — 756 distinct
  names across the GPL headers, ESTIMATE from the audit).
- **Flipper (GPL):** rigid rotating body with mass, coil force (default strength 2200), return strength, coil ramp-up,
  end-of-stroke torque and bounce; separate hit tests for face, tip, base. Measured identical in our port (0.00°).
- **Reuse:** GPL (49/51 with the GPL line; exceptions `Collection.cpp/.h`). Physics parts ported; editor/render parts
  of these files are reference only for us.

### 2.4 Table elements management — `src/core/editablereg.*`, `pinundo.*`, `PartGroup`, `Collection`
- `EditableRegistry` (GPL) knows every part type (factory). `PinUndo` (GPL) is the undo stack. `PartGroup` (GPL)
  groups parts in layers. **Collections** (named groups receiving each member's events with an index, used by
  scripts) live in `Collection.*` (**no GPL line**, split in 2026 from a 2010 file).

### 2.5 Ramps and multi-level surfaces — `ramp.*`, `rubber.*`, `surface.*`, `primitive.*`
- Ramps are drag-point paths with a height per point, bottom/top width, side walls, flat or wire type; wire ramps
  produce many 3D line segments (more than 20,000 on a complex table). Surfaces can be raised
  and a ball can run above or below them. Primitives can be collidable meshes (a detailed target can have 440-800 hit shapes, a performance issue in GDScript). All GPL.
- **Porting:** ramps and wires work in our engine from the bake; multi-level crossing has a dedicated study.

### 2.6 Events — `ieditable.h`, `dispid.h`, `hittimer.*`, `player.cpp`
- **Function:** parts fire events (Hit, Unhit, Timer, Init, Slingshot, Spin, LimitEOS/BOS, KeyDown…) identified by
  numeric DISPIDs (`dispid.h`, GPL, 104 numbers) to the script; timers (`HitTimer`, GPL) fire at an interval,
  every frame (-1) or at game sync (-2).
- **How:** `IFireEvents::FireGroupEvent(dispid)` → the script bridge delivers to `Sub PartName_Event` and to the
  collections the part belongs to (bridge not GPL, see 2.7). Our bake (newer local version, not yet published in
  this fork) writes for each hit object whether it fires events.

### 2.7 Script and interpreter — `src/core/Scriptable.*`, `ScriptInterpreter.*`, `DynamicScript.*`, `ScriptGlobalTable.*`, `src/utils/eventproxy.h`, libwinevbs
- **Function:** table scripts (VBScript) drive the game rules. The engine exposes every part as a COM-like object
  with properties, methods and events.
- **Licences:** `DynamicScript.*`, `ScriptGlobalTable.*` **GPL**; `Scriptable.*`, `ScriptInterpreter.*`
  (~1,045 lines), `Collection.*` (257), `eventproxy.h` (113) **without GPL line** (split on 2026-02-08 from
  `codeview.cpp` of 2010 → old MAME-like). The interpreter itself is **libwinevbs** (Wine's VBScript, LGPL-2.1+,
  plus ReactOS ATL headers LGPL-2.1+/GPL-2.0+).
- **What is known without opening the non-GPL files:** the bridge loads the script text into the interpreter,
  registers each part by name, routes events to `Name_Event` subs, reports runtime errors with line and message,
  and manages collections (behaviour visible in play; callers in GPL `player.cpp`, `ieditable.h`).
- **Porting:** not needed in the Godot engine (rules are written in GDScript / our mission blocks). Our Godot engine only
  *recognises* a few physics-relevant lines of table scripts as text (speed limiter, `Collidable`, gate `Open`,
  kicker `Kick`) — interoperability, our code (`script_vpx.gd`).

### 2.8 API exposed to scripts — `src/core/vpinball.idl` (2,793 lines) + `src/core/generated/*` (~46,800 lines) + `tools/idl/parser` (Java)
- **Function:** the list of interfaces, members, types and DISPIDs; the generated proxy maps names to C++ methods.
- **Licence:** IDL born 2010 (old MAME-like); generated files derive from it; the Java generator has no licence.
- **Known from GPL files:** member names and types are declared in the GPL part headers (`STDMETHOD(...)`) and the
  event numbers in `dispid.h`. Our newer local Export2D (not yet published in this fork) reads every script property of
  every part through the generated proxy (names only).

### 2.9 Input and analog devices — `src/input/` (18 files, 6,431 lines)
- `InputManager`, `SDLInputHandler`, `ButtonMapping`, `InputAction`, `HIDEnumeration`, `OpenPinDevHandler`
  (Open Pinball Device), `SensorMapping`, `PhysicsSensor`, `ScanCodes`, `XRInputHandler`: GPL except
  `PlungerHandler.h` and `PlungerKalmanFilter.h` (no GPL line; `PlungerHandler.cpp` **is** GPL).
- **Porting:** Godot has its own input system; analog plunger/nudge to be designed natively (T-03).

### 2.10 Plunger, nudge and sensors — `src/physics/hitplunger.*`, `src/input/Plunger*`, `src/physics/cabinet/*`
- Plunger physics (GPL) ported and measured (tip identical, launch 0.1 mm). Analog sensor filtering (Kalman,
  moving average, calibration) partly in non-GPL headers (`PlungerHandler.h`, `PlungerKalmanFilter.h`,
  `NudgeHandler.h`, `MotionGainCalibratorAxis.h`, written 2026-05-17 "Rewrite nudge & plunger sensor handlers").
  Other cabinet files (`CabinetNudgeSensor`, `CabinetPhysics`, `DampedHarmonicOscillator`, `GamepadNudge`,
  `KeyboardNudge`, `MotionKalmanAxis`, `NudgeIntentHandler`, `PlumbHandler`) are GPL. Docs exist in `docs/`
  ("Plunger/Accelerometer Velocity Input", "Nudge Test and Calibration", no licence on the docs).

### 2.11 Audio — `src/audio/` (11 files, 2,825 lines)
- `AudioPlayer`, `AudioStreamPlayer`, `MixNode`, `OpusDecoder`, `SoundPlayer`, `SpatialAudio` (GPL) on miniaudio
  (public domain/MIT-0), Opus/Ogg (BSD), libspatialaudio (LGPL-2.1+), HRIR `fabian-hrir.sofa` (CC BY 4.0).
  Media playback `src/media/` uses FFmpeg (LGPL build). Godot has its own audio.

### 2.12 Lighting — `light.*`, `lightseq.*`, `flasher.*`, `src/utils/bulb.cpp`
- Lights have state (on/off/blinking with a pattern), fading with an incandescent bulb model (`bulb.cpp`, GPL, data
  from a published article), intensity, colour, halo; light sequencers run patterns. Next item of the Godot roadmap
  (light engine rebuilt from these GPL parameters).

### 2.13 Rendering — `src/renderer/` (55 files, 43,022 lines), `src/shaders/` (94 files)
- bgfx backend (BSD-2) or GL/DX9 builds; materials, textures (`TextureManager`, compression), render probes
  (reflections/refractions), ball rendering, tonemapping (AgX derived from Godot, MIT; FAAA/SMAA antialias),
  stereo/VR (OpenXR). Shaders: mostly GPL; SMAA (MIT); a few sources without licence (`SMAA.sh`,
  `vs_pp_smaa_*.sc`, generation scripts); `fs_crt_lottes.fs` Unlicense.
- **Our fork:** `Export2D.cpp` (bake of a flat top view: background, layers, sprites per state/angle, lights,
  measured data) and `Play2D.cpp` (light 2D player), both our GPL code (about 4,100 lines in our latest local version).
- **Porting:** not ported (the Godot editor uses pre-rendered graphics, rule of the project).

### 2.14 Resources — `pinbinary.*`, `Texture*`, `Sound.*`, `FileLocator.*`, `TableDB`
- Images, sounds, fonts, binaries embedded in the table; `FileLocator` (GPL) finds app/user folders
  (a per-user data folder on each platform).

### 2.15 Saving and loading tables — `pintable.cpp`, `src/utils/BiffReader/Writer.*`, `JSONSerializer.cpp`, `TableHash.*`, `third-party/include/pole`
- `.vpx`: OLE compound file (POLE, BSD) with "BIFF" tagged records per part (`FID(...)` tags); legacy images may be
  LZW-compressed (`lzwreader.*`, no GPL line). `.vpz` (10.9): folder/zip with JSON per part
  and assets; `docs/VPZ File Format.md` describes it (no licence on the document). File format version constants in
  `vpversion.h` (1090 current, 1031 new sound format, 1050 no encryption).
- **Porting:** our newer local bake (`editor2d.json`, not yet published in this fork) exports all script properties, points, materials, table data and
  every hit shape; the Godot importer reads it. Direct `.vpx` reading is not implemented in Godot.

### 2.16 Configuration — `src/core/Settings.*` (GPL), `Settings_properties.inl` (no GPL line, 1,571 lines), `LayeredINIPropertyStore`, `PropertyRegistry`, `SettingsService` (GPL)
- INI files with sections/keys; `Settings_properties.inl` lists every option (name, type, default, limits, label).

### 2.17 Editor — `src/ui/live/` (193 files, 48,600 lines), `src/ui/win/` (311 files, 35,703 lines)
- LiveEdit (ImGui): viewport, selection, operations (`editor/ops/*`), script panel, part library, property panels
  (`editor/parts/*UIPart`, 46 files **without GPL line**, plus `PropertyPane.*`, `EditorTheme.h`,
  `ImGuiHelpers.h`). Classic Win32 editor: Windows only, many files without GPL line.


### 2.18 Plugins and external dependencies — `plugins/` (286 files), `third-party/` (321 files)
- Message-based plugin API (`plugins/plugins/*`, GPL). Plugins: AlphaDMD, AltSound, B2S, BAM (closed), DMDUtil, DOF,
  FlexDMD, HelloScript, HelloWorld, Inspector (mongoose), Nixie, PinMAME, PUP, RemoteControl, Serum, UpscaleDMD,
  VNI, WMP. Licences: [VPX_DEPENDENCIES.md](VPX_DEPENDENCIES.md).

### 2.19 Build system — `CMakeLists.txt`, `make/*.txt`, `platforms/*/external.sh`, `platforms/config.sh`
- CMake per platform/renderer; external libraries downloaded and built at pinned commits by `external.sh`.
  Paths with spaces break the libtiff link (build in a folder without spaces).
- Tests: doctest runner `vpx-test` (`make/CMakeLists_test.txt`), results written to `test-assets/test_results.txt`.

### 2.20 Export and distribution — `apps/*` (Android, iOS, macOS, web), `lib/` (VPinballLib C API + JNI), our `Export2D`
- Mobile apps wrap the player (`lib/include/vpinball/VPinballLib_C.h`, GPL). Many app files have no GPL line.
  Our 2D export (in our VPX fork) produces bake files for the Godot editor (front view, layered bake).

## 3. Outside the categories
- `src/scripts/*.vbs` (74 files: `core.vbs`, `controller.vbs`, machine scripts): community helper library used by
  table scripts (magnets, troughs, saucers, ball stacks, drop target banks, turntables, mechs…). **No licence. Never copied or used** (only its header and class names were seen once, during the licence audit).
- `src/assets/` (1,971 files): default textures, sample tables (`*.vpz` folders with 1,347 JSON), sounds, display
  images with manufacturer names, icons: no licence.
- `docs/` of VPX: user/technical notes (physics, plunger, nudge, lights, latency, file layout). Most have no licence
  statement; some third-party physics material without licence.

## 4. Our additions inside our VPX fork
The bake (`Export2D`) and the light 2D player (`Play2D`) are our GPL code inside VPX files, described in
[`../../ARCHITECTURE.md`](../../ARCHITECTURE.md). A newer local version (richer bake data and a measurement mode that
plays scripted test shots and writes numbers only) is used to build and check the Pinball Editor 2D engine; it is not
yet published in this fork.
