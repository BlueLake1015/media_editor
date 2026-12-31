# XvMediaEditor

Converts, edits and merges video and audio files on Windows and Linux. Built on FFmpeg, libVLC
and Qt 6.

![XvMediaEditor with a cropped video and a logo](docs/screenshot.jpg)

- **`XvMedia`** - the library that does the work. C++20, no Qt. Usable in other programs.
- **`XvMediaEditor`** - the Qt application.

## What it does

| | |
|---|---|
| **Convert** | Any source into any container and codec. 58 presets for the usual purposes (web, editing, DVD, Blu-ray, broadcast, archive, old devices, GIF, audio), 40 containers with the codecs that belong in them, and with *Also show rare formats and codecs* everything else that FFmpeg writes. Containers can also be changed without encoding again. |
| **Edit** | Crop with the mouse or in pixels, resize (keep shape, black borders, fill, stretch), logo with position, size and opacity. The preview is made by the same filters as the file. |
| **Merge** | *Join*: one after another, even if size, frame rate, codec or channels differ. *Combine*: the video of one file with the sound or subtitles of others. |
| **Record** | The screen, cameras, microphones and what the computer plays, several at the same time and in sync, with a live picture, cropping, logo and pauses. Also live streams and other sources without an end. *Stop and save* ends the file where it is and keeps it; this works for everything else, too. |
| **Listen** | Music, MIDI files and other sources without video can be played before they are converted. |
| **Encoding** | Quality or bit rate, two passes, speed, tune, profile, level, pixel format, GOP, B-frames, peak rate, frame rate, sample rate, channels, and every option of the encoder as `name=value`. Own presets can be saved. |

A phone's rotation, interlaced video, non-square pixels and HDR are taken care of: HDR stays in 10 bit
formats and is converted to normal brightness for 8 bit ones. Audio tracks, subtitles, chapters, covers and
titles are taken over as far as the new container can hold them; what had to be left out is reported.

### What can be opened

FFmpeg opens a source if it can. libVLC does the rest: archives (ZIP, RAR, 7z), Blu-ray, audio CDs,
SMB, NFS and other network sources, playlists and whatever else VLC plays. It hands the original data on in
a Matroska stream, so that quality is not lost and copying works here, too. An archive, playlist or disc
is replaced by its entries.
MIDI files (`.mid`, `.kar`, `.rmi`) contain notes instead of sound. FluidSynth plays them with the instruments of a
sound bank; that of MuseScore is included, and the tab *Tracks* takes any other one (`.sf2`, `.sf3`).
Raw video (`.yuv`) is nothing but pixels, so the file does not tell the size and the format of its pictures. They are taken
from the name (`clip_1920x1080_50fps_nv12.yuv`), and what it leaves out is found by trying which size and format let
neighbouring points match. That can fail, for example if the pictures are black; the tab *Tracks* shows what was found and
takes other values. Files that are written as `.yuv` get such a name.
Teletext is only kept when the result is an MPEG transport stream.

Subtitles that are not in UTF-8 are taken for Windows-1252. The tab *Tracks* offers other encodings (Cyrillic,
Greek, Chinese, Japanese, ...) and shows some lines, so that wrong letters are noticed before the conversion.

Recording: a screen is taken with GDI on Windows and X11 on Linux, where a Wayland session does not allow it. Cameras
come through DirectShow and Video4Linux, sound through DirectShow, WASAPI and PulseAudio or PipeWire. Each sound gets
its own track. If no speed is chosen, H.264 and H.265 are encoded with `veryfast`, so that the computer keeps up.

With sources that only libVLC opens, up to 0.2 s of sound can be missing at the very end, and the preview
shows a key frame near the chosen time. DVDs are read by FFmpeg if it has the `dvdvideo` demuxer; otherwise libVLC leaves
out the last half second of a title. Encrypted discs need libdvdcss or libaacs.

### Encoders

| | |
|---|---|
| H.264, H.265, H.266 | x264, x265, VVenC, Kvazaar, OpenH264 |
| AV1, VP9, VP8 | SVT-AV1, libaom, rav1e, libvpx |
| Graphics cards | NVIDIA NVENC, Intel Quick Sync, AMD AMF, VA-API, Media Foundation. Each is tried when the program starts and only offered if it works. |
| Editing | ProRes, DNxHR, CineForm, APV, MPEG-2 422, DV, JPEG 2000 |
| Lossless | FFV1, Ut Video, Huffyuv, FLAC, ALAC, WavPack, PCM |
| Audio | AAC, Opus, MP3 (LAME), Vorbis, AC-3, E-AC-3, TrueHD, DTS, MP2, WMA, AMR |

FFmpeg's libavformat writes all containers.

## Build

### Linux

Ubuntu 24.04 or later. `fetch_deps.sh` downloads FFmpeg 9.1 with all encoders into `deps/`. Without it the
FFmpeg of the system is used, which has to be 6.1 or later and has fewer and older encoders.

```bash
sudo apt install build-essential cmake ninja-build pkg-config qt6-base-dev libgl-dev libvlc-dev vlc-plugin-base libfluidsynth3
scripts/fetch_deps.sh linux        # or: libavcodec-dev libavformat-dev libavfilter-dev libswscale-dev libswresample-dev
cmake --preset release
cmake --build --preset release
build/bin/XvMediaEditor
```

`scripts/package_linux.sh` makes `dist/XvMediaEditor-linux64.tar.gz`, which brings its own FFmpeg.

### Windows, Visual Studio 2022 or 2026

Open `XvMediaEditor_vs2022.sln` or `XvMediaEditor_vs2026.sln` and build. Neither CMake nor an extension for Qt is
needed. These libraries have to be there; `scripts/fetch_deps.sh windows` (Git Bash with CMake, or Linux) downloads all
but Qt:

| Library | Expected in | Property |
|---|---|---|
| Qt 6 for MSVC, x64 | `C:\Qt\6.8.3\msvc2022_64` | `XvQtDir` |
| FFmpeg, "gpl-shared" build | `deps\ffmpeg-win64` | `XvFFmpegDir` |
| libVLC: the unpacked `vlc-3.0.24-win64.7z` of videolan.org (the `.zip` has no `sdk`) | `deps\vlc-3.0.24` | `XvVlcDir` |
| FluidSynth, for MIDI files | `deps\fluidsynth-win64` | `XvFluidSynthDir` |
| A sound bank, for MIDI files | `deps\soundfonts` | `XvSoundFontDir` |

For other places set environment variables with the names of the properties, or write them into `vs\local.props`,
which git ignores. The result is in `out\vs2022\Release` or `out\vs2026\Release` and runs from there.

```bat
powershell -ExecutionPolicy Bypass -File scripts\build_windows.ps1 -Studio 2022 -Package
```

builds from the command line and makes `dist\XvMediaEditor-win64.zip`, which runs without installation.

The projects in `vs\` are made from the CMake files: after adding or removing a source file run
`python scripts/gen_vs_projects.py`. The test `vs_projects` notices if that was forgotten.

### CMake options

| Option | Default | |
|---|---|---|
| `XV_BUILD_APP` | `ON` | `OFF`: only the library, without Qt |
| `XV_WITH_LIBVLC` | `ON` | `OFF`: only what FFmpeg opens |
| `XV_SYSTEM_FFMPEG` | `OFF` | The installed FFmpeg even if `deps/` has one |
| `FFMPEG_ROOT`, `LIBVLC_ROOT` | | Other places |

## Using the library

```cpp
#include <XvMedia/XvCatalog.h>
#include <XvMedia/XvTranscoder.h>

XvJob job;
job.output = XvCatalog::preset("mp4-h265")->settings;
job.output.video.quality = 22;
job.outputPath = "result.mp4";

XvInput input;
input.url = "holiday.mov";
input.edit.crop = {0, 140, 1920, 800};
input.edit.logo = {.path = "logo.png", .x = 0.97, .y = 0.04, .width = 0.12, .opacity = 0.8};
job.inputs = {input}; // several are joined

XvTranscoder transcoder(job);
if (transcoder.run([](const XvProgress &p) { std::printf("%.0f %%\n", p.fraction * 100); }) != XvResult::Done)
    std::puts(transcoder.error().c_str());
```

| | |
|---|---|
| [XvTranscoder.h](media/include/XvMedia/XvTranscoder.h) | Jobs: inputs, merging, progress, cancelling, ending early |
| [XvSettings.h](media/include/XvMedia/XvSettings.h) | Edits and all encoding parameters |
| [XvCatalog.h](media/include/XvMedia/XvCatalog.h) | Containers, encoders with their parameters, presets |
| [XvCapture.h](media/include/XvMedia/XvCapture.h) | Screens, cameras and microphones |
| [XvMidi.h](media/include/XvMedia/XvMidi.h), [XvPlayer.h](media/include/XvMedia/XvPlayer.h) | Sound bank for MIDI files, listening to a file |
| [XvMediaInfo.h](media/include/XvMedia/XvMediaInfo.h), [XvPreview.h](media/include/XvMedia/XvPreview.h) | What a file contains, single pictures |

How a file is made (one thread per box; [XvTranscoder.cpp](media/src/XvTranscoder.cpp)):

```
reader ──┬─ video packets ─> decoder + filters ─ frames ─> encoder ─┬─> muxer
         ├─ audio packets ─> decoder + filters + encoder ───────────┤   (one per track)
         └─ copied tracks and subtitles ────────────────────────────┘
```

To add an encoder, container or preset, add a line to [XvCatalogTables.h](media/src/XvCatalogTables.h) or
[XvPresets.cpp](media/src/XvPresets.cpp); the application shows it by itself.

`XV_LOG=info` prints what happens, for example the filters and why an encoder is not offered.

## Tests

```bash
ctest --test-dir build -j 8          # needs ffmpeg and zip; about a minute
tests/sanitizers.sh                  # ThreadSanitizer, AddressSanitizer, UBSan
```

On Windows `build_windows.ps1 -Clips <folder>` runs the same tests with the clips of `tests/make_media.sh`. The
clips carry their frame number in the picture, so the tests check which frames arrive and in which order. Every
preset and every pair of container and encoder is converted once.

## Licences

The FFmpeg of `fetch_deps.sh` contains x264, x265 and other parts under the GPL (version 3), and so do some of VLC's
plugins. A package with them can only be passed on under the terms of the GPL. With an LGPL build of FFmpeg
(`FFMPEG_ROOT`) and without these plugins, the LGPL of Qt, FFmpeg and libVLC applies. H.264, H.265, H.266 and AAC are
covered by patents in some countries. FluidSynth and libsndfile are under the LGPL 2.1, the sound bank
MuseScore_General under the MIT licence.
