#!/bin/bash
# The MP4 writer and sound encoder, checked with ffmpeg.
cd "$(dirname "$0")"; T=$(mktemp -d); bad=0
gcc -g -O1 -fsanitize=address,undefined -fno-sanitize=shift,signed-integer-overflow -w -I../src -I../lib/vo_aacenc/src test_mp4.c ../src/mp4.c ../lib/vo_aacenc/src/*.c -lm -o $T/t || exit 1
ffmpeg -v error -f lavfi -i sine=440:r=48000:d=30 -ac 1 -f s16le $T/a.s16
for s in 1280x720 720x1280; do
  ffmpeg -v error -y -f lavfi -i testsrc2=s=$s:r=30:d=20 -c:v libx264 -profile:v baseline -g 30 -bf 0 -x264-params repeat-headers=1:sliced-threads=0 -threads 1 -b:v 4M -f h264 $T/v.h264
  ffmpeg -v error -y -f lavfi -i testsrc2=s=$s:d=1 -frames:v 1 $T/p.jpg
  ASAN_OPTIONS=detect_leaks=0 $T/t $T/v.h264 $T/a.s16 $T/p.jpg $T/o.mp4 ${s/x/ } || bad=1
  E=$(ffmpeg -v warning -i $T/o.mp4 -f null - 2>&1); [ -z "$E" ] || { echo "FAIL decode: $E"; bad=1; }
  I=$(ffprobe -v error -count_frames -show_entries stream=codec_name,width,height,nb_read_frames,duration,color_space,sample_rate -of csv=p=0 $T/o.mp4 | tr '\n' ' '); echo "  $I"
  case "$I" in "h264,${s/x/,},bt709,"*",600 aac,48000,"*) ;; *) echo "FAIL streams"; bad=1;; esac
  ffmpeg -v error -y -i $T/o.mp4 -map 0:v -c copy -f h264 $T/b.h264; cmp <(ffmpeg -v error -i $T/v.h264 -f md5 -) <(ffmpeg -v error -i $T/b.h264 -f md5 -) || { echo FAIL pictures differ; bad=1; }
  F=$(ffmpeg -v info -i $T/o.mp4 -af volumedetect -f null - 2>&1 | grep mean_volume); echo "  ${F##*]}"; done
[ $bad = 0 ] && echo "video: ALL PASS" || echo "video: FAILED"; cp $T/o.mp4 /tmp/o.mp4; rm -rf $T
