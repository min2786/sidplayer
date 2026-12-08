#pragma once
#include "media.h"
#include <d3d11.h>
struct AppHost {                       // main.cpp 가 제공
    HWND hwnd; ID3D11Device* dev; ID3D11DeviceContext* ctx; float scale = 1; bool fullscreen = false, updateNow = false;
    float captionRight = 0;            // 제목줄에서 이 x(픽셀)까지는 창 이동 영역
    std::wstring shot;                 // 자체 점검용 화면 저장 경로
    void wake(); void setFullscreen(bool); void quit();
};
extern AppHost host;
void appInit(bool selftest, const std::wstring& dir);
void appOpen(const std::vector<std::wstring>& paths);
bool appTick();                        // 뒤쪽 일 처리. 다시 그려야 하면 true
double appWait();                      // 다음 처리까지 기다릴 시간(초)
void appDraw();
void appShutdown();
