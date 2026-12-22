# SID Player

3ds Max·After Effects 작업용 동영상·이미지 시퀀스 플레이어 (윈도우 10/11, 64비트)

- 내려받기: [최신 설치 파일](https://github.com/min2786/sidplayer/releases/latest/download/SID-Player-Setup.exe)
- `main`에 올리면 GitHub Actions가 설치 파일을 만들고, 윈도우에서 설치·실행을 점검한 뒤 릴리즈합니다. 프로그램은 새 릴리즈를 찾아 알려 줍니다.

| 키 | 동작 |
|---|---|
| 스페이스바, 영상 더블클릭 | 재생 / 일시정지 |
| S | 멈춤 (처음 화면으로) |
| 휠 | 한 프레임씩 이동 (빠르게 굴리면 가속) |
| 마우스 뒤로 / 앞으로 버튼 | 1초 뒤로 / 앞으로 |
| ← → (Shift) | 1프레임 (10프레임) 이동 |
| I / O / Backspace | 구간 시작 / 끝 / 지우기 |
| Ctrl+휠, Ctrl+휠 버튼 | 확대·축소 (확대한 뒤 끌면 화면 이동) |
| A | 투명한 곳 체크무늬 |
| ↑ ↓ / M | 음량 / 음소거 |
| 휠 버튼, F | 전체 화면 (T: 전체 화면에서 프레임 보기) |
| 빈 곳 끌기 | 창 옮기기 |
| Ctrl+C | 현재 화면 복사 |
| F12 | 로그 |
| Tab | 화면 정보 표시 |

이미지: PNG, JPG, TGA, TIF, BMP, WebP. 동영상: MP4, MOV(ProRes·Animation 포함), AVI, MKV, WMV 등.

직접 만들기(리눅스): `scripts/build-ffmpeg.sh <FFmpeg 소스> <설치 위치>` 다음 `IMGUI=... FF=... VERSION=1.0.0 ./build.sh`
