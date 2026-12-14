#!/bin/bash
# Checks a package on CI: makes two short test videos with the packaged ffmpeg (frame numbers as barcodes,
# as in scripts/make-test-videos.sh) and runs tplayer-verify --quick on them. Also proves that the bundled
# ffmpeg loads its libraries.
#   scripts/ci-verify.sh FFMPEG TPLAYER-VERIFY WORK-FOLDER
#   CI_VERIFY_AV1=1: also an AV1 video (the libsvtav1 encoder, decoded with libdav1d)
set -euo pipefail
ffmpeg="$1" verify="$2" dir="$3"
mkdir -p "$dir"
BITS=""; for k in $(seq 0 15); do BITS="$BITS,drawbox=x=$((k*32)):y=0:w=32:h=32:color=white:t=fill:enable='mod(floor(n/$((1<<k))),2)'"; done
B="drawbox=x=0:y=0:w=512:h=32:color=black:t=fill$BITS"
ff() { "$ffmpeg" -hide_banner -loglevel error -y "$@"; }
ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 10 -vf "$B" -c:v libx264 -preset veryfast -bf 3 -g 120 \
   -pix_fmt yuv420p "$dir/h264_b3.mp4"
ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 10 -vf "$B" -c:v libx265 -preset fast -pix_fmt yuv420p10le \
   -x265-params keyint=90:open-gop=1:log-level=error "$dir/hevc10_opengop.mkv"
videos=("$dir/h264_b3.mp4" "$dir/hevc10_opengop.mkv")
if [[ "${CI_VERIFY_AV1:-}" == 1 ]]; then
    ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 4 -vf "$B" -c:v libsvtav1 -preset 10 -g 60 -pix_fmt yuv420p \
       "$dir/av1.mkv"
    videos+=("$dir/av1.mkv")
fi
"$verify" --quick "${videos[@]}"
