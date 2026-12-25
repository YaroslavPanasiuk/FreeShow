# fsengine

A video engine for [FreeShow](https://github.com/ChurchApps/FreeShow) on Windows. FreeShow draws everything in web pages, videos too. With
this engine a small native program (C++, Direct3D 11, FFmpeg) plays the videos of an output and puts FreeShow's page with the text on top.
Each video is decoded once by the graphics card, whatever number of outputs, previews and NDI streams show it.

**Status: experimental.** It is used by a changed version of FreeShow, not by the official one, and has not run in a real service yet.
Tested on one laptop with NVIDIA GTX 1660 Ti and Intel UHD graphics. AMD is chosen like the others but has never been tried.

## What it does

* Several screens at once, each at its own refresh rate, and outputs without a screen for NDI
* H.264, HEVC, VP9 and AV1, as far as the graphics card decodes them; 8 bits, and 10 bits for HEVC, VP9 and AV1
* Fades, looping without a gap, soft loops, start and end, speed, jumps, pause
* Fit, flip, position, blurred bars and FreeShow's filters, with the colours Chromium shows
* Small pictures for FreeShow's previews, finished pictures for NDI
* Reads files up to 32 MB ahead, so that a network drive may pause

What it cannot play it refuses, and FreeShow shows it as it would without the engine: HDR, video with transparency, and what the graphics
card cannot decode, such as H.264 with 10 bits. It plays no sound, that stays with FreeShow. Other transitions than fades, blend modes, subtitles, recording,
streaming, OMT and SDI are missing.

## When something fails

FreeShow asks the engine every second whether everything still moves. An engine that hangs is ended and started again. So is one that lost
its graphics device, for example because the driver was reset: then it ends by itself with code 6. In the meantime FreeShow's own windows
show the videos. The exit codes are listed in `src/main.cpp`.

## Building

Needed: Windows 10 or 11 (64 bits), the Visual Studio Build Tools with C++, a Windows SDK, and a shared FFmpeg 8 build under the LGPL
(such as `ffmpeg-n8.1-latest-win64-lgpl-shared` from [BtbN](https://github.com/BtbN/FFmpeg-Builds/releases)) unpacked to
`../tools/ffmpeg-lgpl`, or anywhere else with `-DFFMPEG=<folder>` for CMake.

```powershell
./build.ps1            # builds and tests
./build.ps1 -NoTest    # builds only: build/fsengine.exe
```

`fsengine.exe` needs the four FFmpeg libraries next to it. The folder `build/package` holds them all together with the licence texts: this
is what belongs into an installer. Microsoft's C++ runtime is inside `fsengine.exe`. Its DLLs must not be passed on beside a GPL program.

## Tests

They need clips that are not part of this repository, made once with `bash tests/make-clips.sh ../test-media`, and `ffmpeg` in the `PATH`. Every test
runs on an NVIDIA, an Intel and an AMD card; a card that the PC does not have counts as skipped. The output tests open a window on the
first screen for some seconds. When [osr-capture](https://github.com/schplay/osr-capture) lies in `../osr-capture`, its test for PCs with
two graphics cards is built and run, too.

One test by its name, or all of one kind: `./build.ps1 -Only '^decoder_'`

## Trying it

On its own, on the first screen for ten seconds:

```powershell
build/fsengine.exe --file C:\path\to\video.mp4 --max-seconds 10
```

With FreeShow it is started through the setting in Settings > Outputs, or for tests by the environment variable `FS_ENGINE` with the path
of `fsengine.exe`. They talk through a named pipe, one JSON object per line; the messages are described in `src/scene.h`.

## Licence

Copyright (C) 2026 YaroslavPanasiuk. GNU General Public License, version 3, the same as FreeShow; the text is in `LICENSE`. There is no
warranty.

Parts by others, FFmpeg (LGPL) and JSON for Modern C++ (MIT), are listed in `THIRD-PARTY.md`.
