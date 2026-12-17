#!/usr/bin/env bash
# Build the fork on Windows from the MSYS2 UCRT64 environment.
#   D:/msys64/usr/bin/bash.exe -lc "/d/Source/Apollo/scripts/build-fork.sh"     (MSYSTEM=UCRT64)
# Uses the official Node 22 from nvm-windows (MSYS2's nodejs crashes; see docs/building.md).
set -euo pipefail
cd "$(dirname "$0")/.."

NODE_DIR="${NODE_DIR:-/c/ProgramData/nvm/v22.17.1}"
export PATH="$NODE_DIR:$PATH"
echo "node $(node --version), npm $(npm --version)"

BUILD_TYPE="${BUILD_TYPE:-Release}"
if [ ! -f build/build.ninja ]; then
  cmake -B build -G Ninja -S . -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
fi
ninja -C build "$@"
