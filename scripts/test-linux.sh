#!/bin/bash
# Linux build + checks inside tplayer-linux-dev:
#   docker run --rm -v $SRC:/src:ro -v $OUT:/out -v $MEDIA:/media:ro tplayer-linux-dev /src/scripts/test-linux.sh
# 1. builds, 2. frame accuracy (tplayer-verify), 3. a scripted run of the app under Xvfb (screenshots + state).
# $MEDIA: the test videos of scripts/make-test-videos.sh (testdata/), with subs/movie.mp4 from make-test-subtitles.py.
set -euo pipefail
B=/out/build-linux
cmake -S /src -B $B -G Ninja -DCMAKE_BUILD_TYPE=Release > /out/cmake-linux.log 2>&1 || { tail -40 /out/cmake-linux.log; exit 1; }
cmake --build $B 2>&1 | grep -E 'error|warning: |FAILED' || true
M=/media
$B/tplayer-verify --quick $M/h264_b3_g250.mp4 $M/dup_pts.mkv $M/editlist_trim.mp4 $M/vfr.mkv $M/prores.mov \
    $M/vp9_720p.webm $M/av1_720p.mp4 $M/hevc10_opengop.mkv $M/h264_opengop_g600.mkv > /out/verify-linux.txt 2>&1 || true
cat > /out/script.txt <<SCRIPT
wait 3
key K
key Home
wait 0.5
state /out/state.txt
key .
key .
wait 0.4
state /out/state.txt
action Frame Info Sidebar
action Next Subtitle Line
wait 1
state /out/state.txt
sidebar /out/sidebar.txt
controls
shot /out/linux-shot1.png
key 2
wait 0.4
shot /out/linux-shot2.png
key F
key Space
wait 1.5
state /out/state.txt
key Space
show settings
show encoder $M/vp9_720p.webm
wait 1
quit
SCRIPT
rm -f /out/state.txt /out/linux-shot*.png
export LANG=ko_KR.UTF-8
VIDEO=$M/subs/movie.mp4; [[ -f $VIDEO ]] || VIDEO=$M/h264_b3_g250.mp4
timeout 90 xvfb-run -a -s "-screen 0 1920x1200x24" $B/TPlayer --test --script /out/script.txt $VIDEO > /out/app-linux.log 2>&1 \
    && echo "app exit 0" >> /out/app-linux.log || echo "app exit $?" >> /out/app-linux.log
