# VPCommunity

**An independent fork of [Visual Pinball X](https://github.com/vpinball/vpinball) that adds a "bake to 2D" export
and a lightweight 2D player, so that VPX tables can run on cheap hardware.**

> VPCommunity is **not** an official Visual Pinball project. It is not affiliated with or endorsed by the Visual
> Pinball development team. All credit for Visual Pinball X goes to Randy Davis and the Visual Pinball development
> team. The original README is kept in [README_VPX.md](README_VPX.md).

*Italiano: [README.it.md](README.it.md)*

---

## Why this project exists

We love virtual pinball, and we think there is still a lot to explore.

VPX is a wonderful simulator, but a full 3D table needs a reasonably strong GPU. On a budget phone we measured a
modern table at **about 4.5 FPS** in full 3D. We wanted to know: what if the table was *baked* once on a PC
(background, lights, flippers, moving parts rendered to images), and the small device only had to draw those images,
while VPX still runs the real physics and the real table script?

The first answer is encouraging: the same table runs at **about 60 FPS** on the same phone with the 2D player.

This fork is the result of a few days of experiments by one person, **developed with the help of AI (Claude, by
Anthropic)**. Some things work, some are half done, some are only ideas. Doing all of this alone is very hard, so we
decided to publish the work instead of keeping it on one computer. **We are looking for people who want to help, even
with a small piece.** See [What we are looking for](#what-we-are-looking-for).

### Who is behind it, and why we publish a ready-to-run build

The person behind VPCommunity is a pinball fan and independent creator, not a professional C++ developer. The idea is
to **combine AI with real knowledge of pinball and of what the community needs**, and turn that into free tools that
people can actually use. The AI wrote most of the code; the ideas, the choices, the tests on real tables and devices
and the responsibility for what is published are human. We say this openly because we think it matters.

**A personal opinion on AI.** Many people in the community are against the use of AI, and I respect that. My
opinion is different, and I want it to be visible: I think using AI to **fill what is missing and improve what already
exists** is a positive thing, when it is done openly, by people who know the subject and take responsibility for the
result. I don't know what others think, and I am happy to discuss it.
*— TheMelooh*

That is also why the [Releases](../../releases) contain a **ready-to-run Linux x86_64 build of this fork**, compiled
by us. Official VPX already publishes Linux builds of its own versions, but the Export 2D / Play2D tools and the
LiveEdit changes of this fork did not exist anywhere as a program: only as source code. Building VPX takes hours and
many dependencies, and most players and table authors will never do it. With the build, anyone can try the 2D
export in a few minutes, tell us what breaks, and decide whether the idea is worth improving.

## What is in this fork (real status)

Base: VPX **10.9.0**, upstream commit [`5779a6f`](https://github.com/vpinball/vpinball/commit/5779a6f216b9ba3ed7bb87b04d7b17aa36e68544)
(23 Nov 2026). Our changes: 35 commits, about 5,300 added lines (code and documents).

| Feature | Where | Status |
|---|---|---|
| **Export 2D** (bake a table to images: static background with depth, flippers at 24 angles, lights one by one, spinners/gates per angle, bumper rings, drop/hit targets, plunger, ball) | `src/renderer/Export2D.*` | Works on our test tables on Linux PC; not tested on many tables |
| **Separate bake steps with an asset register** (only the changed step is redone; the final export refuses an incomplete table) | `Export2D.cpp` | Works on PC |
| **Play2D** (lightweight 2D drawing: baked images + live flashers/score, exact ball occlusion; physics and script are normal VPX) | `src/renderer/Play2D.*`, setting `Player.Play2DMode = 2` | ~60 FPS measured on a Redmi Note 11 (Android) with an older build of this branch; works on Linux PC |
| **Export 2D menu in the LiveEdit editor** (each step, all steps, check & export, in a separate VPX process) | `src/ui/live/editor/EditorChrome.cpp` | Works on Linux PC |
| **Screen & Framing panel** (device/resolution, backglass band, zoom/offset, width/height, eye height, inclination, colors with a live sample, save/reset) | `EditorChrome.cpp`, `RenderView.cpp` | Implemented, partly tested by hand |
| **Existing tables visible in LiveEdit** (parts hidden by the Win32 editor are shown on first open, view framed on the table) | `src/ui/live/EditorUI.cpp` | Fixes a behaviour also present in upstream 10.9.0 LiveEdit; tested on 2 tables |
| Top band for the backglass on a single screen, cabinet "fit whole table" | `player.cpp`, `ViewSetup.cpp` | Works on PC |
| Raspberry Pi build script | `scripts/vpcommunity/raspberry/` | **Written, not tested** (no Raspberry available yet) |
| "Record" step for parts animated by the table script | — | **Not started** (see [ROADMAP.md](ROADMAP.md)) |

**What this fork does *not* claim:** "Linux support" is not ours. Official VPX already builds and runs on Linux
(standalone). What we add is the 2D export/player and a few LiveEdit fixes. We only built and tested on **one Linux
PC** (Linux Mint 22.3, x86_64) and on **one Android phone**.

## Download

- **Linux x86_64 build**: see [Releases](../../releases). It is a portable folder: extract and run.
- **Source**: this repository, branch `vpcommunity` (the `master` branch is the unchanged upstream).

## Quick start (Linux)

```bash
tar -xzf VPCommunity-*-linux-x64.tar.gz && cd VPCommunity-*-linux-x64
./editor.sh my_table.vpx          # LiveEdit editor with the "Export 2D" menu
./export_2d.sh my_table.vpx work  # or bake from the command line (all steps)
STEP=esporta ./export_2d.sh my_table.vpx work   # check and write my_table_2d/ next to the table
./play_2d.sh my_table.vpx         # play the 2D version
```

In the editor: **Export 2D → Screen & Framing...** to choose the device and the framing, **Save preferences**, then
**Bake all steps** and **Check & Export 2D**. The result is a folder `<table>_2d` next to the `.vpx`: copy both to the
small device and run VPX with `Play2DMode = 2`.

Requirements of the binary: a 64-bit Linux with OpenGL/Vulkan drivers (tested only on Linux Mint 22.3 / Ubuntu 24.04
base). Build it yourself: [BUILD.md](BUILD.md).

## Our vision

1. **2D for cheap hardware.** Raspberry Pi 4 and newer, Orange Pi and similar boards, small vertical 7-8" displays,
   compact cabinets. Bake on a PC, play on a small board.
2. **Keep the behaviour, not just a picture.** Physics, rules and script stay real VPX; only the drawing changes.
   Parts animated by the script are the hard part (see the roadmap).
3. **Linux as a development environment**: create and edit tables with the LiveEdit editor without Windows.
4. **A bridge to [Pinball Editor 2D](https://github.com/tm1992v-commits/pinball-editor-2d)**, our separate GPL editor
   for 2D pinball games: one day, import a baked VPX table into it, and rebuild there what cannot be transferred.
   *This is only an idea today; no code exists for it.*

5. **Back to official VPX.** Our biggest hope is that the VPX developers, or anyone in the community, find
   something useful here and bring it into official Visual Pinball X, improved and tested in their own way. Take
   the code, the ideas, or just the measurements: that is why it is public.

## Why we could not finish everything

We are not a team of professional developers. VPX is a large and old code base with many dependencies; every
change must keep the original physics and tables working; each table uses its own tricks in the script; testing needs
real hardware; and one person has to do development, testing, documentation and releases at the same time. So we stop
at a working base and open it to everyone. **The project is not abandoned: it needs a community to grow.**

## What we are looking for

Not only C++ experts. Anyone who wants to help:

- **Developers**: C++, Linux, rendering (bgfx), physics, optimization, build systems, ARM boards.
- **VPX experts**: table authors, script experts, people who know how tables move toys and targets from the script.
- **Testers**: different Linux distributions, different tables, Raspberry Pi / Orange Pi owners, performance tests.
- **Docs and community**: guides, translations (the code uses some Italian names, see [ARCHITECTURE.md](ARCHITECTURE.md)),
  bug reports and ideas.

Good first tasks are listed in [ROADMAP.md](ROADMAP.md#good-first-tasks). How to contribute: [CONTRIBUTING.md](CONTRIBUTING.md).
There is no pay, no funding and no company behind this: it is a community initiative.

## Known problems

See [ROADMAP.md](ROADMAP.md#known-problems). In short: parts shown/moved only by the table script are not baked;
only tall 9:20-like screens are well tested; the Export 2D menu uses Linux shell commands (not ported to Windows);
the Android package of this exact version was not rebuilt.

## License

- Visual Pinball X is **not** entirely GPL: see [LICENSE](LICENSE). Files whose first line is `// license:GPLv3+` are
  GPLv3 or later; other files remain under the older VPX license, which **forbids commercial use**.
- **All VPCommunity changes are GPL-3.0-or-later.** Every C++ file we added, and every one we changed, starts with
  `// license:GPLv3+`, with one exception: `src/core/Settings_properties.inl` (a list of settings with no license
  line, included by the code), where we only added the Export 2D settings. Like the rest of that file, those lines
  follow the license of official VPX.
- Third-party libraries keep their own licenses: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- Because of the older VPX license, **builds of this fork must not be sold or used commercially**, exactly like
  official VPX.
- No tables are included. Do not upload copyrighted tables, images or videos to this repository.

## Contacts

- Issues and Discussions on this repository.
- Email: **themeloohgames@gmail.com**

Thank you to the Visual Pinball team and to all the VPX community: this fork exists only because your work is open.
