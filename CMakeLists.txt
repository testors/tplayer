# TPlayer: frame-accurate video player for macOS, Windows and Linux (wxWidgets).
#
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
#
# Needs wxWidgets >= 3.2 (core, base, gl), OpenGL, FFmpeg (avformat avcodec avutil swscale swresample
# avfilter) and libass (FFmpeg / libass found with pkg-config). Packaging: scripts/build-mac.sh,
# scripts/build-windows.sh (cross build), scripts/test-linux.sh.

cmake_minimum_required(VERSION 3.21)
# Oldest macOS TPlayer runs on, as LSMinimumSystemVersion in resources/macos/Info.plist.in says (before project()).
# The bundled libraries have to allow it too: scripts/build-mac.sh checks.
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET 15.0 CACHE STRING "Oldest macOS TPlayer runs on" FORCE)
endif()
project(TPlayer VERSION 2.0.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Windows (the cross build, cmake/mingw-clang64.cmake): every library linked in statically, the C++ runtime too, so
# the executables need no DLL but Windows' own. Windows Defender holds each executable file it has not seen before
# for seconds when it is first loaded: v2.0.1, with 43 DLLs, took tens of seconds to show its window the first time.
if(MINGW AND CMAKE_CROSSCOMPILING AND MSYS2_PREFIX)
  set(TPLAYER_STATIC_WINDOWS ON)
  set(CMAKE_FIND_LIBRARY_SUFFIXES .a)   # libass.a, not the import library libass.dll.a
  set(PKG_CONFIG_ARGN --static)         # and the libraries those need
  add_link_options(-static)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
  libavformat libavcodec libavutil libswscale libswresample libavfilter)
pkg_check_modules(LIBASS REQUIRED IMPORTED_TARGET libass)
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

if(WIN32)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _USE_MATH_DEFINES UNICODE _UNICODE)
endif()

set(VD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/vdecoder)

# ---- C decoder over FFmpeg: packet scan, exact keyframe seeks, decoding, subtitles (libass), audio
add_library(vdecoder STATIC ${VD_DIR}/vdecoder.c ${VD_DIR}/subtitles.c ${VD_DIR}/audio.c)
target_include_directories(vdecoder PUBLIC ${VD_DIR}/include PRIVATE ${VD_DIR})
target_link_libraries(vdecoder PUBLIC PkgConfig::FFMPEG PkgConfig::LIBASS ZLIB::ZLIB)
if(NOT WIN32 AND NOT APPLE)
  target_link_libraries(vdecoder PUBLIC m)
endif()
if(APPLE)
  # VTRegisterSupplementalVideoDecoderIfAvailable (VP9 / AV1 hardware decoding)
  target_link_libraries(vdecoder PUBLIC "-framework VideoToolbox")
endif()

# ---- Core (frame index, decode engine, subtitles, audio decoding, batch encoding): standard C++, no UI
add_library(tcore STATIC
  src/core/Util.cpp
  src/core/Subprocess.cpp
  src/core/MediaIndex.cpp
  src/core/VideoSource.cpp
  src/core/Frame.cpp
  src/core/FrameExport.cpp
  src/core/DecodeEngine.cpp
  src/core/Subtitles.cpp
  src/core/AudioDecoder.cpp
  src/core/BatchEncoder.cpp
)
target_include_directories(tcore PUBLIC src src/core)
target_link_libraries(tcore PUBLIC vdecoder Threads::Threads)
if(APPLE)
  target_link_libraries(tcore PUBLIC "-framework CoreFoundation" "-framework CoreServices" iconv)
endif()

option(TPLAYER_BUILD_APP "Build the wxWidgets application" ON)

# ---- Verification tool
add_executable(tplayer-verify
  src/verify/main.cpp
  src/verify/EncodeCheck.cpp
  src/verify/OtherChecks.cpp
  src/verify/SubtitleCheck.cpp
)
target_link_libraries(tplayer-verify PRIVATE tcore)
if(TPLAYER_STATIC_WINDOWS)
  # A map of where its code comes from: scripts/build-windows.sh lists the libraries in THIRD-PARTY.txt from it.
  target_link_options(tplayer-verify PRIVATE "-Wl,-Xlink=/map:$<TARGET_FILE:tplayer-verify>.map")
endif()

# ---- Application (wxWidgets)
if(TPLAYER_BUILD_APP AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/app/App.cpp)
  include(cmake/app.cmake)
endif()
