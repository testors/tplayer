<p align="center">
  <img src="resources/icons/tplayer.png" width="128" height="128" alt="TPlayer icon">
</p>

<h1 align="center">TPlayer</h1>

<p align="center">A video player for frame-by-frame analysis on macOS · Windows · Linux</p>

<p align="center">
  <img src="docs/screenshot.webp" width="840" alt="TPlayer paused at frame 130 of a sunset landscape video, with the frame OSD, the bottom controller and the frame info sidebar shown">
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#download">Download</a> ·
  <a href="#building">Building</a> ·
  <a href="#window-and-controls">Window and controls</a> ·
  <a href="#keyboard-shortcuts">Shortcuts</a> ·
  <a href="#how-it-works">How it works</a> ·
  <a href="#verification-tool">Verification</a> ·
  <a href="#repository-layout">Repository layout</a>
</p>

TPlayer is a cross-platform video player built for stepping one frame at a time, forward and backward, exactly and fast.
It targets two problems you run into with ordinary players (IINA, mpv and others).

| Problem | Ordinary players | TPlayer |
|---|---|---|
| Moving to a position that is not a keyframe jumps to a nearby keyframe, or the picture does not change | Time-based seeking that snaps to keyframes | Scans every packet to build an **exact frame-number index**, and moves by frame number only |
| Stepping back one frame lags | Every step does "seek to the previous keyframe → decode up to N-1 → throw the rest away" (cost grows with GOP length) | **Caches every frame** of a GOP once it is decoded, and **decodes the previous GOP ahead** in the direction you are moving |

The macOS, Windows and Linux versions all build from the same C++ and wxWidgets code, and for a given video
**every frame shows the same picture** on every platform.

## Features

- **Exact frame navigation**: frames are looked up in the index, never computed from time. This stays exact with VFR,
  edit lists (trimmed MP4), open GOP and files with duplicate pts.
- **Fast backward stepping**: once a GOP is decoded, every frame in it shows instantly in either direction. Holding a key
  only moves on after the current frame has been shown, so no frame is ever skipped.
- **Step by drawing**: in animation on twos and threes, skips the frames that repeat the same drawing and goes to the next or
  previous drawing.
- **Frame info sidebar**: picture type (I/P/B), pts, frame interval, packet size and position, the **raw decoder output values**
  (Y/Cb/Cr) of the pixel under the mouse, the range of frames a subtitle cue is shown on, cache state, file and stream info.
- **Pixel-exact zoom**: 1×–8× nearest-neighbor zoom, zooming around the pointer, and sizing the window to 50%/100%/200% of the video.
- **Frame export**: copy the current frame's image or info, save as PNG (16-bit PNG for 10-bit sources).
- **Audio**: pitch-corrected 0.25×–4× speed, sample-accurate sync to the video, output device latency compensation,
  audio delay adjustment in 0.1 s steps.
- **Subtitles**: the same libass rendering as IINA and mpv; SRT, ASS, SMI, WebVTT, PGS, VobSub and more; automatic
  character encoding detection; frame-accurate display.
- **Batch encoding**: H.264, HEVC, AV1, ProRes and PNG sequences, with an all-intra option. Every frame and timestamp of the
  source is preserved.

## Download

Get the file for your operating system from [Releases](https://github.com/testors/tplayer/releases). The builds are not
code-signed, so the operating system warns you the first time you run TPlayer.

| OS | File | Installing and first run |
| --- | --- | --- |
| macOS 15 or later (Apple Silicon) | `TPlayer-<version>-macos-arm64.zip` | Unzip it and move `TPlayer.app` to Applications. If it will not open, click "Open Anyway" in System Settings → Privacy & Security. |
| Windows 10 or later (x64) | `TPlayer-<version>-windows-x64.zip` | Unzip it and run `TPlayer.exe` (no installer). If a "Windows protected your PC" window appears, click "More info" → "Run anyway". |
| Linux (x86_64) | `TPlayer-<version>-linux-x86_64.AppImage` | Make it executable with `chmod +x` and run it. Works on distributions with glibc 2.39 or later, such as Ubuntu 24.04 and newer. Without FUSE, add `--appimage-extract-and-run`. |

Each package includes ffmpeg for batch encoding. The versions, licenses and source locations of the bundled libraries and
programs are listed in each package's `…-THIRD-PARTY.txt` (also included inside the package as `THIRD-PARTY.txt`).

### Making a release

Bump `project(TPlayer VERSION x.y.z)` in `CMakeLists.txt`, commit, and push a tag with the same version.
On every push, CI (`.github/workflows/ci.yml`) builds the macOS (`macos-15` runner, Homebrew), Windows (cross-built on Ubuntu)
and Linux (Ubuntu 24.04, AppImage) packages and their `THIRD-PARTY.txt` files, and runs `tplayer-verify --quick` on test videos
made with the bundled ffmpeg. The Windows package is launched on a real Windows runner and the Linux AppImage under Xvfb;
each opens a video and steps through frames. When the tag is `v<version>`, the three packages are uploaded as a GitHub release.

```bash
git tag v2.0.0 && git push origin v2.0.0
```

## Building

Requirements: CMake 3.21 or later, Ninja, wxWidgets 3.2 or later (core, base, gl; 3.3 recommended), OpenGL,
FFmpeg (avformat avcodec avutil swscale swresample avfilter), libass, zlib, pkg-config. Linux also needs the GTK 3 development packages.

### macOS

```bash
brew install cmake ninja wxwidgets ffmpeg libass pkg-config
cmake -S . -B build -G Ninja && cmake --build build
open build/TPlayer.app        # for development (links to the Homebrew libraries)
scripts/build-mac.sh          # build/dist/TPlayer.app: a self-contained app with wxWidgets, FFmpeg and the ffmpeg tool
                              #   + build/dist/TPlayer-<version>-macos-arm64.zip
```

TPlayer targets macOS 15 or later (`CMAKE_OSX_DEPLOYMENT_TARGET`, `LSMinimumSystemVersion` in Info.plist).
Homebrew libraries are built for the macOS version of the Mac they were installed on, so a bundle made on a newer macOS
only runs on that version or later. `build-mac.sh` checks every binary in the bundle, sets the minimum version in
Info.plist to the real value, and warns about it (an error in CI).

The bundle ID is `local.tplayer.TPlayer` (change it with the CMake option `TPLAYER_BUNDLE_ID`).

### Linux (Debian/Ubuntu)

```bash
sudo apt install cmake ninja-build pkg-config libwxgtk3.2-dev libwxgtk-gl3.2-dev libgtk-3-dev \
    libgl-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev libavfilter-dev \
    libass-dev zlib1g-dev libasound2-dev libpulse-dev
cmake -S . -B build -G Ninja && cmake --build build
build/TPlayer video.mp4
scripts/build-appimage.sh     # build/TPlayer-<version>-linux-<arch>.AppImage (needs the ffmpeg package, dpkg, curl)
```

Ubuntu 24.04 has no `libwxgtk-gl3.2-dev` (it is part of `libwxgtk3.2-dev`). Leave it out of the list.

The AppImage uses linuxdeploy and its GTK plugin to bundle TPlayer, the ffmpeg tool and the libraries both use (except the
base system libraries), together with those packages' copyright files and `THIRD-PARTY.txt`. It runs on the glibc of the
build system or later.

You can build in a container (Debian trixie: wxWidgets 3.2, FFmpeg 7.1), run the verification tool, then launch the app
automatically under Xvfb and take screenshots.

```bash
docker build -f docker/linux-dev.Dockerfile -t tplayer-linux-dev .
docker run --rm -v $PWD:/src:ro -v $OUT:/out -v $MEDIA:/media:ro tplayer-linux-dev /src/scripts/test-linux.sh
```

The release AppImage is built on CI's Ubuntu 24.04 runner and checked by running it under Xvfb.

### Windows

Windows x64 builds are cross-compiled on macOS or Linux (llvm-mingw + MSYS2 CLANG64 packages: wxWidgets 3.3, libass and others).
The first run downloads the tools and packages to `build-windows/cross` and builds FFmpeg from source (needs `nasm` and GNU make).

The package has no DLLs. All libraries (wxWidgets, FFmpeg, libass, FreeType, HarfBuzz, libc++ and others) are linked
statically into the executables, so the three executables (`TPlayer.exe`, `ffmpeg.exe` for batch encoding, and
`tplayer-verify.exe`) load only Windows' own DLLs. Windows Defender holds each executable it has not seen before for a few
seconds the first time it loads, and v2.0.1, which loaded 43 DLLs, took tens of seconds to show its window on first run
(about 3 seconds per new DLL in Defender's performance recording). `build-windows.sh` fails if any executable loads a DLL from MSYS2.

FFmpeg does not come from the MSYS2 package: `scripts/build-ffmpeg-windows.sh` builds it as static libraries with only what
TPlayer needs. The MSYS2 FFmpeg is built with nearly every external library.

- FFmpeg used by TPlayer (LGPL): all built-in decoders and demuxers, libdav1d (AV1), D3D11VA, the PNG encoder (frame export),
  and the audio filters for playback speed. No network, device or other external libraries.
- `ffmpeg.exe` for batch encoding (GPL): a single file with everything built in plus x264, x265, SVT-AV1 and the Media Foundation
  encoders. It runs only while encoding.

`THIRD-PARTY.txt` lists only the libraries that the linker map (`*.exe.map`) shows contributed code (`scripts/linked-libs.py`).

The FFmpeg build goes in `build-windows/cross/ffmpeg` and is rebuilt only when the script, FFmpeg, the compiler or the MSYS2
library versions change.

```bash
scripts/build-windows.sh      # → build-windows/TPlayer-<version>-windows-x64.zip

# or with Docker
docker build -f docker/windows-cross.Dockerfile -t tplayer-windows-cross .
docker run --rm -v $PWD:/src:ro -v $OUT:/out tplayer-windows-cross /src/scripts/build-windows.sh
```

### Icon

The icon is drawn in code. To regenerate it, run `swift scripts/make-icon.swift && scripts/make-icon-assets.sh` on macOS.

## Window and controls

The layout is similar to IINA. A file starts playing as soon as it opens (set "When a file opens" to "Show the first frame" in
Settings to open it paused on the first frame). Only one process runs per user, so files opened from Finder, Explorer or a
file manager go to the running TPlayer.

| Element | Description |
|---|---|
| **Video** | Fills the whole window. Drop a file on the window to open it. |
| **Bottom controller** | Mute and volume · previous keyframe · previous frame · play · next frame · next keyframe · speed · sidebar · full screen, with `current frame ─ seek bar ─ total frames` on the row below. Drag its background to move it (the position is remembered). Click the left number to switch between frame number and time, and the right one to switch between total and remaining. In a narrow window the less important buttons hide first. It disappears when the mouse stops (1.5 s by default, changeable in Settings) and does not appear while you step frames with the keyboard. |
| **Seek bar** | Teal = already decoded and instantly viewable; ticks below = keyframes. Hovering shows the frame number or time at that point. While a newly opened file is being indexed, the bar still stands for the whole file: the brighter part is indexed and can be clicked and dragged as usual, the rest only says `Indexing frames… 42%` (`…` in place of the total frames on the right). |
| **Top-left OSD** | Briefly shows `current frame / total frames`, time, picture type (I/P/B, KEY) and a position bar each time you move. Press `I` to keep it on screen. |
| **Right sidebar** | Opens and closes attached to the side of the video. Frame number entry and jump, time, **Picture** (whether it is the same drawing as the previous frame, and which repeat it is), pts, frame interval, packet size and position, the **pixel coordinates and raw decoder output values** under the mouse (Y/Cb/Cr, 8/10-bit), zoom, the subtitle cue and the range of frames it is shown on, cache state, file and stream info. |
| **Welcome window** | Launching without a file shows an Open button and the list of recent files. |
| **Settings** | Frame numbers start at 0 or 1, cache size, click and scroll actions on the video, controls auto-hide delay, play on open, subtitle auto-loading and size, and (Windows) the Explorer context menu. |

Copying sidebar values: right-click → Copy / Copy All. On macOS and Linux you can also select a value by dragging and press
`⌘C` or `Ctrl+C`; on Windows, double-click a value to copy it. Long subtitle track names show in full in a tooltip.

### Mouse

| Action | Result |
|---|---|
| Click | Play / pause |
| Double-click | Full screen |
| Drag | Move the window (pans the view while zoomed) |
| Scroll | Step frames (pans the view while zoomed; does nothing over the controller) |
| macOS `⌥`/`⌘`+scroll or pinch, Windows/Linux `Ctrl`/`Alt`+scroll | Zoom in or out around the pointer |
| Drop a file on the window | Open it (video or subtitles) |

## Keyboard shortcuts

Every command is defined in one table (`src/app/Commands.cpp`), and the menus, key handling and
**Help → Keyboard & Mouse Shortcuts** are all generated from it. Shortcuts without ⌘/Ctrl work in the player window when you
are not typing in a text field, and when held down they **only move on after the frame has been shown** (no skipping).
On macOS, a key pressed with `⌥` (for example `⌥↑`) acts as the key without `⌥` when that combination has no command of its own.

Frame numbers start at 0 by default (the same as `ffmpeg -vf select=eq(n\,N)`), and the total is the number of frames
(counting from 0, the last frame shows as `1199 / 1200`). You can switch to counting from 1 in Settings.

### Frame navigation

| macOS | Windows / Linux | Action |
|---|---|---|
| `.` / `,` | same | Next / previous frame |
| `⇧→` / `⇧←` | `Shift+→` / `Shift+←` | **Step by drawing** (animation on twos and threes): the frame where the next drawing starts / where the previous drawing starts. Frames that repeat the same drawing are skipped (the OSD shows how many). Compares 64×36 block averages to ignore compression noise |
| `⌥.` / `⌥,` | `Alt+.` / `Alt+,` | 10 frames forward / back |
| `→` / `←` | same | 5 s forward / back (keeps playing if playing; goes to the exact frame at that time, not to a keyframe) |
| `↑` / `↓` | same | 1 s forward / back |
| `⌥→` / `⌥←` | `Alt+→` / `Alt+←` | Next / previous keyframe |
| `Home` / `End` | same | First / last frame |
| `⌘J` | `Ctrl+J` | Jump to a frame (`1234`, `1:23.456`, `83.4s`) |

### Playback

| macOS | Windows / Linux | Action |
|---|---|---|
| `Space` | same | Play / pause |
| `J` / `K` / `L` | same | Play backward / pause / play (press again to double the speed) |
| `[` `]` / `{` `}` / `⌫` | same | Speed one step down / up, half / double, normal speed |

### View

| macOS | Windows / Linux | Action |
|---|---|---|
| `⌘0` `⌘1` `⌘2` `⌘3` | `Ctrl+0`…`3` | Size the **window** to the video: half / 100% / 200% / fit to screen (100% = 1 video pixel : 1 screen pixel). The video follows when you resize the window afterwards |
| `F` or `0` | same | Fit the video to the window |
| `1` `2` `3` `4` | same | Zoom the video to 1× / 2× / 4× / 8× without changing the window size |
| `⌘+` / `⌘-` (or `+` / `-`) | `+` / `-` | Zoom in / out (nearest-neighbor, so pixels stay exact). Keys without `⌘` zoom around the mouse pointer |
| `I` / `⌘I` | `I` / `Ctrl+I` | Keep frame OSD on screen / info sidebar |
| `⌃⌘F`, double-click, `Esc` | `F11`, double-click, `Esc` | Toggle / exit full screen |

### Audio and subtitles

| macOS | Windows / Linux | Action |
|---|---|---|
| `M` / `⌘↑` `⌘↓` | `M` / `Ctrl+↑` `Ctrl+↓` | Mute / volume |
| `⌃−` / `⌃=` | `Ctrl+−` / `Ctrl+=` | Audio 0.1 s earlier / later |
| `V` / `C` | same | Show or hide subtitles / next subtitle track |
| `Z` / `X` | same | Subtitles 0.2 s earlier / later |

### Files and export

| macOS | Windows / Linux | Action |
|---|---|---|
| `⌘O` / `⇧⌘O` | `Ctrl+O` / `Ctrl+Shift+O` | Open file / load subtitle file |
| `⌘C` / `⇧⌘C` / `⇧⌘S` | `Ctrl+C` / `Ctrl+Shift+C` / `Ctrl+Shift+S` | Copy current frame image / copy frame info / save as PNG (16-bit PNG for 10-bit sources) |
| `⇧⌘E` / `⌥⌘E` | `Ctrl+Shift+E` / `Ctrl+Alt+E` | Encode this video / batch encode videos |
| `⌘,` / `⌘/` | `Ctrl+,` / `F1` | Settings / shortcuts help |

## Audio

- Sound plays during forward playback. **Speeds from 0.25× to 4× are pitch-corrected** (FFmpeg atempo: only the speed changes,
  the pitch stays). Other speeds, reverse playback, frame stepping and pause are silent.
- The video clock is the master (TPlayer never drops frames). Each time the output buffer is filled, the "next sample to be heard"
  is compared with the time the screen will be showing then. Start, seeks and large errors are corrected to the sample by
  inserting silence or dropping samples; small drift such as output device clock error is followed inaudibly by adjusting the
  read rate by ±0.5%. If the decoder falls behind and the picture waits, the sound stops too and resumes at the picture's position.
- Output latency: on macOS, the device latency reported by Core Audio is applied (Bluetooth included, e.g. 170 ms for AirPods).
  On Windows and Linux the output buffer size is used (adjust Bluetooth with the delay shortcuts below). If the output device
  changes during playback (headphones connected and so on), the latency is read again and the sound is realigned to the picture.
- Clicking or dragging the seek bar during playback keeps playing from the new position, as in IINA.
- Multichannel audio (5.1 and so on) is downmixed to stereo. Exact from the first sample after a seek (MP4 priming and
  MP3/AAC/Opus preroll are handled).
- Mute and volume (controller, `M`, volume shortcuts); choose the audio track in the **Audio menu**.
- **Audio delay**: makes the sound 0.1 s earlier or later (same keys as mpv, see [shortcuts](#audio-and-subtitles)). The current
  value is shown in the OSD and in the sidebar under FILE ▸ Audio delay, and is kept per window (file), even when you switch tracks.

## Subtitles

Subtitles are found and drawn the same way IINA does it.

- **Auto-loading**: loads subtitle files in the video's folder (or a `Subs`/`Subtitles` folder next to it) whose names start with
  the video's name (`movie.srt`, `movie.ko.smi` …). External files win (one whose name has the user's language, e.g. `ko`,
  `kor`, `한글`, first); otherwise an embedded track marked default/forced or in the user's language is turned on.
- **Formats**: text subtitles such as SRT, ASS/SSA, WebVTT, SAMI (.smi), MicroDVD and MPL2, subtitles embedded in MKV/MP4
  (ASS, SRT, mov_text), and the bitmap subtitles PGS (.sup, Blu-ray), VobSub (.idx/.sub) and DVB.
- **Character encoding**: files that are not UTF-8 have their encoding detected and are converted. Korean, Chinese and Japanese
  (CP949/EUC-KR, Shift_JIS, EUC-JP, GB18030, Big5), UTF-16 without a BOM, and the Windows code pages for Cyrillic
  (Windows-1251, KOI8-R), Greek, Turkish, Hebrew, Arabic, Thai, Central European, Baltic and Vietnamese, Western European
  (Windows-1252) and more.
- **Rendering**: text subtitles are drawn with **libass**, as in IINA (mpv): ASS styles, positioning, fades and fonts attached
  to MKV files are supported, and unstyled subtitles use mpv's defaults (size 55/720, 3 px outline). Bitmap subtitles are scaled
  from the subtitle canvas to the screen size.
- **Frame-accurate**: the subtitle shown is decided by the pts of the frame on screen, and changes in the same render pass as
  the picture. The sidebar's SUBTITLES section shows the current cue's start → end time, **the range of frames it is shown on**
  (e.g. `frames 361 – 362 (2)`) and its text.
- While zoomed, subtitles are still drawn at the "fit to window" size so they stay readable.
- Copied frame images and saved PNGs do not include subtitles (they are the source picture, for analysis).
- **Subtitles** menu: show/hide, track selection, next track, load a subtitle file (or drop it on the window), go to the
  previous/next subtitle line (the frame where that cue starts), delay adjustment (0.2 s steps; the sidebar's "Shown on" frame
  range takes the delay into account too), text size.

## Batch encoding

Converts many videos at once to a format that is good for analysis (for example all-intra, where every frame is a keyframe).

| Where | How |
|---|---|
| macOS Finder | Select video files or folders and right-click → **Services → Encode with TPlayer** |
| Windows Explorer | Right-click → **Encode with TPlayer** (turn it on in Settings; registered in the user registry, HKCU). Selecting several files gathers them into one window. |
| In the app | **File → Encode This Video…** / **Encode Videos…** |
| Command line | `TPlayer --encode FILES/FOLDERS...` |

The macOS service appears once the app has run from where it is installed (e.g. `/Applications/TPlayer.app`). If it does not
show up, check that it is turned on in System Settings → Keyboard → Keyboard Shortcuts → Services → Files and Folders.

| Option | Choices |
|---|---|
| **Format** | H.264 MP4, HEVC MP4 (10-bit sources stay 10-bit), AV1 MP4, ProRes 422 HQ MOV, **PNG sequence** (one folder per video, file number = TPlayer frame number, 16-bit PNG for 10-bit sources) |
| **Encoder** | Software (x264/x265, quality first) / hardware (macOS VideoToolbox, Windows Media Foundation, fast) for H.264 and HEVC. Linux has software only |
| **Quality** | Visually lossless / High / Standard / Small file (mapped to each codec's CRF or quality value) |
| **Keyframes** | Default / every second / **every frame (all-intra)**, which makes frame stepping instant in any player |
| **Resolution** | Original, 2160p–480p (smaller videos are not upscaled) |
| **Audio** | AAC 192k / copy original / remove |
| **Other** | Include subfolders |

- **Frame preservation**: every frame is encoded with its original timestamp (`-fps_mode passthrough`, the input time base is kept).
  Even for edit-list MP4, VFR and duplicate-timestamp files, output frame N = source frame N (see the
  [verification tool](#verification-tool)).
- Results are saved in the chosen folder under the same name (with the new extension). If that name exists, a number is added,
  as in `name (2).mp4` (**nothing is overwritten**). Files being encoded are written to a hidden temporary folder, so stopping
  midway leaves no half-written files.
- The last settings are remembered. Encoding uses the `ffmpeg` tool, which release builds (macOS `build/dist`, the Windows zip)
  include inside the app.

## How it works

```
Open file ─▶ scan all packets (no decoding, in the background) ─▶ MediaIndex: frame number ↔ pts/packet, keyframe list
                │                                         (while scanning, only the front part whose numbers are final, growing)
                                                  │
 Screen (focus frame, direction of travel) ──▶ DecodeEngine (background thread)
                                     ├ If the focus frame is not cached: seek exactly to the keyframe before it → decode
                                     ├ If the decoder is already ahead of it, keep decoding without seeking
                                     ├ Cache every frame passed on the way (within a memory budget, evicting the farthest from focus first)
                                     └ When idle, decode ahead in the direction of travel (the previous GOP when going backward)
```

- **Frame numbers are never computed from time.** Each decoded frame is mapped exactly to the index by its pts (by decoder
  output order for duplicate pts, by the file position of the source packet when there is no pts). VFR, edit lists
  (trimmed MP4), open GOP and files with duplicate pts are all tested.
- **No waiting for indexing.** The packet scan runs on its own thread and keeps handing over a **partial index** built from the
  frames at the front whose numbers can no longer change (later packets have larger dts and pts ≥ dts, so these are the frames
  whose pts is earlier than the dts of the latest packets). The window opens and starts playing as soon as the first partial
  index (the first 512 packets) is ready, and frame numbers and navigation are exact within that range. Trying to go somewhere
  not yet indexed (the end, the part of the seek bar past the indexed frames, a distant frame number or time, a next keyframe or subtitle beyond it) only shows a
  small notice above the controller (`Indexing frames… 42%`) and does not move. When playback or step by drawing catches up with
  indexing, it waits at the last indexed frame and then continues. When the scan finishes, the final index is checked against
  the front of the partial index; if they differ (a damaged file whose timestamps go backward), the cache is cleared and the
  view moves to the final number of the same picture. The scan itself reads the file in order (3.3 GB from the page cache in
  0.33 s), so splitting it across threads would not make it faster.
- **Decoding uses FFmpeg's multithreaded software decoders.** Hardware decoders (VideoToolbox and others) are synchronous per
  frame, decoded a GOP 5–7× slower (which directly delays random jumps), and in testing sometimes **returned another frame's
  picture** after a seek in open-GOP H.264, so they are not used.
- Decoded frames are cached in their original YUV format (NV12/P010/NV16/P210/NV24/P410, no bit loss) and converted to RGB
  in a shader using only the stream's matrix and range (no color management: values stay predictable for analysis). The
  picture, subtitles and frame number change in the same screen update.
- Exact keyframe seeking: containers differ in what they seek by (dts/pts), so an FFmpeg seek can land in the wrong place.
  TPlayer skips packets until the target keyframe packet (checked by pts) arrives, and if it has gone past, seeks again from
  further back.

### Display

- The decoder output (YUV) is uploaded as is to OpenGL textures and converted to RGB in a shader (macOS Core Profile 3.2,
  Windows/Linux OpenGL 2.1 or later). When OpenGL is not available (remote desktop, old drivers, `TPLAYER_SOFTWARE=1`),
  TPlayer switches to a software renderer. The renderer in use is shown in the sidebar under CACHE ▸ Decoder.
- Overlays such as the controller and OSD are drawn with wxGraphicsContext and composited over the video (they look the same
  on every platform).

### Cross-platform structure

There is one codebase: a **wxWidgets** C++ app + a C++ core with no UI + an FFmpeg C layer. Menus, windows and dialogs are each
OS's native controls (Cocoa on macOS, Win32 on Windows, GTK 3 on Linux), and sound goes through miniaudio (WASAPI on Windows,
Core Audio on macOS, PulseAudio/ALSA on Linux).

The platform-specific code is only the following, and for a given video **every frame shows the same picture on every platform**
(compared with the verification tool's digest).

- OS API calls (`src/app/Platform*.{mm,cpp}`): title bar, window aspect ratio and resize animation, clipboard, recent documents,
  Finder service / Explorer menu, memory pressure, accessibility of the controls drawn on screen, and so on
- Audio output latency
- In the core: memory size, thread priority, character encoding conversion, running ffmpeg, hardware encoder names, and
  (macOS) video format detection

Single instance is handled with wxSingleInstanceChecker + wxWidgets IPC on Windows and Linux, and with Launch Services on macOS.

## Verification tool

`tplayer-verify` checks on real files whether the frames the engine returns are correct, and how fast it returns them.

```bash
./scripts/make-test-videos.sh          # make 10 test videos in testdata/ (with frame-number barcodes)
build/tplayer-verify [--quick] [--budget-mb N] [--naive COUNT] [--hw] FILE...   # frame accuracy and latency
scripts/make-test-subtitles.py testdata/subs testdata/h264_b3_g250.mp4 testdata/vp9_720p.webm   # needs Pillow
build/tplayer-verify --subs testdata/subs/movie.mp4 [SUBTITLE_FILE...] [--png OUT_DIR] [--size WxH] [--bench]
build/tplayer-verify --audio [--seconds N] FILE...   # audio decoder vs ffmpeg sample comparison, seek accuracy and time
build/tplayer-verify --audio-deep FILE         # deep seeks in long files
build/tplayer-verify --changes VIDEO [START] [COUNT] [dump]   # difference values for tuning same-drawing detection (step by drawing)
build/tplayer-verify --encode --out OUT_DIR [--presets h264,hevc,...] [--robustness] VIDEO...
```

| Mode | What it checks |
|---|---|
| default | Using a sequential decode of the whole file as the reference, compares the pixel hash of every frame the engine returns (stepping back one frame at a time from the end / 30 Hz key repeat / random jumps / forward). If the test pattern's barcode is present (16 blocks at the top left = frame number), it also checks that frame number and picture match, and prints a **digest** of all frame hashes (for comparing platforms). It also checks the **partial index**: that no later packet lands before the finalized boundary, at whatever packet count (`frontier violations`); that the partial indexes at 40 points match the front of the final index (`prefix mismatches`); and that the engine returns the right picture when playback reaches the end of a partial index as it grows (`growing index`). |
| `--naive` | Also times stepping back one frame the way ordinary players do it (keyframe seek → decode every time). |
| `--hw` | Runs the same checks with a hardware decoder (VideoToolbox and others; the app does not use one, see [How it works](#how-it-works)). |
| `--encode` | Runs the presets (H.264 SW/HW/all-intra 720p, HEVC SW/HW, AV1, ProRes, PNG) with the same encoding code as the app and compares against the source: **frame count, per-frame timestamps (error ≤ 1 ms), frame identity by barcode**, the keyframe count of the all-intra preset, and PNG file names. `--robustness` checks encoding the same name twice (→ `(2)`), cleanup on cancel, error messages and audio copy. |
| `--subs` | Decodes each subtitle track and prints the range of frames each cue is shown on (fails if the same cue is visible on the frame just before). `--png` renders the cue's first frame, `--bench` measures render time over every frame. |

### Measurements

Apple M4, `--budget-mb 2048 --naive 60`, software decoding. Every file: wrong pixels 0 / missing 0.

| File | GOP | Ordinary player, 1 frame back | Shown instantly when holding ← at 30 Hz | Worst wait |
|---|---|---|---|---|
| H.264 1080p60 | 250 | 65 ms | 300/301 | 89 ms |
| H.264 1080p open-GOP | 600 | 222 ms | 300/301 | 125 ms |
| HEVC 4K60 | 300 | 377 ms | 300/301 | 213 ms |
| HEVC 10-bit open-GOP | 120 | 132 ms | 299/301 | 123 ms |
| VP9 720p | 150 | 48 ms | 300/301 | 30 ms |
| ProRes 422 HQ (all-intra) | 1 | 4 ms | 56/61 | 8 ms |

"Ordinary player" is the `[naive]` average; the other two columns are from `[B]` (stepping back at 30 Hz from the middle of the
file, with an empty cache). The "worst wait" happens once, on first entering a new GOP; after that, everything in that GOP is
instant in both directions.

### App scripting

`TPlayer --test --script commands.txt video` (separate settings store, volume 0, the window is not brought to the front). The
script starts as soon as the first partial index is ready (while indexing). With `TPLAYER_TEST_INDEX_DELAY_MS=N`, the scan pauses
N ms every 512 packets so you can watch behavior during indexing (only with `--test`).

| Command | Action |
|---|---|
| `wait SECONDS` | Wait |
| `indexed` | Wait until the whole file is indexed |
| `key KEY [COUNT]`, `type TEXT`, `action MENU ITEM` | Press a key, type text into the jump-to-frame field, run a menu command |
| `drop FILE`, `resize W H`, `controls`, `raise` | Drop a file, set the window size, always show the controller, bring the window to the front |
| `shot FILE.png`, `windowshot FILE.png [WINDOW TITLE]` | Capture the video area, capture a whole window (macOS) |
| `show welcome\|settings\|encoder FILE\|encode OUT_DIR` | Open another window |
| `sidebar FILE`, `shortcuts FILE`, `state FILE` | Save the sidebar contents, the shortcuts help, the player state |
| `quit` | Quit |

## Repository layout

| Path | Contents |
|---|---|
| `src/vdecoder/` | C: packet scan (subtitle packets are collected in the same pass), exact keyframe seek, decode → VDImage. `audio.c`: audio decode → stereo float, sample-accurate seek. `subtitles.c`: subtitle decoding (FFmpeg) + rendering (libass / bitmap scaling) |
| `src/core/` | C++ (no UI): MediaIndex and FrameMapper, DecodeEngine and FrameCache, Frame (FrameSignature, PixelProbe), FrameExport (RGB conversion: PNG, clipboard, software renderer), VideoSource, Subtitles (encoding detection, auto-loading), AudioDecoder, BatchEncoder (options → ffmpeg arguments, input scan, running, progress, staging), Subprocess (running ffmpeg), Util (UTF-8 paths, character encoding conversion, platform info) |
| `src/app/` | The wxWidgets app (table below) |
| `src/verify/` | `tplayer-verify` (accuracy, latency, encoding, audio, subtitle and picture-change checks) |
| `CMakeLists.txt`, `cmake/` | Build (core library, tplayer-verify, TPlayer app: `cmake/app.cmake`), Windows toolchain |
| `resources/` | Icons (PNG, ICO, macOS icns), Windows .rc, macOS Info.plist |
| `third_party/` | miniaudio.h (public domain / MIT-0) |
| `docker/` | Images for the Linux build and tests and the Windows cross build |
| `.github/workflows/` | CI: builds and checks the packages, and makes a release when a tag is pushed |
| `packaging/linux/` | The AppImage's desktop file |
| `scripts/` | `build-mac.sh`, `build-windows.sh`, `build-ffmpeg-windows.sh` (FFmpeg for Windows), `build-appimage.sh`, `third-party.py` (THIRD-PARTY.txt), `linked-libs.py` (Windows linker map → THIRD-PARTY), `ci-verify.sh` (CI checks), `test-linux.sh`, `msys2-fetch.py`, `make-test-videos.sh`, `make-test-subtitles.py`, `make-icon.swift` (draws the icon in code), `make-icon-assets.sh` |
| `docs/` | The screenshot used in this README |

`src/app/`:

| File | Role |
|---|---|
| `App` | Startup, arguments, single instance, managing the welcome/settings/encode windows, recent files, quit confirmation |
| `Commands` | One command table → menu bar, key handling, help (per-platform key notation) |
| `PlayerFrame` | The player window: playback clock, stepping and seeking, audio and subtitle sync, controller handling, scripts |
| `VideoCanvas` | OpenGL / software renderer, zoom and pan, mouse, wheel and pinch |
| `Overlays` | Controller (with the seek bar), OSD, jump-to-frame field, notice box (wxGraphicsContext) |
| `Sidebar` | The frame info sidebar |
| `AppWindows` | Welcome window, Settings, shortcuts help, About |
| `EncodeWindow` | The batch encoding window |
| `AudioPlayer` | miniaudio + atempo, sync to the video clock (`AudioLatency`: output latency) |
| `Settings` | Saving settings (wxConfig) |
| `Theme`, `WxText`, `Background` | Colors and fonts, UTF-8 ↔ wxString and display formats, background tasks |
| `Platform*.mm/cpp` | Features specific to macOS (Cocoa) / Windows / GTK (including accessibility) |

## Limitations and next steps

- The first time a file opens, it is read once in full to build the index (a few hundred ms per GB on an SSD). Playback and
  stepping work in the meantime, but the last frame, the seek bar and positions not yet read are reachable only once indexing
  finishes, and subtitles inside the file appear only then.
- HDR (PQ/HLG) is shown without tone mapping.
- On Linux only an x86_64 AppImage is released (no Flatpak, no arm64). The only check on a Linux desktop so far is CI's Xvfb run.
- No playlists, no second subtitle shown at the same time, no online subtitle search.
- Ideas: A/B comparison of two videos (synchronized stepping), frame difference view, pixel grid overlay, range markers and notes.

## License

[GNU General Public License v3.0](LICENSE). Release builds include FFmpeg built under the GPL (with x264 and x265),
wxWidgets (wxWindows Library Licence), libass (ISC) and others. The version, license and source location of each are listed in
every package's `THIRD-PARTY.txt` (generated by `scripts/third-party.py` from Homebrew, MSYS2 and dpkg data).
`third_party/miniaudio.h` is public domain (or MIT-0).
