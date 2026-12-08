#!/bin/bash
# 자체 점검용 시퀀스·동영상 만들기.  사용법: make-test-media.sh <폴더>
set -e; D="$1/media"; rm -rf "$D"; mkdir -p "$D"; F="ffmpeg -v error -y"
mk() { mkdir -p "$D/$1"; $F -f lavfi -i "$2" -frames:v $3 -start_number ${4:-1} ${5} "$D/$1/SEQ_%05d.png"; }
mk shot_010_001 "mandelbrot=s=1920x1080:r=30:start_scale=2:end_pts=200" 40 101
mk shot_010_002_한글 "testsrc2=s=1920x1080:r=30" 30
mk shot_010_003_alpha "color=c=red@0.0:s=1280x720,format=rgba,geq=r='X/5':g=180:b='Y/3':a='255*lt(hypot(X-400-N*10,Y-360),200)'" 20
rm "$D"/shot_010_001/SEQ_00{110,115,116}.png
head -c 20000 "$D/shot_010_001/SEQ_00120.png" > "$D/t" && mv "$D/t" "$D/shot_010_001/SEQ_00120.png"; : > "$D/shot_010_001/SEQ_00125.png"
$F -f lavfi -i "smptebars=s=1920x1080" -frames:v 1 "$D/shot_010_001/SEQ_00130.png"
mkdir -p "$D/shot_010_001/x" && rmdir "$D/shot_010_001/x"
$F -f lavfi -i "testsrc2=s=1920x1080:r=30" -f lavfi -i "sine=440" -t 6 -c:v libx264 -bf 3 -g 250 -pix_fmt yuv420p -c:a aac "$D/video.mp4"
$F -f lavfi -i "testsrc2=s=1280x720:r=24" -t 2 -c:v prores_ks -profile:v 4444 -pix_fmt yuva444p10le "$D/prores.mov"
