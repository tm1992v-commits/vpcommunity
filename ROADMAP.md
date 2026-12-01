# VPCommunity roadmap

No dates: this is a community project and things happen when someone has time.

## Done (works on our Linux PC test tables)
- Export 2D: background with depth, flippers (24 angles, with script-attached parts), lights, spinners, gates,
  bumper rings, drop/hit targets, plunger, ball.
- Separate bake steps with asset register and check before export.
- Play2D lightweight player (~60 FPS on a Redmi Note 11 with an older build; 3D on the same phone: ~4.5 FPS).
- Export 2D menu and Screen & Framing panel in the LiveEdit editor.
- Existing tables visible on first open in LiveEdit.

## In progress / needs testing
- Screen & Framing panel: Save preferences, Reset and "Preview in VPX" were not fully tested with real clicks.
- Android build of the current version (only an older build was tested).
- Raspberry Pi build script (written, never run).

## To do
- **"Record" step** for parts animated by the table script: play (or run attract mode) while the exporter records
  every state of every part (visible, position, rotation, image), then bake each state. Where:
  `Export2D.cpp` (jobs, `TrackMovingPrimitives`, register) and `Play2D.cpp`.
  *Partly present today:* `TrackMovingPrimitives()` only detects primitives that move during the baking and keeps
  them out of the static layer; their states are not recorded or baked yet.
- Targets, posts and toys made with primitives moved by the script (same "record" step).
- Bumper skirt tilt toward the hit (now the skirt stays at rest).
- Light groups (lights that always switch together baked as one image).
- Screen shapes other than tall phones (now mostly tested with 9:20 and a 15% top band; 7" 480x800 tried once).
- Export 2D menu on Windows (it uses `timeout` and POSIX shell commands).
- Automated tests for Export2D and Play2D (none yet).

## Long term
- Tested images for Raspberry Pi 4 / 5 and Orange Pi, with small vertical displays and compact cabinets.
- A bridge to [Pinball Editor 2D](https://github.com/tm1992v-commits/pinball-editor-2d): import a baked table, keep
  rules and behaviour, rebuild what cannot be transferred. *Only an idea today.*

## Good first tasks
These do not need to understand the whole project:
1. Build on another Linux distribution and report the result (distro, version, GPU, what worked).
2. Run `scripts/vpcommunity/raspberry/build_rpi.sh` on a Raspberry Pi and report FPS, keys, audio, memory.
3. Translate the Italian step names and JSON keys to English, keeping old folders readable
   (glossary in [ARCHITECTURE.md](ARCHITECTURE.md#italian-names-glossary)).
4. Add a doctest for the asset register (`registro.json`) logic.
5. Port the Export 2D menu command line to Windows (`EditorChrome.cpp`, around `std::system`).
6. Test Export 2D on your own tables and open an issue with what looks wrong (screenshots of *your own* tables only).
7. Improve the docs: a step-by-step guide with pictures made on an original table.

## Known problems
- Parts hidden at start and shown later by the script, or primitives moved by the script alone, are not baked.
- Play2D does not match 3D exactly on the VPX example table: some lights are stronger, some small inserts are
  missing, the ball is smaller and darker, no reflections (picture in the README).
- A rare stall was seen once in Play2D on the phone and is not understood yet.
- Above ~2.5 m of eye height VPX shows the sky: the fit step limits it to 150 cm.
- LiveEdit itself is declared a preview (unstable) by the VPX authors.
- When a saved table is opened in the old Win32 editor, parts shown by our first-open fix stay visible there too.
- Contributions made entirely by AI are not accepted upstream by VPX (see [CONTRIBUTING_VPX.md](CONTRIBUTING_VPX.md)):
  this fork was written with AI help, so to reach official VPX a developer has to review, test and adapt it following
  their rules. We hope someone will!
