<p align="center">
  <img src="resources/icons/tplayer.png" width="128" height="128" alt="TPlayer 아이콘">
</p>

<h1 align="center">TPlayer</h1>

<p align="center">macOS · Windows · Linux 프레임 단위 분석용 비디오 플레이어</p>

<p align="center">
  <img src="docs/screenshot.webp" width="840" alt="TPlayer 화면: 노을 풍경 영상을 130번 프레임에 멈추고 프레임 OSD, 하단 컨트롤러, 프레임 정보 사이드바를 띄운 모습">
</p>

<p align="center">
  <a href="#주요-기능">주요 기능</a> ·
  <a href="#내려받기">내려받기</a> ·
  <a href="#빌드">빌드</a> ·
  <a href="#화면과-조작">화면과 조작</a> ·
  <a href="#단축키">단축키</a> ·
  <a href="#동작-방식">동작 방식</a> ·
  <a href="#검증-도구">검증 도구</a> ·
  <a href="#저장소-구성">저장소 구성</a>
</p>

한 프레임씩 앞/뒤로 정확하고 빠르게 넘겨 보는 데 특화된 멀티플랫폼 비디오 플레이어입니다.
일반 플레이어(IINA, mpv 등)에서 겪는 두 가지 문제를 겨냥했습니다.

| 문제 | 일반 플레이어 | TPlayer |
|---|---|---|
| 키프레임이 아닌 위치로 이동하면 근처 키프레임으로 튀거나 화면이 안 바뀜 | 시간 기반 seek, 키프레임 단위 스냅 | 모든 패킷을 스캔해 **정확한 프레임 번호 인덱스**를 만들고, 프레임 번호로만 이동 |
| 뒤로 한 프레임 갈 때 랙 | 매번 “이전 키프레임으로 seek → N-1까지 디코드 → 나머지 버림” (GOP 길이에 비례) | 한 번 디코드한 GOP의 **모든 프레임을 캐시**, 진행 방향의 이전 GOP를 **미리 디코드** |

macOS, Windows, Linux 판 모두 같은 C++·wxWidgets 코드로 빌드하며, 같은 영상이면 플랫폼과 무관하게
**모든 프레임의 그림이 동일**합니다.

## 주요 기능

- **정확한 프레임 이동**: 프레임 번호를 시간에서 계산하지 않고 인덱스로 찾습니다. VFR, edit list(트림된 MP4),
  open GOP, pts 중복 파일에서도 정확합니다.
- **빠른 역방향 스텝**: 한 번 디코드한 GOP는 앞/뒤 모두 즉시 표시합니다. 키를 누르고 있어도 화면에 표시된 뒤에만
  다음 프레임으로 가므로 건너뛰는 프레임이 없습니다.
- **그림 단위 이동**: 2코마·3코마 애니메이션에서 같은 그림이 반복되는 프레임을 건너뛰고 다음/이전 그림으로 갑니다.
- **프레임 정보 사이드바**: 픽처 타입(I/P/B), pts, 프레임 간격, 패킷 크기·위치, 마우스 아래 픽셀의
  **디코더 출력 원본 값**(Y/Cb/Cr), 자막 큐가 보이는 프레임 범위, 캐시 상태, 파일/스트림 정보.
- **픽셀 그대로 확대**: 1×–8× nearest-neighbor 확대, 포인터 기준 확대·축소, 창을 영상의 50%/100%/200% 크기로 맞추기.
- **프레임 내보내기**: 현재 프레임 이미지·정보 복사, PNG 저장(10-bit 원본은 16-bit PNG).
- **오디오**: 0.25×–4× 피치 보정 배속, 영상 기준 샘플 단위 싱크, 출력 장치 지연 반영, 0.1초 단위 싱크 보정.
- **자막**: IINA·mpv와 같은 libass 렌더링, SRT·ASS·SMI·WebVTT·PGS·VobSub 등, 문자 인코딩 자동 감지, 프레임 정확 표시.
- **일괄 인코딩**: H.264·HEVC·AV1·ProRes·PNG 시퀀스, all-intra 옵션. 원본의 모든 프레임과 타임스탬프를 그대로 보존합니다.

## 내려받기

[Releases](https://github.com/testors/tplayer/releases)에서 운영체제에 맞는 파일을 받습니다. 코드 서명을 하지 않은 판이라 처음 실행할 때 운영체제가 경고합니다.

| 운영체제 | 파일 | 설치와 첫 실행 |
| --- | --- | --- |
| macOS 15 이상 (Apple Silicon) | `TPlayer-<버전>-macos-arm64.zip` | 압축을 풀어 `TPlayer.app`을 응용 프로그램 폴더로 옮깁니다. 열리지 않으면 시스템 설정 → 개인정보 보호 및 보안에서 "그래도 열기"를 누릅니다. |
| Windows 10 이상 (x64) | `TPlayer-<버전>-windows-x64.zip` | 압축을 풀고 `TPlayer.exe`를 실행합니다(설치 없음). "Windows의 PC 보호" 창이 뜨면 "추가 정보" → "실행"을 누릅니다. |
| Linux (x86_64) | `TPlayer-<버전>-linux-x86_64.AppImage` | `chmod +x`로 실행 권한을 주고 실행합니다. Ubuntu 24.04 이후처럼 glibc 2.39 이상인 배포판에서 동작합니다. FUSE가 없으면 `--appimage-extract-and-run`을 붙입니다. |

일괄 인코딩용 ffmpeg가 함께 들어 있습니다. 함께 들어간 라이브러리와 프로그램의 버전, 라이선스, 그 버전의 소스 위치는
각 파일의 `…-THIRD-PARTY.txt`에 있습니다(패키지 안에도 `THIRD-PARTY.txt`로 들어 있음).

### 릴리스 만들기

`CMakeLists.txt`의 `project(TPlayer VERSION x.y.z)`를 올려 커밋하고 같은 버전의 태그를 push합니다.
CI(`.github/workflows/ci.yml`)가 push마다 macOS(`macos-15` runner, Homebrew), Windows(Ubuntu에서 크로스 빌드),
Linux(Ubuntu 24.04, AppImage) 패키지와 각각의 `THIRD-PARTY.txt`를 만들고, 번들된 ffmpeg로 만든 테스트 영상에
`tplayer-verify --quick`을 돌립니다. Windows 패키지는 실제 Windows runner에서, Linux AppImage는 Xvfb에서 앱을 직접 실행해
영상을 열고 프레임을 넘겨 봅니다. 태그가 `v<버전>`이면 세 패키지를 GitHub 릴리스로 올립니다.

```bash
git tag v2.0.0 && git push origin v2.0.0
```

## 빌드

필요한 것: CMake 3.21 이상, Ninja, wxWidgets 3.2 이상(core, base, gl; 3.3 권장), OpenGL,
FFmpeg(avformat avcodec avutil swscale swresample avfilter), libass, zlib, pkg-config. Linux는 GTK 3 개발 패키지도 필요합니다.

### macOS

```bash
brew install cmake ninja wxwidgets ffmpeg libass pkg-config
cmake -S . -B build -G Ninja && cmake --build build
open build/TPlayer.app        # 개발용 (Homebrew 라이브러리에 링크)
scripts/build-mac.sh          # build/dist/TPlayer.app: wxWidgets·FFmpeg·ffmpeg 도구를 넣은 단독 실행 앱
                              #   + build/dist/TPlayer-<버전>-macos-arm64.zip
```

TPlayer는 macOS 15 이상을 대상으로 빌드합니다(`CMAKE_OSX_DEPLOYMENT_TARGET`, Info.plist의 `LSMinimumSystemVersion`).
Homebrew 라이브러리는 설치한 맥의 macOS 버전용이라, 그보다 새 macOS에서 만든 번들은 그 버전 이상에서만 실행됩니다.
`build-mac.sh`가 번들의 모든 바이너리를 검사해 Info.plist의 최소 버전을 실제 값으로 고치고 경고합니다(CI에서는 오류).

번들 ID는 `local.tplayer.TPlayer`입니다(CMake 옵션 `TPLAYER_BUNDLE_ID`로 변경).

### Linux (Debian/Ubuntu)

```bash
sudo apt install cmake ninja-build pkg-config libwxgtk3.2-dev libwxgtk-gl3.2-dev libgtk-3-dev \
    libgl-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev libavfilter-dev \
    libass-dev zlib1g-dev libasound2-dev libpulse-dev
cmake -S . -B build -G Ninja && cmake --build build
build/TPlayer 영상.mp4
scripts/build-appimage.sh     # build/TPlayer-<버전>-linux-<arch>.AppImage (ffmpeg 패키지, dpkg, curl 필요)
```

Ubuntu 24.04에는 `libwxgtk-gl3.2-dev`가 없습니다(`libwxgtk3.2-dev`에 들어 있음). 목록에서 빼고 설치합니다.

AppImage는 linuxdeploy와 GTK 플러그인으로 TPlayer, ffmpeg 도구와 둘이 쓰는 라이브러리(기본 시스템 라이브러리 제외)를
넣고, 그 패키지들의 copyright 파일과 `THIRD-PARTY.txt`를 함께 넣습니다. 빌드한 시스템의 glibc 이상에서 실행됩니다.

컨테이너(Debian trixie: wxWidgets 3.2, FFmpeg 7.1)에서 빌드하고, 검증 도구를 돌린 뒤 Xvfb에서 앱을 자동 실행해
스크린샷까지 찍을 수 있습니다.

```bash
docker build -f docker/linux-dev.Dockerfile -t tplayer-linux-dev .
docker run --rm -v $PWD:/src:ro -v $OUT:/out -v $MEDIA:/media:ro tplayer-linux-dev /src/scripts/test-linux.sh
```

배포용 AppImage는 CI의 Ubuntu 24.04 runner에서 만들고 Xvfb에서 실행해 검사합니다.

### Windows

macOS나 Linux에서 x64용으로 크로스 빌드합니다(llvm-mingw + MSYS2 CLANG64 패키지: wxWidgets 3.3, libass 등).
처음 한 번 도구와 패키지를 `build-windows/cross`에 받고, FFmpeg를 소스에서 빌드합니다(`nasm`, GNU make 필요).

패키지에는 DLL이 없습니다. 라이브러리(wxWidgets, FFmpeg, libass·FreeType·HarfBuzz, libc++ 등)를 모두
실행 파일에 정적으로 넣어서, 실행 파일 셋(`TPlayer.exe`, 일괄 인코딩용 `ffmpeg.exe`, `tplayer-verify.exe`)이
Windows 자체 DLL만 불러옵니다. Windows Defender는 처음 보는 실행 파일을 처음 불러올 때 몇 초씩 붙잡아 두는데,
DLL 43개를 싣던 v2.0.1은 그 때문에 첫 실행에 창이 뜨기까지 수십 초가 걸렸습니다(Defender 성능 기록에서 처음 보는
DLL마다 약 3초). `build-windows.sh`는 실행 파일이 MSYS2의 DLL을 하나라도 불러오면 실패합니다.

FFmpeg는 MSYS2 패키지를 쓰지 않고 `scripts/build-ffmpeg-windows.sh`가 TPlayer에 필요한 것만 넣어 정적 라이브러리로
빌드합니다. MSYS2의 FFmpeg는 외부 라이브러리를 거의 다 넣어 빌드되어 있습니다.

- TPlayer가 쓰는 FFmpeg(LGPL): 내장 디코더·디먹서 전부, libdav1d(AV1), D3D11VA, PNG 인코더(프레임 내보내기),
  재생 속도용 오디오 필터. 네트워크·장치·그 밖의 외부 라이브러리는 넣지 않습니다.
- 일괄 인코딩용 `ffmpeg.exe`(GPL): 내장 기능 전부에 x264·x265·SVT-AV1과 Media Foundation 인코더를 더한 파일 하나.
  인코딩할 때만 실행됩니다.

`THIRD-PARTY.txt`에는 링커 맵(`*.exe.map`)에 코드가 들어간 것으로 나온 라이브러리만 적습니다(`scripts/linked-libs.py`).

빌드 결과는 `build-windows/cross/ffmpeg`에 두고, 스크립트·FFmpeg·컴파일러·MSYS2 라이브러리 버전이 바뀔 때만 다시 빌드합니다.

```bash
scripts/build-windows.sh      # → build-windows/TPlayer-<버전>-windows-x64.zip

# 또는 Docker로
docker build -f docker/windows-cross.Dockerfile -t tplayer-windows-cross .
docker run --rm -v $PWD:/src:ro -v $OUT:/out tplayer-windows-cross /src/scripts/build-windows.sh
```

### 아이콘

아이콘은 코드로 그립니다. 다시 만들려면 macOS에서 `swift scripts/make-icon.swift && scripts/make-icon-assets.sh`를 실행합니다.

## 화면과 조작

IINA와 비슷한 구성입니다. 파일을 열면 바로 재생합니다(설정 "When a file opens"를 "Show the first frame"으로 바꾸면
첫 프레임에서 멈춘 채 열림). 사용자당 한 프로세스만 실행되어, 탐색기/파일 관리자에서 연 파일은 실행 중인 TPlayer로
넘어갑니다.

| 요소 | 설명 |
|---|---|
| **영상** | 창 전체를 채웁니다. 파일을 창에 끌어다 놓으면 열립니다. |
| **하단 컨트롤러** | 음소거·볼륨 · 이전 키프레임 · 이전 프레임 · 재생 · 다음 프레임 · 다음 키프레임 · 배속 · 사이드바 · 전체화면, 아래 줄에 `현재 프레임 ─ 시크바 ─ 총 프레임`. 배경을 드래그해 위치를 옮길 수 있고(위치 기억), 왼쪽 숫자를 클릭하면 프레임 번호 ↔ 시간, 오른쪽은 전체 ↔ 남은 양으로 바뀝니다. 창이 좁으면 덜 중요한 버튼부터 숨깁니다. 마우스를 멈추면 사라지고(기본 1.5초, 설정에서 변경), 키보드로 프레임을 넘길 때는 나타나지 않습니다. |
| **시크바** | 청록색 = 이미 디코드되어 즉시 볼 수 있는 구간, 아래 눈금 = 키프레임. 마우스를 올리면 해당 프레임 번호/시간을 표시합니다. 파일을 연 직후 인덱싱 중에는 인덱싱 진행률을 보여 줍니다(오른쪽 총 프레임 자리는 `…`). |
| **왼쪽 위 OSD** | 프레임을 이동할 때마다 `현재 프레임 / 총 프레임`, 시간, 픽처 타입(I/P/B, KEY), 위치 막대를 잠깐 표시합니다. `I` 키로 항상 표시(고정). |
| **오른쪽 사이드바** | 영상 옆에 붙어 열리고 닫힙니다. 프레임 번호 입력/이동, 시간, **Picture**(이전 프레임과 같은 그림인지, 몇 번째로 반복 중인지), pts, 프레임 간격, 패킷 크기·위치, 마우스 아래 **픽셀 좌표와 디코더 출력 원본 값**(Y/Cb/Cr 8/10-bit), 줌, 자막 큐와 표시 프레임 범위, 캐시 상태, 파일/스트림 정보. |
| **웰컴 창** | 파일 없이 실행하면 열기 버튼과 최근 파일 목록을 보여 줍니다. |
| **설정** | 프레임 번호 시작값(0/1), 캐시 크기, 영상 클릭/스크롤 동작, 컨트롤 자동 숨김 시간, 열면 바로 재생, 자막 자동 로드·크기, (Windows) 탐색기 우클릭 메뉴. |

사이드바 값 복사: 우클릭 = 복사 / 전체 복사. macOS·Linux는 값을 드래그로 선택해 `⌘C`·`Ctrl+C`, Windows는 값을
더블클릭하면 복사됩니다. 긴 자막 트랙 이름은 툴팁으로 전체 표시합니다.

### 마우스

| 동작 | 결과 |
|---|---|
| 클릭 | 재생 / 정지 |
| 더블클릭 | 전체화면 |
| 드래그 | 창 이동 (확대 중에는 화면 이동) |
| 스크롤 | 프레임 이동 (확대 중에는 화면 이동, 컨트롤러 위에서는 동작 안 함) |
| macOS `⌥`/`⌘`+스크롤 또는 핀치, Windows/Linux `Ctrl`/`Alt`+스크롤 | 포인터 기준 확대·축소 |
| 파일을 창에 끌어다 놓기 | 열기 (영상 또는 자막) |

## 단축키

모든 명령은 표 하나(`src/app/Commands.cpp`)에 정의되어 메뉴, 키 처리, **Help → Keyboard & Mouse Shortcuts**가 모두
그것에서 만들어집니다. ⌘/Ctrl 없는 단축키는 플레이어 창에서, 텍스트 입력 중이 아닐 때 동작하고,
누르고 있으면 **화면에 표시된 뒤에만 다음 동작을 합니다**(건너뜀 없음). macOS에서는 `⌥`를 함께 눌러도(예: `⌥↑`)
그 조합에 따로 명령이 없으면 `⌥` 없는 키로 동작합니다.

프레임 번호는 기본 0부터(`ffmpeg -vf select=eq(n\,N)`과 동일), 총 프레임은 프레임 개수입니다
(0부터 셀 때 마지막 프레임은 `1199 / 1200`). 설정에서 1부터 세도록 바꿀 수 있습니다.

### 프레임 이동

| macOS | Windows / Linux | 동작 |
|---|---|---|
| `.` / `,` | 같음 | 다음 / 이전 프레임 |
| `⇧→` / `⇧←` | `Shift+→` / `Shift+←` | **그림 단위 이동** (2코마·3코마 애니메이션): 다음 그림이 시작되는 프레임 / 이전 그림이 시작되는 프레임. 같은 그림이 반복되는 프레임은 건너뜀(OSD에 건너뛴 수 표시). 압축 노이즈는 무시하도록 64×36 블록 평균으로 비교 |
| `⌥.` / `⌥,` | `Alt+.` / `Alt+,` | 10프레임 앞 / 뒤 |
| `→` / `←` | 같음 | 5초 앞 / 뒤 (재생 중이면 계속 재생; 키프레임이 아니라 그 시각의 정확한 프레임으로 이동) |
| `↑` / `↓` | 같음 | 1초 앞 / 뒤 |
| `⌥→` / `⌥←` | `Alt+→` / `Alt+←` | 다음 / 이전 키프레임 |
| `Home` / `End` | 같음 | 첫 / 마지막 프레임 |
| `⌘J` | `Ctrl+J` | 프레임으로 이동 (`1234`, `1:23.456`, `83.4s`) |

### 재생

| macOS | Windows / Linux | 동작 |
|---|---|---|
| `Space` | 같음 | 재생 / 일시정지 |
| `J` / `K` / `L` | 같음 | 역재생 / 정지 / 재생 (다시 누르면 2배속씩) |
| `[` `]` / `{` `}` / `⌫` | 같음 | 배속 한 단계 ↓↑ / 절반·두 배 / 1배속 |

### 화면

| macOS | Windows / Linux | 동작 |
|---|---|---|
| `⌘0` `⌘1` `⌘2` `⌘3` | `Ctrl+0`…`3` | **창 크기**를 영상에 맞춰: 절반 / 100% / 200% / 화면에 맞추기 (100% = 영상 1픽셀 : 화면 1픽셀). 이후 창 크기를 바꾸면 영상이 따라감 |
| `F` 또는 `0` | 같음 | 창 안에서 영상을 창에 맞춤 |
| `1` `2` `3` `4` | 같음 | 창 크기는 두고 영상만 1× / 2× / 4× / 8× 확대 |
| `⌘+` / `⌘-` (또는 `+` / `-`) | `+` / `-` | 확대 / 축소 (확대 시 nearest-neighbor로 픽셀 그대로). `⌘` 없는 키는 마우스 포인터 기준 |
| `I` / `⌘I` | `I` / `Ctrl+I` | 프레임 OSD 고정 / 정보 사이드바 |
| `⌃⌘F`, 더블클릭, `Esc` | `F11`, 더블클릭, `Esc` | 전체화면 전환 / 종료 |

### 소리 · 자막

| macOS | Windows / Linux | 동작 |
|---|---|---|
| `M` / `⌘↑` `⌘↓` | `M` / `Ctrl+↑` `Ctrl+↓` | 음소거 / 볼륨 |
| `⌃−` / `⌃=` | `Ctrl+−` / `Ctrl+=` | 소리를 0.1초 빠르게 / 늦게 |
| `V` / `C` | 같음 | 자막 표시·숨김 / 다음 자막 트랙 |
| `Z` / `X` | 같음 | 자막을 0.2초 빠르게 / 늦게 |

### 파일 · 내보내기

| macOS | Windows / Linux | 동작 |
|---|---|---|
| `⌘O` / `⇧⌘O` | `Ctrl+O` / `Ctrl+Shift+O` | 파일 열기 / 자막 파일 열기 |
| `⌘C` / `⇧⌘C` / `⇧⌘S` | `Ctrl+C` / `Ctrl+Shift+C` / `Ctrl+Shift+S` | 현재 프레임 이미지 복사 / 프레임 정보 복사 / PNG 저장 (10-bit 소스는 16-bit PNG) |
| `⇧⌘E` / `⌥⌘E` | `Ctrl+Shift+E` / `Ctrl+Alt+E` | 이 영상 인코딩 / 영상 일괄 인코딩 |
| `⌘,` / `⌘/` | `Ctrl+,` / `F1` | 설정 / 단축키 도움말 |

## 오디오

- 정방향 재생 중에 소리가 납니다. **배속 0.25×~4×는 피치 보정**(FFmpeg atempo: 속도만 바뀌고 음높이 유지),
  그 밖의 배속·역재생·프레임 단위 이동·정지 중에는 무음입니다.
- 영상 시계가 기준입니다(TPlayer는 프레임을 건너뛰지 않으므로). 출력 버퍼를 채울 때마다 "다음에 들릴 샘플"을
  그때 화면이 보여 줄 시각과 비교해, 시작·탐색·큰 오차는 무음 삽입/샘플 버림으로 샘플 단위로 맞추고,
  출력 장치 클럭 오차 같은 작은 드리프트는 ±0.5% 읽기 속도 조절로 들리지 않게 따라갑니다.
  디코더가 늦어 화면이 기다리면 소리도 멈췄다가 화면 위치에서 다시 이어집니다.
- 출력 지연: macOS는 Core Audio가 알려 주는 장치 지연(블루투스 포함, 예: AirPods 170ms)을 반영하고,
  Windows·Linux는 출력 버퍼 크기를 씁니다(블루투스는 아래 보정 단축키로 맞추세요). 재생 중에 출력 장치가 바뀌면
  (이어폰 연결 등) 지연을 다시 읽고 소리를 화면에 다시 맞춥니다.
- 재생 중 시크바를 클릭/드래그하면 IINA처럼 새 위치에서 계속 재생합니다.
- 다채널(5.1 등)은 스테레오로 다운믹스. 탐색 후 첫 샘플까지 정확(MP4 프라이밍·MP3/AAC/Opus 프리롤 처리).
- 음소거·볼륨(컨트롤러, `M`, 볼륨 단축키), **Audio 메뉴**에서 오디오 트랙 선택.
- **오디오 싱크 보정**: 0.1초 단위로 소리를 빠르게/늦게(mpv와 같은 키, [단축키](#소리--자막) 참고). 현재 값은 OSD와 사이드바
  FILE ▸ Audio delay에 나오고 창(파일)마다 따로 유지됩니다(트랙을 바꿔도 유지).

## 자막

IINA와 같은 방식으로 찾고 그립니다.

- **자동 로드**: 영상과 같은 폴더(또는 옆의 `Subs`/`Subtitles` 폴더)에서 영상 이름으로 시작하는 자막 파일
  (`movie.srt`, `movie.ko.smi` …)을 불러옵니다. 외부 파일이 우선(사용자 언어 — 예: `ko`, `kor`, `한글` — 가
  이름에 있으면 그것), 없으면 내장 자막 중 default/forced 표시된 트랙 또는 사용자 언어 트랙을 켭니다.
- **형식**: SRT, ASS/SSA, WebVTT, SAMI(.smi), MicroDVD, MPL2 등 텍스트 자막과 MKV/MP4 내장 자막(ASS, SRT, mov_text),
  비트맵 자막 PGS(.sup, 블루레이), VobSub(.idx/.sub), DVB.
- **문자 인코딩**: UTF-8이 아닌 파일은 인코딩을 감지해 변환합니다. 한·중·일(CP949/EUC-KR, Shift_JIS, EUC-JP, GB18030, Big5),
  BOM 없는 UTF-16, 키릴(Windows-1251, KOI8-R)·그리스·터키·히브리·아랍·태국·중동부 유럽·발트·베트남 Windows 코드페이지,
  서유럽(Windows-1252) 등.
- **렌더링**: 텍스트 자막은 IINA(mpv)와 같은 **libass**로 그립니다 (ASS 스타일·위치·페이드·MKV 첨부 폰트 지원,
  스타일 없는 자막은 mpv 기본값: 크기 55/720, 3px 외곽선). 비트맵 자막은 자막 캔버스에서 화면 크기로 스케일합니다.
- **프레임 정확**: 자막은 표시 중인 프레임의 pts로 결정되고 그림과 같은 렌더 패스에서 바뀝니다.
  사이드바 SUBTITLES에 현재 큐의 시작→끝 시각, **표시되는 프레임 범위**(예: `frames 361 – 362 (2)`), 텍스트가 나옵니다.
- 확대 중에도 자막은 "창에 맞춤" 크기 기준으로 그려져 읽을 수 있는 크기로 남습니다.
- 프레임 이미지 복사/PNG 저장에는 자막이 들어가지 않습니다(분석용 원본).
- 메뉴 **Subtitles**: 표시/숨김, 트랙 선택, 다음 트랙, 자막 파일 열기(또는 창에 끌어다 놓기),
  이전/다음 자막 줄로 이동(그 큐가 시작하는 프레임), 싱크 보정(0.2초 단위, 사이드바의 "Shown on" 프레임 범위도
  보정값 기준), 글자 크기.

## 일괄 인코딩

여러 영상을 분석하기 좋은 형식(예: 모든 프레임이 키프레임인 all-intra)으로 한꺼번에 바꿉니다.

| 어디서 | 방법 |
|---|---|
| macOS Finder | 영상 파일이나 폴더를 선택하고 우클릭 → **서비스 → TPlayer로 인코딩** |
| Windows 탐색기 | 우클릭 → **TPlayer로 인코딩** (설정에서 켜기, 사용자 레지스트리 HKCU에 등록). 여러 파일을 고르면 한 창에 모입니다. |
| 앱 안 | **File → Encode This Video…** / **Encode Videos…** |
| 명령행 | `TPlayer --encode 파일/폴더...` |

macOS 서비스는 앱이 등록된 위치(예: `/Applications/TPlayer.app`)에서 한 번 실행되면 나타납니다. 안 보이면
시스템 설정 → 키보드 → 키보드 단축키 → 서비스 → 파일 및 폴더에서 켜져 있는지 확인하세요.

| 옵션 | 선택지 |
|---|---|
| **형식** | H.264 MP4, HEVC MP4(10-bit 원본은 10-bit 유지), AV1 MP4, ProRes 422 HQ MOV, **PNG 시퀀스** (영상마다 폴더 하나, 파일 번호 = TPlayer 프레임 번호, 10-bit 원본은 16-bit PNG) |
| **인코더** | 소프트웨어(x264/x265, 화질 우선) / 하드웨어(macOS VideoToolbox, Windows Media Foundation, 빠름) — H.264·HEVC. Linux는 소프트웨어만 |
| **화질** | Visually lossless / High / Standard / Small file (코덱별 CRF·품질값으로 변환) |
| **키프레임** | 기본 / 1초마다 / **모든 프레임(all-intra)** — 어떤 플레이어에서도 프레임 이동이 즉시 |
| **해상도** | 원본, 2160p~480p (작은 영상은 키우지 않기) |
| **오디오** | AAC 192k / 원본 복사 / 제거 |
| **기타** | 하위 폴더 포함 |

- **프레임 보존**: 모든 프레임을 원래 타임스탬프 그대로 인코딩합니다(`-fps_mode passthrough`, 입력 타임베이스 유지).
  편집 리스트 MP4, VFR, 중복 타임스탬프 파일에서도 출력 프레임 N = 원본 프레임 N ([검증 도구](#검증-도구) 참고).
- 결과는 고른 폴더에 같은 이름(+새 확장자)으로 저장되고, 이미 있으면 `이름 (2).mp4`처럼 번호를 붙입니다(**덮어쓰지 않음**).
  인코딩 중인 파일은 숨김 임시 폴더에 만들어지므로 중단해도 반쪽짜리 파일이 남지 않습니다.
- 마지막 설정은 기억됩니다. 인코딩은 `ffmpeg` 도구로 하며, 배포 빌드(macOS `build/dist`, Windows zip)는 앱 안에 들어 있습니다.

## 동작 방식

```
파일 열기 ─▶ 패킷 전체 스캔(디코드 없음, 백그라운드) ─▶ MediaIndex: 프레임 번호 ↔ pts/패킷, 키프레임 목록
                │                                         (스캔 중에는 번호가 확정된 앞부분만, 점점 늘어남)
                                                  │
 화면(포커스 프레임, 이동 방향) ──▶ DecodeEngine (백그라운드 스레드)
                                     ├ 포커스 프레임이 없으면: 그 프레임 앞의 키프레임으로 정확히 seek → 디코드
                                     ├ 디코더가 이미 앞에 있으면 seek 없이 이어서 디코드
                                     ├ 지나가는 모든 프레임을 캐시 (메모리 예산 내, 포커스에서 먼 것부터 제거)
                                     └ 한가할 때 진행 방향 쪽(뒤로 가는 중이면 이전 GOP)을 미리 디코드
```

- **프레임 번호는 시간에서 계산하지 않습니다.** 디코드된 각 프레임은 pts(중복 pts면 디코더 출력 순서,
  pts가 없으면 원본 패킷의 파일 위치)로 인덱스에 정확히 매핑됩니다. VFR, edit list(트림된 MP4), open GOP,
  pts 중복 파일 모두 테스트했습니다.
- **인덱싱을 기다리지 않습니다.** 패킷 스캔은 별도 스레드에서 돌고, 스캔한 앞부분 중 번호가 더는 바뀔 수 없는 프레임
  (이후 패킷은 dts가 커지고 pts ≥ dts이므로, 마지막 패킷들의 dts보다 앞선 pts의 프레임)으로 **부분 인덱스**를
  수시로 만들어 넘깁니다. 창은 첫 부분 인덱스(첫 512개 패킷)가 나오는 즉시 열려 재생되고, 그 범위 안에서는 프레임 번호와
  이동이 모두 정확합니다. 아직 인덱싱되지 않은 곳으로 가려 하면(끝으로, 시크바, 먼 프레임 번호·시각, 다음 키프레임·자막이
  그 너머일 때) 컨트롤러 위에 작은 알림(`Indexing frames… 42%`)만 띄우고 움직이지 않습니다. 재생이나 그림 단위 이동이
  인덱싱을 따라잡으면 마지막으로 인덱싱된 프레임에서 기다렸다가 이어 갑니다. 스캔이 끝나면 최종 인덱스가 부분 인덱스의
  앞부분과 같은지 확인하고, 다르면(타임스탬프가 거꾸로 가는 손상 파일) 캐시를 비우고 같은 그림의 최종 번호로 옮깁니다.
  스캔 자체는 파일을 순서대로 읽는 일이라(3.3 GB를 페이지 캐시에서 0.33초) 여러 스레드로 나눠도 빨라지지 않습니다.
- **디코딩은 FFmpeg 멀티스레드 소프트웨어 디코더**를 씁니다. 하드웨어 디코더(VideoToolbox 등)는 프레임마다 동기식이라
  GOP 하나를 디코드하는 속도가 5~7배 느렸고(랜덤 점프 지연에 직결), 테스트 중 open-GOP H.264에서 seek 후
  **다른 프레임의 그림을 반환**하는 경우가 있어 쓰지 않습니다.
- 디코드 결과는 원래 YUV 형식 그대로(NV12/P010/NV16/P210/NV24/P410, 비트 손실 없음) 캐시하고, 셰이더에서
  스트림의 행렬·범위로만 RGB로 바꿔 그립니다(색 관리 없음: 분석용으로 값이 예측 가능). 그림, 자막, 프레임 번호는
  같은 화면 갱신에서 바뀝니다.
- 정확한 키프레임 seek: 컨테이너마다 seek 기준(dts/pts)이 달라 FFmpeg seek이 엉뚱한 곳에 떨어질 수 있으므로,
  목표 키프레임 패킷(pts로 확인)이 나올 때까지 패킷을 건너뛰고, 지나쳤으면 더 앞에서 다시 seek합니다.

### 화면 출력

- OpenGL 텍스처에 디코더 출력(YUV)을 그대로 올리고 셰이더에서 RGB로 바꿉니다(macOS Core Profile 3.2,
  Windows/Linux OpenGL 2.1 이상). OpenGL을 쓸 수 없으면(원격 데스크톱, 오래된 드라이버, `TPLAYER_SOFTWARE=1`)
  소프트웨어 렌더러로 바뀝니다. 사용 중인 렌더러는 사이드바 CACHE ▸ Decoder에 나옵니다.
- 컨트롤러·OSD 같은 오버레이는 wxGraphicsContext로 그려 영상 위에 합성합니다(플랫폼과 무관하게 같은 모양).

### 멀티플랫폼 구조

코드는 하나입니다: **wxWidgets** C++ 앱 + UI 없는 C++ 코어 + FFmpeg C 레이어. 메뉴·창·대화상자는 각 OS의 기본
컨트롤(macOS Cocoa, Windows Win32, Linux GTK 3)이고, 소리는 miniaudio(Windows WASAPI, macOS Core Audio,
Linux PulseAudio/ALSA)로 냅니다.

플랫폼별 코드는 다음뿐이며, 같은 영상에서 **모든 프레임의 그림이 플랫폼과 무관하게 동일**합니다(검증 도구의 digest로 비교).

- OS API 호출(`src/app/Platform*.{mm,cpp}`): 타이틀바, 창 비율·크기 애니메이션, 클립보드, 최근 문서,
  Finder 서비스 / 탐색기 메뉴, 메모리 압박, 화면에 그린 컨트롤의 접근성 등
- 오디오 출력 지연
- 코어의 메모리 크기·스레드 우선순위·문자 인코딩 변환·ffmpeg 실행·하드웨어 인코더 이름·(macOS) 영상 형식 판별

단일 실행은 Windows/Linux에서 wxSingleInstanceChecker + wxWidgets IPC, macOS에서 Launch Services로 처리합니다.

## 검증 도구

`tplayer-verify`는 엔진이 돌려주는 프레임이 정확한지, 얼마나 빠른지를 실제 파일로 확인합니다.

```bash
./scripts/make-test-videos.sh          # testdata/ 에 테스트 영상 10종 생성 (프레임 번호 바코드 포함)
build/tplayer-verify [--quick] [--budget-mb N] [--naive 횟수] [--hw] 파일...   # 프레임 정확도·지연
scripts/make-test-subtitles.py testdata/subs testdata/h264_b3_g250.mp4 testdata/vp9_720p.webm   # Pillow 필요
build/tplayer-verify --subs testdata/subs/movie.mp4 [자막파일...] [--png 출력폴더] [--size WxH] [--bench]
build/tplayer-verify --audio [--seconds N] 파일...   # 오디오 디코더 ↔ ffmpeg 샘플 비교, 탐색 정확도·시간
build/tplayer-verify --audio-deep 파일         # 긴 파일 깊은 위치 탐색
build/tplayer-verify --changes 영상 [시작] [개수] [dump]   # 같은 그림 판정(그림 단위 이동) 보정용 차이값
build/tplayer-verify --encode --out 출력폴더 [--presets h264,hevc,...] [--robustness] 영상...
```

| 모드 | 확인하는 것 |
|---|---|
| 기본 | 파일 전체를 순차 디코드한 결과를 기준으로, 엔진이 (끝에서부터 한 프레임씩 뒤로 / 30Hz 키 반복 / 랜덤 점프 / 앞으로) 돌려주는 모든 프레임의 픽셀 해시를 비교합니다. 테스트 패턴의 바코드(좌상단 16개 블록 = 프레임 번호)가 있으면 프레임 번호와 그림이 일치하는지도 확인하고, 모든 프레임 해시의 **digest**를 출력합니다(플랫폼 간 비교용). 또 **부분 인덱스**를 검사합니다: 패킷 몇 개를 읽은 시점이든 그 뒤의 패킷이 확정 경계보다 앞에 오지 않는지(`frontier violations`), 40개 시점의 부분 인덱스가 최종 인덱스의 앞부분과 같은지(`prefix mismatches`), 부분 인덱스 끝까지 재생하다 인덱스가 커질 때 엔진이 맞는 그림을 주는지(`growing index`). |
| `--naive` | 일반 플레이어 방식(매번 키프레임 seek → 디코드)의 한 프레임 뒤로 시간을 같이 잽니다. |
| `--hw` | 하드웨어 디코더(VideoToolbox 등)로 같은 검사를 합니다(앱은 쓰지 않음, [동작 방식](#동작-방식) 참고). |
| `--encode` | 앱과 같은 인코딩 코드로 프리셋(H.264 SW/HW/all-intra 720p, HEVC SW/HW, AV1, ProRes, PNG)을 돌려 **프레임 수, 프레임별 타임스탬프(오차 ≤1ms), 바코드로 본 프레임 동일성**, all-intra 프리셋의 키프레임 수, PNG 파일 이름을 원본과 비교합니다. `--robustness`는 같은 이름 두 번(→ `(2)`), 중단 시 정리, 오류 메시지, 오디오 복사를 확인합니다. |
| `--subs` | 각 자막 트랙을 디코드해 큐마다 표시되는 프레임 범위를 출력합니다(바로 앞 프레임에 같은 큐가 보이면 실패). `--png`는 큐 시작 프레임의 렌더 결과, `--bench`는 전 프레임 렌더 시간을 측정합니다. |

### 측정 결과

Apple M4, `--budget-mb 2048 --naive 60`, 소프트웨어 디코딩. 모든 파일 wrong pixels 0 / missing 0.

| 파일 | GOP | 일반 방식 1프레임 뒤로 | ← 30Hz 연속 시 즉시 표시 | 최악 대기 |
|---|---|---|---|---|
| H.264 1080p60 | 250 | 65 ms | 300/301 | 89 ms |
| H.264 1080p open-GOP | 600 | 222 ms | 300/301 | 125 ms |
| HEVC 4K60 | 300 | 377 ms | 300/301 | 213 ms |
| HEVC 10-bit open-GOP | 120 | 132 ms | 299/301 | 123 ms |
| VP9 720p | 150 | 48 ms | 300/301 | 30 ms |
| ProRes 422 HQ (all-intra) | 1 | 4 ms | 56/61 | 8 ms |

“일반 방식”은 `[naive]` 평균, 나머지 두 칸은 `[B]`(파일 중간에서 30Hz로 뒤로, 캐시 비운 상태)의 결과입니다.
“최악 대기”는 새 GOP에 처음 들어갈 때 한 번 발생하며, 이후 그 GOP 안에서는 앞/뒤 모두 즉시입니다.

### 앱 자동 조작

`TPlayer --test --script 명령.txt 영상` (설정 저장소 분리, 소리 0, 창을 앞으로 가져오지 않음). 스크립트는 첫 부분
인덱스가 나오면(인덱싱 중) 시작합니다. `TPLAYER_TEST_INDEX_DELAY_MS=N`을 주면 스캔이 512패킷마다 N ms 쉬어 인덱싱 중의
동작을 볼 수 있습니다(`--test`일 때만).

| 명령 | 동작 |
|---|---|
| `wait 초` | 기다리기 |
| `indexed` | 파일 전체의 인덱싱이 끝날 때까지 기다리기 |
| `key 키 [횟수]`, `type 글자`, `action 메뉴 항목` | 키 입력, 프레임 이동 입력란에 글자 입력, 메뉴 실행 |
| `drop 파일`, `resize W H`, `controls`, `raise` | 파일 끌어다 놓기, 창 크기, 컨트롤러 항상 표시, 창 앞으로 |
| `shot 파일.png`, `windowshot 파일.png [창 제목]` | 영상 영역 캡처, 창 전체 캡처(macOS) |
| `show welcome\|settings\|encoder 파일\|encode 출력폴더` | 다른 창 열기 |
| `sidebar 파일`, `shortcuts 파일`, `state 파일` | 사이드바 내용, 단축키 도움말, 플레이어 상태 저장 |
| `quit` | 종료 |

## 저장소 구성

| 경로 | 내용 |
|---|---|
| `src/vdecoder/` | C: 패킷 스캔(자막 패킷도 같은 패스에서 수집), 정확한 키프레임 seek, 디코드 → VDImage. `audio.c`: 오디오 디코드 → 스테레오 float, 샘플 정확 탐색. `subtitles.c`: 자막 디코드(FFmpeg) + 렌더(libass / 비트맵 스케일) |
| `src/core/` | C++ (UI 없음): MediaIndex·FrameMapper, DecodeEngine·FrameCache, Frame(FrameSignature, PixelProbe), FrameExport(RGB 변환: PNG·클립보드·소프트웨어 렌더러), VideoSource, Subtitles(인코딩 감지, 자동 로드), AudioDecoder, BatchEncoder(옵션 → ffmpeg 인자, 입력 스캔, 실행·진행률·스테이징), Subprocess(ffmpeg 실행), Util(UTF-8 경로·문자 인코딩 변환·플랫폼 정보) |
| `src/app/` | wxWidgets 앱 (아래 표) |
| `src/verify/` | `tplayer-verify` (정확도·지연·인코딩·오디오·자막·그림 변화 검사) |
| `CMakeLists.txt`, `cmake/` | 빌드 (core 라이브러리, tplayer-verify, TPlayer 앱: `cmake/app.cmake`), Windows 툴체인 |
| `resources/` | 아이콘(PNG, ICO, macOS icns), Windows .rc, macOS Info.plist |
| `third_party/` | miniaudio.h (public domain / MIT-0) |
| `docker/` | Linux 빌드·테스트, Windows 크로스 빌드 이미지 |
| `.github/workflows/` | CI: macOS·Windows 패키지 빌드와 검사, 태그를 push하면 릴리스 |
| `packaging/linux/` | AppImage의 데스크톱 파일 |
| `scripts/` | `build-mac.sh`, `build-windows.sh`, `build-ffmpeg-windows.sh`(Windows용 FFmpeg), `build-appimage.sh`, `third-party.py`(THIRD-PARTY.txt), `linked-libs.py`(Windows 링커 맵 → THIRD-PARTY), `ci-verify.sh`(CI 검사), `test-linux.sh`, `msys2-fetch.py`, `make-test-videos.sh`, `make-test-subtitles.py`, `make-icon.swift`(아이콘을 코드로 그림), `make-icon-assets.sh` |
| `docs/` | README에 쓰는 스크린샷 |

`src/app/`:

| 파일 | 역할 |
|---|---|
| `App` | 시작·인자·단일 실행, 웰컴/설정/인코딩 창 관리, 최근 파일, 종료 확인 |
| `Commands` | 명령 표 하나 → 메뉴 바, 키 처리, 도움말 (플랫폼별 키 표기) |
| `PlayerFrame` | 플레이어 창: 재생 클럭, 이동·탐색, 오디오·자막 동기, 컨트롤러 조작, 스크립트 |
| `VideoCanvas` | OpenGL / 소프트웨어 렌더러, 확대·이동, 마우스·휠·핀치 |
| `Overlays` | 컨트롤러(시크바 포함), OSD, 프레임 이동 입력란, 안내 상자 (wxGraphicsContext) |
| `Sidebar` | 프레임 정보 사이드바 |
| `AppWindows` | 웰컴 창, 설정, 단축키 도움말, 정보 |
| `EncodeWindow` | 일괄 인코딩 창 |
| `AudioPlayer` | miniaudio + atempo, 영상 시계 동기 (`AudioLatency`: 출력 지연) |
| `Settings` | 설정 저장(wxConfig) |
| `Theme`, `WxText`, `Background` | 색·글꼴, UTF-8 ↔ wxString·표시 형식, 백그라운드 작업 |
| `Platform*.mm/cpp` | macOS(Cocoa) / Windows / GTK 전용 기능(접근성 포함) |

## 한계와 다음 단계

- 처음 열 때 파일 전체를 한 번 읽어 인덱스를 만듭니다(SSD에서 GB당 수백 ms). 그동안에도 재생·이동은 되지만
  마지막 프레임·시크바·아직 읽지 않은 위치로는 인덱싱이 끝난 뒤에 갈 수 있고, 파일에 든 자막도 그때 나타납니다.
- HDR(PQ/HLG)은 톤매핑 없이 표시합니다.
- Linux는 x86_64 AppImage만 배포합니다(Flatpak, arm64 없음). Linux 데스크톱에서 직접 써 본 검증은 CI의 Xvfb 실행뿐입니다.
- 플레이리스트 없음, 두 번째 자막 동시 표시 없음, 자막 온라인 검색 없음.
- 아이디어: 두 영상 A/B 비교(동기 스텝), 프레임 차이(diff) 보기, 픽셀 격자 오버레이, 구간 마커/메모.

## 라이선스

[GNU General Public License v3.0](LICENSE). 배포판에는 GPL로 빌드한 FFmpeg(x264·x265 포함)와 wxWidgets(wxWindows Library Licence),
libass(ISC) 등이 함께 들어갑니다. 각각의 버전·라이선스와 그 버전의 소스 위치는 패키지마다 `THIRD-PARTY.txt`에
적혀 있습니다(`scripts/third-party.py`가 Homebrew·MSYS2·dpkg 정보로 만듦). `third_party/miniaudio.h`는 퍼블릭 도메인(또는 MIT-0)입니다.
