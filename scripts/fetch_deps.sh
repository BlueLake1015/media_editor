#!/usr/bin/env bash
# Downloads the libraries into deps/: FFmpeg with all encoders, the sound bank for MIDI files, and for
# Windows libVLC and FluidSynth.
#
#   scripts/fetch_deps.sh [linux] [windows]      default: both
#
# FFmpeg comes from github.com/BtbN/FFmpeg-Builds (GPL, shared, release branch 9.1), VLC from
# videolan.org. The downloads are checked against the checksums that are published there. FluidSynth is
# from its releases on GitHub, the sound bank (MIT licence) from MuseScore; their checksums are below.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p deps
ffmpeg=9.1 vlc=3.0.24
builds=https://github.com/BtbN/FFmpeg-Builds/releases/download/latest
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

get() { curl -fSL --retry 3 -o "$tmp/$2" "$1/$2"; }
verify() { (cd "$tmp" && grep -F " $2" "$1" | grep -E "[ *]$2\$" | sha256sum -c -); }

# Address, file, SHA-256
get_fixed() { get "$1" "$2"; echo "$3  $2" | (cd "$tmp" && sha256sum -c -); }

fetch_soundfont() {
  if [ -f deps/soundfonts/MuseScore_General.sf3 ]; then echo "deps/soundfonts is there already"; return; fi
  local from=https://ftp.osuosl.org/pub/musescore/soundfont/MuseScore_General
  get_fixed $from MuseScore_General.sf3 5b85b6c2c61d10b2b91cddd41efcce7b25cd31c8271d511c73afafbef20b6fa3
  get_fixed $from MuseScore_General_License.md 5ad8d737e13c7f01f5b9674872a82a92b4ba253603e8ed14b9db12293550b4b9
  mkdir -p deps/soundfonts
  mv "$tmp"/MuseScore_General* deps/soundfonts/
}

fetch_fluidsynth() {
  if [ -f deps/fluidsynth-win64/libfluidsynth-3.dll ]; then echo "deps/fluidsynth-win64 is there already"; return; fi
  local version=2.6.4
  local name=fluidsynth-v$version-win10-x64-cpp11
  get_fixed https://github.com/FluidSynth/fluidsynth/releases/download/v$version $name.zip c61d0a5df1228b67efed6d7265ca51075153f6d7edb5d38bbb5fc4b806282ac4
  get https://raw.githubusercontent.com/FluidSynth/fluidsynth/v$version LICENSE
  mkdir -p "$tmp/fluidsynth" deps/fluidsynth-win64
  unzip -q "$tmp/$name.zip" -d "$tmp/fluidsynth"
  mv "$tmp/fluidsynth/$name/bin/libfluidsynth-3.dll" "$tmp/fluidsynth/$name/bin/sndfile.dll" deps/fluidsynth-win64/
  mv "$tmp/LICENSE" deps/fluidsynth-win64/FluidSynth-and-libsndfile-LICENSE.txt # both have the LGPL 2.1
}

fetch_ffmpeg() { # name of the archive, target
  if [ -d "deps/$2/include" ]; then echo "deps/$2 is there already"; return; fi
  [ -f "$tmp/checksums.sha256" ] || get $builds checksums.sha256
  get $builds "$1"
  verify checksums.sha256 "$1"
  mkdir -p "$tmp/$2" "deps/$2"
  case $1 in
    *.zip) unzip -q "$tmp/$1" -d "$tmp/$2" ;;
    *) tar -xJf "$tmp/$1" -C "$tmp/$2" ;;
  esac
  mv "$tmp/$2"/*/* "deps/$2/"
}

[ $# -gt 0 ] || set -- linux windows
fetch_soundfont
for system in "$@"; do
  case $system in
    linux) fetch_ffmpeg "ffmpeg-n$ffmpeg-latest-linux64-gpl-shared-$ffmpeg.tar.xz" ffmpeg-linux64 ;;
    windows)
      fetch_ffmpeg "ffmpeg-n$ffmpeg-latest-win64-gpl-shared-$ffmpeg.zip" ffmpeg-win64
      fetch_fluidsynth
      if [ ! -d deps/vlc-$vlc/sdk ]; then # the .zip has no sdk folder
        get https://get.videolan.org/vlc/$vlc/win64 vlc-$vlc-win64.7z
        get https://get.videolan.org/vlc/$vlc/win64 vlc-$vlc-win64.7z.sha256
        verify vlc-$vlc-win64.7z.sha256 vlc-$vlc-win64.7z
        (cd deps && cmake -E tar xf "$tmp/vlc-$vlc-win64.7z")
      fi ;;
    *) sed -n '2,11p' "$0"; exit 2 ;;
  esac
done
echo "Ready: $(ls deps | tr '\n' ' ')"
