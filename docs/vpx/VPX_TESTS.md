# VPX test results on Linux (measured)
*Index: [README.md](README.md). Only tests that were really run. Date: 2026-11-28.*

## VPX doctest suite (`vpx-test`)
- **Code:** upstream VPX `5779a6f2` plus our Export2D/Play2D/measurement additions (a few read-only accessors added
  to some part and physics headers; no change to physics formulas or tests).
- **Build:** Linux x86_64, BGFX renderer, `Release`, tests enabled; built without the PinMAME, Serum, VNI, PUP,
  Inspector, BAM, FlexDMD, B2S, UpscaleDMD, WMP, AltSound and Nixie plugins.
- **Commands:** `cmake --build build --target vpx-test`, then run `./vpx-test` from the build folder with
  `LD_LIBRARY_PATH` pointing to `third-party/runtime-libs/linux-x64` (the runner links some plugin libraries).
  Results are written to `build/test-assets/test_results.txt`.
- **Result:** 246 test cases → **235 passed, 11 failed, 1 skipped**; 384,317 assertions → 58 failed.
- **The 11 failed cases:** 8 render tests tagged `[render]` (base, ball light reflections, environment roughness,
  normal mapping, 4 stereo modes: image comparisons differ and the DirectX 11/12 checks cannot run on Linux),
  2 UI tests (`AreaLayout invalid JSON is rejected`, `AreaLayout split size edits`), 1 table test (`PinTable part`,
  JPEG quality estimate, `tests/misc/test-pintable.cpp` r. 665-666). Cause of the 3 non-render failures: N/A (not
  investigated).
- **Expected failures (not counted as failed):** 10 physics tests marked `doctest::should_fail()` (known defects,
  e.g. `tests/physics/test-physics-defects.cpp`, ball spin, quadtree pool growth) print failed assertions but pass
  as expected. A change that keeps physics intact should give exactly the same picture.

## Start and stability (same build)
- Example table `test000-default-table.vpx`, `VPinballX_BGFX -Ini <file> -Play <table>`: starts, plays 40 s, closes
  cleanly on Ctrl+C, 0 errors in the log.
- 5 minutes running: resident memory constant (341 MB, 10 samples), 0 errors. The ball is not launched (no input):
  this checks the player loop only.

## Not run
Long play with launched balls, many balls, load tests; real tables with legacy LZW images; Windows, macOS, Android,
ARM builds.

## Pinball Editor 2D engine against VPX
Shot-by-shot comparison of the Godot translation with VPX (flippers identical, average 5.5 mm on the first 15 shots,
spinners and plunger identical, …): [`VPX_ENGINE_PORT.md`](https://github.com/tm1992v-commits/pinball-editor-2d/blob/main/docs/licensing/VPX_ENGINE_PORT.md).
