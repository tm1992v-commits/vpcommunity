# Next session

## Reading order (stop as soon as you have enough)
1. `AGENTS.md` (repo root).
2. This file, then [STATE.md](STATE.md).
3. [DECISIONS.md](DECISIONS.md) before changing licenses, layout or docs structure.
4. `ROADMAP.md`, `ARCHITECTURE.md` and `BUILD.md` only for the task you pick.
5. Never open [history/](history/): only if the maintainer explicitly asks.

## Open tasks (priority order, from ROADMAP.md)
0. **Not published yet (2026-12-01):** newer Export2D work exists in the maintainer's local copy (layered bake of
   the parts changed by the table script, also invisible at start; package manifest with SHA-256). Publishing it
   needs the maintainer's OK and a licence check of every changed file; then update ROADMAP ("Record" step) and STATE.
   Since 2026-12-02 the local copy also has: layer above the ball kept under script parts hidden at start, and the
   same trigger / weight code as this fork. The trigger and weight changes are already here (local commits, not pushed).
1. More automated tests for Export2D and Play2D (only the weight summary logic is tested; first idea: doctest for the asset register `registro.json`).
1b. Try the trigger images in Play2D on a screen (rollover wires going down when the ball passes); done: PERF-007b (weight summary, 2026-12-02).
2. Test the Screen & Framing panel with real clicks (Save preferences, Reset, Preview in VPX).
3. Rebuild and test the current version for Android.
4. Run `scripts/vpcommunity/raspberry/build_rpi.sh` on a Raspberry Pi and report FPS, keys, audio, memory.
5. "Record" step for parts moved by the table script (extend `TrackMovingPrimitives`, `Export2D.cpp`, `Play2D.cpp`),
   then targets/posts/toys made of script-moved primitives.
6. Bumper skirt tilt, light groups, other screen shapes, Export 2D menu on Windows.
7. Docs: translate Italian step names (keep old folders readable), step-by-step guide with pictures.

Ask the maintainer before starting a new feature that is not in ROADMAP.md.

## How to verify
Follow [BUILD.md](../../../BUILD.md). Short form, Linux x86_64, path without spaces:
```bash
BUILD_TYPE=Release ./platforms/linux-x64/external.sh   # once
cmake -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build -- -j"$(nproc)"
cmake --build build --target vpx-test && (cd build && ./vpx-test --test-case-exclude="*[render]*")
```
Docs-only changes: check that every mentioned path exists and every markdown link resolves.

## Session-end routine
1. Update [STATE.md](STATE.md) (what works, what changed, known problems).
2. Update [DECISIONS.md](DECISIONS.md) if a decision was added or changed.
3. Update this file: tick done tasks, add new ones.
4. Move finished items and old notes to `history/` (archive only, never read later by default).
5. Commit with a clear English message and the trailers used in the repo (`Co-Authored-By`, `Signed-off-by`).
   Do not push unless the maintainer asks.
6. Report: files changed, tests run, problems, remaining work.
