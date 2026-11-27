# Build VPCommunity on your PC, step by step

*Italiano: [BUILD_STEP_BY_STEP.it.md](BUILD_STEP_BY_STEP.it.md) · Short technical version: [BUILD.md](BUILD.md)*

This guide is for people who have **never compiled a program**. You will turn the source code of this repository into
a program you can start on your PC. You only need to copy and paste commands into a terminal.

**What "compiling" means:** the source code is text written by people (C++). The computer cannot run text: a program
called *compiler* translates it into instructions for your processor. The result is a folder with the program
`VPinballX_BGFX`, ready to start.

## Before you start

- **System:** Linux on a 64-bit PC. We tested **Linux Mint 22.3 / Ubuntu 24.04** only. Other Linux distributions
  probably work but need different package names. Windows, macOS, Raspberry Pi: not covered here (see
  [make/README.md](make/README.md), the official VPX guide for every system).
- **Internet:** needed for the first build (several hundred MB to a few GB are downloaded).
- **Disk space:** keep at least 10 GB free *(our estimate, not measured precisely)*.
- **Time:** the first build can take **from about 1 hour to several hours**, depending on your internet and your PC.
  Later builds are much faster.
- **Your password:** step 1 asks for it once, to install system packages.

## Step 1 – Open a terminal and install the tools

Open the **Terminal** (on Mint/Ubuntu: press `Ctrl` + `Alt` + `T`). Copy these two commands, paste them in the terminal
(`Ctrl` + `Shift` + `V`) and press `Enter`. Type your password when asked (nothing appears while you type: that is
normal) and answer `Y` if asked to confirm.

```bash
sudo apt-get update
```

```bash
sudo apt install git build-essential pkg-config autoconf automake libtool cmake nasm bison curl python3 zlib1g-dev libdrm-dev libgbm-dev libglu1-mesa-dev libegl-dev libgl1-mesa-dev libwayland-dev libwayland-egl-backend-dev libudev-dev libx11-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libxrandr-dev libasound2-dev libpipewire-0.3-dev
```

This is the same list used by official VPX. You do it only once.

## Step 2 – Download the source code

This creates a folder `vpcommunity` in your home folder and downloads the code into it.

```bash
cd ~
git clone -b vpcommunity https://github.com/tm1992v-commits/vpcommunity.git
cd vpcommunity
```

> ⚠️ **The folder path must not contain spaces** (for example `My Projects/vpcommunity` does not work): a space
> breaks one of the libraries in step 3. Your home folder (`~`) is fine.

## Step 3 – Prepare the external libraries (the long step)

VPX uses libraries made by other projects: windows and sound (SDL3), graphics (bgfx), images (FreeImage), real
machine ROM emulation (PinMAME), music and video (FFmpeg) and others. This script downloads the exact versions VPX
needs and compiles them.

```bash
BUILD_TYPE=Release ./platforms/linux-x64/external.sh
```

Many lines will scroll by. **This is the step that takes a long time.** Leave the PC on and do not let it go to sleep.

- **It stops with an error about network, `curl` or `git`?** Your connection dropped. Run the same command again: it
  continues from where it stopped.
- **It stops saying a program or file is missing?** A package from step 1 is missing: run step 1 again and look for
  errors there.

## Step 4 – Compile VPCommunity

```bash
cmake -DCMAKE_BUILD_TYPE=Release -B build
```

```bash
cmake --build build -- -j"$(nproc)"
```

The first command prepares the build, the second one compiles (it uses all the cores of your processor). It takes
from a few minutes to about half an hour. At the end, without red error lines, the program is
`build/VPinballX_BGFX`.

## Step 5 – Add the Export 2D files

```bash
mkdir -p build/export2d
cp scripts/vpcommunity/profiles/*.ini build/export2d/
cp scripts/vpcommunity/*.sh build/
```

These are the default settings of the Export 2D menu and three small start scripts.

## Step 6 – Try it

All commands from the `build` folder:

```bash
cd build
```

**Play the VPX example table in normal 3D** (it is included in VPX):

```bash
./VPinballX_BGFX -play assets/exampleTable.vpz
```

**Open the editor with the Export 2D menu:**

```bash
./editor.sh assets/exampleTable.vpz
```

In the editor: **Export 2D → Screen & Framing...** to choose the screen, **Save preferences**, then **Bake all
steps** and **Check & Export 2D**. The editor writes a folder `exampleTable_2d` next to the table.

**Play the 2D version:**

```bash
./play_2d.sh assets/exampleTable.vpz
```

Main keys in VPX: `Left Shift` / `Right Shift` = flippers, `Enter` = plunger, `5` = insert coin, `1` = start,
`Esc` = menu / quit.

> Tip: to keep the example table untouched, copy it somewhere else first (for example
> `cp -r assets/exampleTable.vpz ~/`) and use that copy.

## Later: update to a newer version

When the repository gets new changes:

```bash
cd ~/vpcommunity
git pull
cmake --build build -- -j"$(nproc)"
cp scripts/vpcommunity/profiles/*.ini build/export2d/
cp scripts/vpcommunity/*.sh build/
```

Step 3 is needed again only if the libraries change; if the build fails after an update, run step 3 again.

## Something went wrong?

- Copy the **last 20-30 lines** of the terminal and open an issue or a Discussion on this repository: say which
  step, which Linux and which PC.
- Do not post personal paths or data you do not want to share (the terminal may show your user name).
