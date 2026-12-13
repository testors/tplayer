#!/bin/bash
# Generates the test videos used with tplayer-verify into testdata/ (git-ignored).
# Every frame carries its own frame number as a 16-bit barcode (32px blocks, top-left, white = 1),
# so frame identity can be checked automatically.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p testdata && cd testdata
BITS=""; for k in $(seq 0 15); do BITS="$BITS,drawbox=x=$((k*32)):y=0:w=32:h=32:color=white:t=fill:enable='mod(floor(n/$((1<<k))),2)'"; done
B="drawbox=x=0:y=0:w=512:h=32:color=black:t=fill$BITS"
ff() { ffmpeg -hide_banner -loglevel error -y "$@"; }
ff -f lavfi -i testsrc2=size=1920x1080:rate=60 -t 20 -vf "$B" -c:v libx264 -preset veryfast -bf 3 -g 250 -pix_fmt yuv420p h264_b3_g250.mp4
ff -f lavfi -i testsrc2=size=1920x1080:rate=30 -t 40 -vf "$B" -c:v libx264 -preset veryfast -bf 3 -g 600 -x264-params open-gop=1 -pix_fmt yuv420p h264_opengop_g600.mkv
ff -f lavfi -i testsrc2=size=1920x1080:rate=30 -t 20 -vf "$B" -c:v libx265 -preset fast -pix_fmt yuv420p10le -x265-params keyint=120:open-gop=1:log-level=error hevc10_opengop.mkv
ff -f lavfi -i testsrc2=size=3840x2160:rate=60 -t 10 -vf "$B" -c:v libx265 -preset ultrafast -pix_fmt yuv420p -tag:v hvc1 -x265-params keyint=300:bframes=4:log-level=error hevc_4k60_g300.mp4
ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 20 -vf "$B" -c:v libvpx-vp9 -deadline realtime -cpu-used 8 -g 150 -b:v 2M vp9_720p.webm
ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 20 -vf "$B" -c:v libsvtav1 -preset 10 -g 240 av1_720p.mp4 2>/dev/null
ff -f lavfi -i testsrc2=size=1920x1080:rate=24 -t 5 -vf "$B" -c:v prores_ks -profile:v 2 prores.mov
# Variable frame rate with unique timestamps
ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 20 -vf "$B,settb=1/1000,setpts='N/30/TB + 0.012*sin(N)/TB + if(gt(N,300),0.5/TB,0)'" \
   -fps_mode passthrough -enc_time_base:v 1/1000 -c:v libx264 -preset veryfast -bf 2 -g 90 vfr.mkv
# Broken muxing: duplicated timestamps (quantised to 1/30 s)
ff -f lavfi -i testsrc2=size=1280x720:rate=30 -t 20 -vf "$B,setpts='N/30/TB + 0.02*sin(N)/TB + if(gt(N,300),0.5/TB,0)'" \
   -fps_mode passthrough -c:v libx264 -preset veryfast -bf 2 -g 90 dup_pts.mkv
# MP4 trimmed mid-GOP (edit list)
ff -ss 3.37 -i h264_b3_g250.mp4 -c copy -t 10 editlist_trim.mp4
ls -la
