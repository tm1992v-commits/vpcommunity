#!/bin/bash
# Builds VPCommunity for Raspberry Pi ON the Raspberry (Raspberry Pi OS 64 bit, Bookworm or newer), with the same
# steps as the official VPX "rpi" build (.github/workflows/vpinball.yml). NOT TESTED YET: no Raspberry was available.
# Usage: ./build_rpi.sh /path/to/vpcommunity     Time: the external libraries take hours the first time.
set -e
SRC="$(realpath "${1:?source folder}")"
[ "$(uname -m)" = "aarch64" ] || { echo "Run it on a 64 bit Raspberry (aarch64), not here: $(uname -m)"; exit 1; }
RAM_MB=$(awk '/MemTotal/ {print int($2/1024)}' /proc/meminfo)
if [ "$RAM_MB" -lt 3500 ]; then
  echo "RAM ${RAM_MB} MB: swap is needed. Once: sudo dphys-swapfile swapoff; sudo sed -i 's/^CONF_SWAPSIZE=.*/CONF_SWAPSIZE=4096/' /etc/dphys-swapfile; sudo dphys-swapfile setup; sudo dphys-swapfile swapon"
  JOBS=1
else
  JOBS=$(nproc)
fi
sudo apt-get update
sudo apt install -y cmake nasm bison zlib1g-dev libdrm-dev libgbm-dev libglu1-mesa-dev libegl-dev libgl1-mesa-dev libwayland-dev libwayland-egl-backend-dev libudev-dev libx11-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libxrandr-dev libasound2-dev libgpiod-dev
cd "$SRC"
BUILD_TYPE=Release NUM_PROCS=$JOBS ./platforms/linux-aarch64/external.sh
cmake -DRENDERER=BGFX -DPLATFORM=linux -DARCH=aarch64 -DCMAKE_BUILD_TYPE=Release -DBUILD_RPI=ON -B build/rpi
cmake --build build/rpi -- -j$JOBS
mkdir -p build/rpi/export2d && cp scripts/vpcommunity/profiles/*.ini build/rpi/export2d/
cp scripts/vpcommunity/*.sh build/rpi/
echo "Ready: $SRC/build/rpi/VPinballX_BGFX  (play: ./play_2d.sh table.vpx --fullscreen)"
