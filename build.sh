#!/bin/bash
# 리눅스에서 윈도우용 SID Player를 만듭니다.  사용법: VERSION=1.0.0 IMGUI=<imgui> FF=<ffmpeg 설치 위치> ./build.sh
set -e
cd "$(dirname "$0")"; V=${VERSION:-0.0.0}; O=build; mkdir -p $O; rm -f $O/imgui_impl_dx11.o
CXX=x86_64-w64-mingw32-g++; CF="-std=c++20 -O2 -DNDEBUG -DAPP_VERSION=\"$V\" -I$IMGUI -I$IMGUI/backends -I$FF/include -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -ffunction-sections -fdata-sections"
for f in src/main src/app src/media src/model src/update src/log src/assoc src/winfont src/imgui_dx11_cleartype $IMGUI/imgui $IMGUI/imgui_draw $IMGUI/imgui_tables $IMGUI/imgui_widgets $IMGUI/backends/imgui_impl_win32; do
  o=$O/$(basename $f).o; if [ ! -f $o ] || [ $f.cpp -nt $o ] || [[ $f == src/* ]]; then echo "CXX $f"; $CXX $CF -c $f.cpp -o $o & fi; [ $(jobs -r | wc -l) -ge 3 ] && wait -n
done; wait
x86_64-w64-mingw32-windres -c 65001 -I src "-DVER_RC=${V//./,},0" "-DVER_STR=\\\"$V\\\"" src/app.rc $O/app.res.o
mkdir -p dist
$CXX -municode -mwindows -static -Wl,--gc-sections,-Map,$O/app.map -s $O/*.o "$FF"/bin/*.dll -ld3d11 -ldxgi -ld3dcompiler_47 -ldwmapi -luxtheme -limm32 -lwinhttp -lbcrypt -lole32 -luuid -lshell32 -lshlwapi -lpsapi -lwinmm -lgdi32 -o "dist/SID Player.exe"
cp $FF/bin/*.dll dist/; ls -la dist
