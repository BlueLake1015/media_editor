#!/usr/bin/env bash
# Builds a folder and a .tar.gz with the program and the FFmpeg of deps/ that run on Ubuntu 24.04
# or later (or another distribution of that age) with Qt 6 and libVLC installed.
#
#   scripts/package_linux.sh [output directory]      default: dist
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=$(realpath -m "${1:-$root/dist}")/XvMediaEditor-linux64
[ -d "$root/deps/ffmpeg-linux64/lib" ] && [ -d "$root/deps/soundfonts" ] || "$root/scripts/fetch_deps.sh" linux
cmake -S "$root" -B "$root/build-package" -G Ninja -DCMAKE_BUILD_TYPE=Release -DXV_BUILD_TESTS=OFF -DCMAKE_INSTALL_LIBDIR=lib \
  -DFFMPEG_ROOT="$root/deps/ffmpeg-linux64" >/dev/null
cmake --build "$root/build-package"
rm -rf "$out"
cmake --install "$root/build-package" --prefix "$out" >/dev/null
rm -rf "$out/include"
# The libraries with their short names only. Those that they need are found through the RPATH of XvMedia.
for lib in "$root"/deps/ffmpeg-linux64/lib/lib*.so.*; do
  name=$(basename "$lib")
  [[ $name =~ ^lib[a-z]+\.so\.[0-9]+$ ]] && cp -L "$lib" "$out/lib/$name"
done
mkdir -p "$out/licenses"
cp "$root/deps/ffmpeg-linux64/LICENSE.txt" "$out/licenses/FFmpeg-LICENSE.txt"
cat > "$out/README.txt" <<'TEXT'
XvMediaEditor for Linux. Needs Qt 6 and libVLC, and FluidSynth for MIDI files:

  sudo apt install libqt6widgets6 libvlc5 vlc-plugin-base libfluidsynth3

Start it with bin/XvMediaEditor. vlc-plugin-access-extra and vlc-plugin-samba add more sources.
TEXT
tar -C "$(dirname "$out")" -czf "$out.tar.gz" "$(basename "$out")"
echo "Ready: $out.tar.gz"
