#!/bin/bash
# 필요한 코덱만 넣은 작은 FFmpeg(LGPL)를 윈도우용으로 만듭니다.  사용법: build-ffmpeg.sh <FFmpeg 소스> <설치 위치>
set -e
cd "$1"
./configure --prefix="$2" --cross-prefix=x86_64-w64-mingw32- --arch=x86_64 --target-os=mingw32 --enable-cross-compile --pkg-config=false \
 --enable-shared --disable-static --disable-everything --disable-programs --disable-doc --disable-network --disable-autodetect --disable-avdevice --disable-avfilter --disable-debug \
 --enable-zlib --enable-w32threads --enable-d3d11va --extra-ldflags="-static-libgcc -static" \
 --enable-protocol=file --enable-demuxer=mov,matroska,avi,mpegts,mpegps,asf,flv,wav,mp3,aac,mpegvideo,h264,hevc,m4v \
 --enable-decoder=h264,hevc,av1,vp8,vp9,mpeg1video,mpeg2video,mpeg4,msmpeg4v2,msmpeg4v3,wmv1,wmv2,wmv3,vc1,prores,dnxhd,cfhd,qtrle,rawvideo,v210,huffyuv,ffvhuff,utvideo,ffv1,magicyuv,mjpeg,png,tiff,targa,bmp,webp,aac,mp3float,ac3,eac3,flac,opus,vorbis,wmav1,wmav2,alac,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_f32le,pcm_u8,pcm_f32be,pcm_s32be \
 --enable-parser=h264,hevc,av1,vp8,vp9,mpegvideo,mpeg4video,mjpeg,png,aac,mpegaudio,ac3,flac,opus,vorbis,vc1 \
 --enable-bsf=h264_mp4toannexb,hevc_mp4toannexb,vp9_superframe_split,extract_extradata,av1_frame_split \
 --enable-hwaccel=h264_d3d11va,hevc_d3d11va,vp9_d3d11va,av1_d3d11va,h264_d3d11va2,hevc_d3d11va2,vp9_d3d11va2,av1_d3d11va2
make -j"$(nproc)" >/dev/null 2>make.err || { tail -20 make.err; exit 1; }
make install >/dev/null
