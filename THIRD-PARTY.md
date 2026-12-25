# Parts by others

fsengine itself is under the GNU General Public License, version 3 (see `LICENSE`). It uses:

## FFmpeg

The four libraries `avcodec`, `avformat`, `avutil` and `swresample` come from [FFmpeg](https://ffmpeg.org), unchanged, under the GNU
Lesser General Public License, version 3 (`FFMPEG-LICENSE.txt` beside the program). They are separate files, so they can be replaced by
other builds of the same version.

* Used: the build `ffmpeg-n8.1-latest-win64-lgpl-shared` of 31 October 2026 by BtbN, FFmpeg version `n8.1.3-27-g8dca1586f4`
* Source: https://github.com/FFmpeg/FFmpeg, commit `8dca1586f4`
* How it was built, and the libraries by others inside it: https://github.com/BtbN/FFmpeg-Builds

## JSON for Modern C++ 3.12.0

https://github.com/nlohmann/json, compiled into the program, under the MIT licence:

> Copyright (c) 2013-2025 Niels Lohmann
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the
> "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish,
> distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to
> the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
> MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
> ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH
> THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
