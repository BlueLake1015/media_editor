#!/usr/bin/env bash
# Downloads the libraries into deps/: FFmpeg with all encoders, and libVLC for Windows.
#
#   scripts/fetch_deps.sh [linux] [windows]      default: both
#
# FFmpeg comes from github.com/BtbN/FFmpeg-Builds (GPL, shared, release branch 9.1), VLC from
# videolan.org. The downloads are checked against the checksums that are published there.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p deps
ffmpeg=9.1 vlc=3.0.24
builds=https://github.com/BtbN/FFmpeg-Builds/releases/download/latest
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

get() { curl -fSL --retry 3 -o "$tmp/$2" "$1/$2"; }
verify() { (cd "$tmp" && grep -F " $2" "$1" | grep -E "[ *]$2\$" | sha256sum -c -); }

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
for system in "$@"; do
  case $system in
    linux) fetch_ffmpeg "ffmpeg-n$ffmpeg-latest-linux64-gpl-shared-$ffmpeg.tar.xz" ffmpeg-linux64 ;;
    windows)
      fetch_ffmpeg "ffmpeg-n$ffmpeg-latest-win64-gpl-shared-$ffmpeg.zip" ffmpeg-win64
      if [ ! -d deps/vlc-$vlc/sdk ]; then # the .zip has no sdk folder
        get https://get.videolan.org/vlc/$vlc/win64 vlc-$vlc-win64.7z
        get https://get.videolan.org/vlc/$vlc/win64 vlc-$vlc-win64.7z.sha256
        verify vlc-$vlc-win64.7z.sha256 vlc-$vlc-win64.7z
        (cd deps && cmake -E tar xf "$tmp/vlc-$vlc-win64.7z")
      fi ;;
    *) sed -n '2,8p' "$0"; exit 2 ;;
  esac
done
echo "Ready: $(ls deps | tr '\n' ' ')"
