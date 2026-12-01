# Building VPCommunity

VPCommunity uses the **unchanged VPX build system** (CMake + `platforms/<platform>/external.sh`). Upstream
instructions for every platform: [make/README.md](make/README.md). This page describes the build we actually ran.
New to compiling? Read the [step-by-step guide](BUILD_STEP_BY_STEP.md) ([italiano](BUILD_STEP_BY_STEP.it.md)).

## Linux x86_64 (verified)

Verified on **Linux Mint 22.3 (Ubuntu 24.04 base), x86_64, GCC 13.3.0, CMake 3.28.3**, November 2026.

### 1. System packages

The list used by the official VPX Linux CI (`.github/workflows/vpinball.yml`):

```bash
sudo apt-get update
sudo apt install cmake nasm bison zlib1g-dev libdrm-dev libgbm-dev libglu1-mesa-dev libegl-dev libgl1-mesa-dev libwayland-dev libwayland-egl-backend-dev libudev-dev libx11-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libxrandr-dev libasound2-dev libpipewire-0.3-dev
```

You also need `git`, `build-essential`, `curl` and `python3`.

### 2. Get the source

```bash
git clone -b vpcommunity https://github.com/tm1992v-commits/vpcommunity.git
cd vpcommunity
```

> **Use a path without spaces.** A space in the folder path breaks the link step of libtiff during step 3.

### 3. External libraries (downloaded and built from source, once)

```bash
BUILD_TYPE=Release ./platforms/linux-x64/external.sh
```

This downloads and builds SDL3, bgfx, FreeImage, PinMAME, FFmpeg, OpenXR and the other libraries listed in
`platforms/config.sh`. It takes a long time (tens of minutes to hours) and needs network access. If it stops on a
network error, run it again.

### 4. Build

```bash
cmake -DCMAKE_BUILD_TYPE=Release -B build
cmake --build build -- -j"$(nproc)"
```

The program is `build/VPinballX_BGFX`, with its libraries, `assets/`, `scripts/` and `plugins/` next to it.

### 5. VPCommunity files next to the program

The editor's *Export 2D* menu needs its base profile in `<program>/export2d/`:

```bash
mkdir -p build/export2d
cp scripts/vpcommunity/profiles/*.ini build/export2d/
cp scripts/vpcommunity/*.sh build/
```

### 6. Tests

```bash
cmake --build build --target vpx-test
cd build && ./vpx-test --test-case-exclude="*[render]*"
```

These are the upstream VPX tests. There are **no automated tests for Export 2D / Play2D yet** (a good first task).

### 7. Package as a portable folder (optional)

```bash
cd build
mkdir -p ../VPCommunity-linux-x64
rsync -a --exclude CMakeFiles --exclude gen --exclude '*.cmake' --exclude CMakeCache.txt --exclude Makefile \
  --exclude 'vpx-test' --exclude 'test-assets' ./ ../VPCommunity-linux-x64/
```

## Raspberry Pi (not tested)

`scripts/vpcommunity/raspberry/build_rpi.sh` repeats the official VPX "rpi" build on the board itself
(`-DBUILD_RPI=ON`, `platforms/linux-aarch64/external.sh`). **It was never run**: we had no Raspberry. With 1 GB of
RAM it needs swap and many hours. A faster route is the official GitHub Actions workflow, which already builds the
`rpi` target (enable Actions on your fork).

## Android (built once, older version)

An APK of an older state of this branch (before the Screen & Framing panel) was built with the upstream Android
build (`platforms/android-arm64-v8a/external.sh`, then the Gradle project in `apps/android`) and tested on a
Redmi Note 11. The current version was **not** rebuilt for Android (see [ROADMAP.md](ROADMAP.md)). Follow the
upstream instructions in [make/README.md](make/README.md) and [docs/Mobile.md](docs/Mobile.md).

## Windows, macOS, iOS

Not built by us. The Export 2D C++ code is platform independent, but the editor's *Export 2D* menu starts the bake
with POSIX shell commands (`timeout`, redirections), so it needs porting on Windows.
