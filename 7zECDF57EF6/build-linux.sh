#!/usr/bin/env bash
# Builds Light Host on Linux (Debian/Ubuntu package names; adjust for other distros).
set -euo pipefail
cd "$(dirname "$0")"

if command -v apt-get >/dev/null && [ "${SKIP_DEPS:-0}" != "1" ]; then
  sudo apt-get update
  sudo apt-get install -y build-essential cmake ninja-build git pkg-config \
    libasound2-dev libjack-jackd2-dev libfreetype-dev libfontconfig1-dev \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxcomposite-dev libxext-dev \
    libgl1-mesa-dev
fi

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build build --parallel
echo "Done: $(pwd)/build/LightHost_artefacts/Release/LightHost"
