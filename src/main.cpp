// 창 만들기, 그리기 준비, 메시지 처리. 바뀐 것이 있을 때만 다시 그립니다.
#include "app.h"
#include "assoc.h"
#include "log.h"
#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>
#include <uxtheme.h>
#include <dxgi1_3.h>
#include <d3d10.h>
using namespace std;
AppHost host;
// NVIDIA 드라이버에서 두 번째 스왑체인의 Present가 멈추는 일이 있어, 작은 창은 스왑체인 없이
// 텍스처에 그린 뒤 메모리로 읽어 GDI로 붙입니다. (스왑체인은 플레이어 창 하나뿐)
struct Sub { HWND h = nullptr; ID3D11Texture2D *tex = nullptr, *read = nullptr; ID3D11RenderTargetView* rtv = nullptr; int w = 0, ht = 0; vector<uint32_t> bits; ImGuiContext* ctx = nullptr; bool shown = false, placed = false; POINT at{}; };
static vector<Sub> subs; static ImGuiContext* mainCtx = nullptr; static bool inFrame = false; static void frame();
static IDXGISwapChain* swap_ = nullptr; static ID3D11RenderTargetView* rtv = nullptr; static atomic<bool> posted{false}; static bool quitting = false, occluded = false; static UINT rw = 0, rh = 0; static WINDOWPLACEMENT place{sizeof place}; static int input = 3;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
void AppHost::wake() { if (!posted.exchange(true)) PostMessageW(hwnd, WM_APP + 1, 0, 0); }
void AppHost::quit() { quitting = true; wake(); }
void AppHost::setFullscreen(bool f) {
    if (f == fullscreen) return; fullscreen = f;
    if (f) { GetWindowPlacement(hwnd, &place); MONITORINFO m{sizeof m}; GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &m); SetWindowLongW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE); SetWindowPos(hwnd, HWND_TOP, m.rcMonitor.left, m.rcMonitor.top, m.rcMonitor.right - m.rcMonitor.left, m.rcMonitor.bottom - m.rcMonitor.top, SWP_FRAMECHANGED); }
    else { SetWindowLongW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE); SetWindowPlacement(hwnd, &place); SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED); }
    input = 3;
}
static void makeRtv() { ID3D11Texture2D* t; if (SUCCEEDED(swap_->GetBuffer(0, IID_PPV_ARGS(&t)))) { host.dev->CreateRenderTargetView(t, nullptr, &rtv); t->Release(); } }
static void openPaths(vector<wstring> v, bool external = false) { if (!v.empty()) { appOpen(v, external); input = 3; } }
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) input = 3; else if ((m >= WM_KEYFIRST && m <= WM_KEYLAST) || m == WM_NCMOUSEMOVE || m == WM_NCMOUSELEAVE || m == WM_MOUSELEAVE || m == WM_ACTIVATE || m == WM_PAINT || m == WM_SIZE || m == WM_SETFOCUS || m == WM_KILLFOCUS) input = 3;
    if (mainCtx) { auto old = ImGui::GetCurrentContext(); ImGui::SetCurrentContext(mainCtx); LRESULT r = ImGui_ImplWin32_WndProcHandler(h, m, w, l); ImGui::SetCurrentContext(old); if (r) return 1; }
    switch (m) {
    case WM_APP + 1: posted = false; return 0;
    case WM_NCCALCSIZE:
        if (w) { if (IsZoomed(h) && !host.fullscreen) { auto& r = ((NCCALCSIZE_PARAMS*)l)->rgrc[0]; UINT d = UINT(96 * host.scale); int fx = GetSystemMetricsForDpi(SM_CXFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d), fy = GetSystemMetricsForDpi(SM_CYFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d); r.left += fx; r.right -= fx; r.top += fy; r.bottom -= fy; } return 0; }
        break;
    case WM_WINDOWPOSCHANGED: { // 네 모서리를 언제나 직각으로
        static int sw = 0, sh = 0; RECT r; GetWindowRect(h, &r); int W = r.right - r.left, H = r.bottom - r.top; if ((W != sw || H != sh) && !IsIconic(h)) { sw = W; sh = H; SetWindowRgn(h, CreateRectRgn(0, 0, W, H), TRUE); } break; }
    case WM_NCACTIVATE: return DefWindowProcW(h, m, w, -1);
    case WM_NCPAINT: return 0;
    case 0x00AE: case 0x00AF: return 0; // 옛 테마가 제목줄을 덧그리지 않게
    case WM_NCHITTEST: {
        if (host.fullscreen) return HTCLIENT; RECT r; GetWindowRect(h, &r); int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l), b = int(6 * host.scale);
        if (!IsZoomed(h)) { bool L = x < r.left + b, R = x >= r.right - b, T = y < r.top + b, B = y >= r.bottom - b; if (T && L) return HTTOPLEFT; if (T && R) return HTTOPRIGHT; if (B && L) return HTBOTTOMLEFT; if (B && R) return HTBOTTOMRIGHT; if (L) return HTLEFT; if (R) return HTRIGHT; if (T) return HTTOP; if (B) return HTBOTTOM; }
        POINT p{x, y}; ScreenToClient(h, &p); if (p.y < 32 * host.scale && p.x < host.captionRight) return HTCAPTION; return HTCLIENT;
    }
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {LONG(1040 * host.scale), LONG(560 * host.scale)}; return 0;
    case WM_SIZE: if (w != SIZE_MINIMIZED) { rw = LOWORD(l); rh = HIWORD(l); } return 0;
    case WM_DPICHANGED: { host.scale = HIWORD(w) / 96.f; auto r = (RECT*)l; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); { auto old = ImGui::GetCurrentContext(); ImGui::SetCurrentContext(mainCtx); ImGui::GetStyle().FontScaleDpi = host.scale; ImGui::SetCurrentContext(old); } input = 3; return 0; }
    case WM_DROPFILES: { vector<wstring> v; auto d = (HDROP)w; UINT n = DragQueryFileW(d, ~0u, nullptr, 0); for (UINT i = 0; i < n; i++) { wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0); DragQueryFileW(d, i, s.data(), (UINT)s.size()); s.pop_back(); v.push_back(s); } DragFinish(d); SetForegroundWindow(h); openPaths(v); return 0; }
    case WM_COPYDATA: { auto c = (COPYDATASTRUCT*)l; if (c->dwData != 0x534944) return 0; wstring s((const wchar_t*)c->lpData, c->cbData / 2); vector<wstring> v; size_t p = 0; while (p < s.size()) { size_t e = s.find(L'\n', p); if (e == wstring::npos) e = s.size(); if (e > p) v.push_back(s.substr(p, e - p)); p = e + 1; } if (IsIconic(h)) ShowWindow(h, SW_RESTORE); SetForegroundWindow(h); openPaths(v, true); return 1; }
    case WM_ENTERSIZEMOVE: case WM_ENTERMENULOOP: logModal(1); SetTimer(h, 7, 8, nullptr); return 0;
    case WM_TIMER: if (w == 7 && !inFrame) frame(); return 0;
    case WM_EXITSIZEMOVE: case WM_EXITMENULOOP: logModal(-1); KillTimer(h, 7); input = 3; return 0;
    case WM_SYSCOMMAND: if ((w & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_CLOSE: quitting = true; return 0;
    case WM_ERASEBKGND: return 1;
    }
    return DefWindowProcW(h, m, w, l);
}
static void saveShot(IDXGISwapChain* sc, const wstring& path) {
    ID3D11Texture2D *t, *s; sc->GetBuffer(0, IID_PPV_ARGS(&t)); D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    if (SUCCEEDED(host.dev->CreateTexture2D(&d, nullptr, &s))) {
        host.ctx->CopyResource(s, t); D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(host.ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
            BITMAPFILEHEADER f{0x4D42, DWORD(54 + d.Width * d.Height * 4), 0, 0, 54}; BITMAPINFOHEADER i{40, (LONG)d.Width, -(LONG)d.Height, 1, 32}; if (FILE* o = _wfopen(path.c_str(), L"wb")) { fwrite(&f, 14, 1, o); fwrite(&i, 40, 1, o); for (UINT y = 0; y < d.Height; y++) fwrite((char*)m.pData + y * m.RowPitch, d.Width * 4, 1, o); fclose(o); } host.ctx->Unmap(s, 0);
        }
        s->Release();
    }
    t->Release();
}
static void blit(HDC dc, Sub& s) { if (s.bits.size() != size_t(s.w) * s.ht || s.bits.empty()) return; BITMAPINFO b{}; b.bmiHeader = {sizeof(BITMAPINFOHEADER), s.w, -s.ht, 1, 32, BI_RGB}; SetDIBitsToDevice(dc, 0, 0, s.w, s.ht, 0, 0, 0, s.ht, s.bits.data(), &b, DIB_RGB_COLORS); }
static void subFree(Sub& s) { if (s.rtv) s.rtv->Release(); if (s.tex) s.tex->Release(); if (s.read) s.read->Release(); s.rtv = nullptr; s.tex = s.read = nullptr; s.w = s.ht = 0; }
static bool subTarget(Sub& s) { // 창 크기에 맞는 그림판
    RECT r; GetClientRect(s.h, &r); if (r.right < 1 || r.bottom < 1) return false; if (s.rtv && s.w == r.right && s.ht == r.bottom) return true; subFree(s); s.w = r.right; s.ht = r.bottom;
    D3D11_TEXTURE2D_DESC d{}; d.Width = s.w; d.Height = s.ht; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_RENDER_TARGET; if (FAILED(host.dev->CreateTexture2D(&d, nullptr, &s.tex)) || FAILED(host.dev->CreateRenderTargetView(s.tex, nullptr, &s.rtv))) { subFree(s); return false; }
    d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(host.dev->CreateTexture2D(&d, nullptr, &s.read))) { subFree(s); return false; } return true;
}
static void subShow(Sub& s) {
    host.ctx->CopyResource(s.read, s.tex); D3D11_MAPPED_SUBRESOURCE m; if (FAILED(host.ctx->Map(s.read, 0, D3D11_MAP_READ, 0, &m))) return; s.bits.resize(size_t(s.w) * s.ht); for (int y = 0; y < s.ht; y++) memcpy(&s.bits[size_t(y) * s.w], (char*)m.pData + size_t(y) * m.RowPitch, size_t(s.w) * 4); host.ctx->Unmap(s.read, 0); HDC dc = GetDC(s.h); blit(dc, s); ReleaseDC(s.h, dc);
}
static void saveBits(Sub& s, const wstring& path) { BITMAPFILEHEADER f{0x4D42, DWORD(54 + s.bits.size() * 4), 0, 0, 54}; BITMAPINFOHEADER i{40, s.w, -s.ht, 1, 32}; if (FILE* o = _wfopen(path.c_str(), L"wb")) { fwrite(&f, 14, 1, o); fwrite(&i, 40, 1, o); fwrite(s.bits.data(), 4, s.bits.size(), o); fclose(o); } }
bool copyBitmap(const uint8_t* px, int w, int h, int pitch) { // 윈도우 클립보드에 그림으로
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + size_t(w) * h * 4); if (!g) return false; auto p = (uint8_t*)GlobalLock(g); BITMAPINFOHEADER b{sizeof b, w, h, 1, 32, BI_RGB, DWORD(size_t(w) * h * 4)}; memcpy(p, &b, sizeof b); for (int y = 0; y < h; y++) memcpy(p + sizeof b + size_t(h - 1 - y) * w * 4, px + size_t(y) * pitch, size_t(w) * 4); GlobalUnlock(g);
    for (int i = 0; i < 5; i++) { if (OpenClipboard(host.hwnd)) { EmptyClipboard(); bool ok = SetClipboardData(CF_DIB, g); CloseClipboard(); if (ok) return true; break; } Sleep(20); } GlobalFree(g); return false;
}
static void copyScreen() { // 동시재생 화면을 보이는 그대로
    host.copy = false; RECT v; appVideoRect(v); ID3D11Texture2D *t, *s; if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&t)))) return; D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); v.right = min<LONG>(v.right, d.Width); v.bottom = min<LONG>(v.bottom, d.Height); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    if (v.right > v.left && v.bottom > v.top && SUCCEEDED(host.dev->CreateTexture2D(&d, nullptr, &s))) { host.ctx->CopyResource(s, t); D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(host.ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) { copyBitmap((uint8_t*)m.pData + size_t(v.top) * m.RowPitch + v.left * 4, v.right - v.left, v.bottom - v.top, m.RowPitch); host.ctx->Unmap(s, 0); } s->Release(); }
    t->Release();
}
static LRESULT CALLBACK subProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    int i = (int)GetWindowLongPtrW(h, GWLP_USERDATA) - 1; input = max(input, (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || (m >= WM_KEYFIRST && m <= WM_KEYLAST) || m == WM_SIZE || m == WM_MOUSELEAVE || m == WM_ACTIVATE ? 3 : 0);
    if (i >= 0 && i < (int)subs.size() && subs[i].ctx) { auto old = ImGui::GetCurrentContext(); ImGui::SetCurrentContext(subs[i].ctx); LRESULT r = ImGui_ImplWin32_WndProcHandler(h, m, w, l); ImGui::SetCurrentContext(old); if (r) return 1; }
    switch (m) {
    case WM_SIZE: return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); if (i >= 0 && i < (int)subs.size() && subs[i].h == h) blit(dc, subs[i]); EndPaint(h, &ps); return 0; }
    case WM_ENTERSIZEMOVE: case WM_ENTERMENULOOP: logModal(1); SetTimer(h, 7, 8, nullptr); return 0;
    case WM_EXITSIZEMOVE: case WM_EXITMENULOOP: logModal(-1); KillTimer(h, 7); return 0;
    case WM_TIMER: if (w == 7 && !inFrame) frame(); return 0;
    case WM_CLOSE: if (i >= 0) { *appSubs[i].open = false; if (appSubs[i].closed) appSubs[i].closed(); input = 3; } return 0;
    case WM_ERASEBKGND: return 1;
    }
    return DefWindowProcW(h, m, w, l);
}
static const DWORD SUBSTYLE = WS_POPUP | WS_CAPTION | WS_SYSMENU;
static void subClose(Sub& s) {
    if (!s.h) return; RECT r; GetWindowRect(s.h, &r); s.at = {r.left, r.top}; s.placed = true; auto old = ImGui::GetCurrentContext(); ImGui::SetCurrentContext(s.ctx); ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); auto c = s.ctx; s.ctx = nullptr; ImGui::DestroyContext(c); ImGui::SetCurrentContext(old == c ? mainCtx : old);
    subFree(s); HWND h = s.h; POINT at = s.at; s = Sub{}; s.at = at; s.placed = true; bool act = GetForegroundWindow() == h; DestroyWindow(h); if (act) SetForegroundWindow(host.hwnd);
}
static void subOpen(int i) {
    Sub& s = subs[i]; auto& d = appSubs[i]; RECT mr; GetWindowRect(host.hwnd, &mr); RECT rc{0, 0, LONG(d.w * host.scale), LONG(max(60.f, d.height))}; AdjustWindowRectExForDpi(&rc, SUBSTYLE, FALSE, 0, UINT(96 * host.scale)); int W = rc.right - rc.left, H = rc.bottom - rc.top;
    POINT at = s.placed ? s.at : POINT{mr.left + LONG(d.x * host.scale), mr.top + LONG(d.y * host.scale)}; MONITORINFO mi{sizeof mi}; GetMonitorInfoW(MonitorFromPoint(s.placed ? at : POINT{mr.left + 100, mr.top + 100}, MONITOR_DEFAULTTONEAREST), &mi); at.x = max(mi.rcWork.left, min(at.x, mi.rcWork.right - W)); at.y = max(mi.rcWork.top, min(at.y, mi.rcWork.bottom - H));
    s.h = CreateWindowExW(0, L"SIDPlayerSub", (L"SID Player - " + wstring(d.title)).c_str(), SUBSTYLE, at.x, at.y, W, H, host.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr); if (!s.h) { *d.open = false; return; } SetWindowLongPtrW(s.h, GWLP_USERDATA, i + 1); BOOL dark = TRUE; DwmSetWindowAttribute(s.h, 20, &dark, sizeof dark); ImmAssociateContext(s.h, nullptr); DWORD square = 1; DwmSetWindowAttribute(s.h, 33, &square, sizeof square); COLORREF edge = RGB(0, 0, 0); DwmSetWindowAttribute(s.h, 34, &edge, sizeof edge);
    ImGui::SetCurrentContext(mainCtx); auto style = ImGui::GetStyle(); auto fonts = ImGui::GetIO().Fonts; s.ctx = ImGui::CreateContext(fonts); ImGui::SetCurrentContext(s.ctx); ImGui::GetIO().IniFilename = nullptr; ImGui::GetStyle() = style; ImGui_ImplWin32_Init(s.h); ImGui_ImplDX11_Init(host.dev, host.ctx); ImGui::SetCurrentContext(mainCtx); logLine(LogInfo, "창 열기: " + u8(d.title));
}
static void drawSubs(bool takeShot) {
    for (int i = 0; i < appSubCount; i++) {
        Sub& s = subs[i]; if (!*appSubs[i].open) { if (s.h) subClose(s); continue; } if (!s.h) subOpen(i); if (!s.h) continue;
        if (!subTarget(s)) continue;
        ImGui::SetCurrentContext(s.ctx); ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame(); appDrawSub(i); ImGui::Render(); float c[4]{26 / 255.f, 26 / 255.f, 26 / 255.f, 1}; host.ctx->OMSetRenderTargets(1, &s.rtv, nullptr); host.ctx->ClearRenderTargetView(s.rtv, c); ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData()); ID3D11RenderTargetView* none = nullptr; host.ctx->OMSetRenderTargets(1, &none, nullptr); subShow(s); if (takeShot) saveBits(s, host.shot.substr(0, host.shot.size() - 4) + L"-" + to_wstring(i) + L".bmp"); ImGui::SetCurrentContext(mainCtx);
        RECT r; GetClientRect(s.h, &r); MONITORINFO mi{sizeof mi}; GetMonitorInfoW(MonitorFromWindow(s.h, MONITOR_DEFAULTTONEAREST), &mi); int want = min((int)appSubs[i].height, int(mi.rcWork.bottom - mi.rcWork.top - 48 * host.scale)); RECT wr{0, 0, r.right, want}; AdjustWindowRectExForDpi(&wr, SUBSTYLE, FALSE, 0, UINT(96 * host.scale)); if (want > 20 && abs(want - r.bottom) > 1) { SetWindowPos(s.h, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); RECT q; GetWindowRect(s.h, &q); if (!s.shown && q.bottom > mi.rcWork.bottom) SetWindowPos(s.h, nullptr, q.left, max(mi.rcWork.top, q.top - (q.bottom - mi.rcWork.bottom)), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); input = max(input, 3); } else if (!s.shown) { s.shown = true; ShowWindow(s.h, SW_SHOW); input = 3; }
    }
}
static void frame() {
    inFrame = true; ImGui::SetCurrentContext(mainCtx); bool want = appTick() || input > 0; if (input > 0) input--; HWND h = host.hwnd;
    if (want && !IsIconic(h) && !quitting) {
        if (occluded && swap_->Present(0, DXGI_PRESENT_TEST) != DXGI_STATUS_OCCLUDED) occluded = false;
        if (rw && rh) { if (rtv) { rtv->Release(); rtv = nullptr; } swap_->ResizeBuffers(0, rw, rh, DXGI_FORMAT_UNKNOWN, 0); rw = rh = 0; makeRtv(); }
        ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame(); appDraw(); ImGui::Render(); float c[4]{0, 0, 0, 1}; host.ctx->OMSetRenderTargets(1, &rtv, nullptr); host.ctx->ClearRenderTargetView(rtv, c); ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        static int hold = 0; bool take = !host.shot.empty() && ++hold > 3; if (take) saveShot(swap_, host.shot);
        if (host.copy) copyScreen();
        HRESULT pr = swap_->Present(1, 0); if (pr == DXGI_STATUS_OCCLUDED) { occluded = true; Sleep(10); }
        if (pr == DXGI_ERROR_DEVICE_REMOVED || pr == DXGI_ERROR_DEVICE_RESET) { logLine(LogError, "그래픽 드라이버가 다시 시작되어 프로그램을 닫습니다."); MessageBoxW(h, L"그래픽 드라이버가 다시 시작되었습니다.\nSID Player를 다시 실행해 주세요.", L"SID Player", MB_ICONWARNING); quitting = true; }
        static double subAt = 0; if (take || !appPlaying() || nowSec() - subAt > 0.066) { subAt = nowSec(); drawSubs(take); } if (take) { hold = 0; host.shot.clear(); }
    }
    if (host.startDrag) { host.startDrag = false; ReleaseCapture(); ImGui_ImplWin32_WndProcHandler(h, WM_LBUTTONUP, 0, 0); POINT p; GetCursorPos(&p); if (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) PostMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(p.x, p.y)); }
    inFrame = false;
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    int n; auto av = CommandLineToArgvW(GetCommandLineW(), &n); vector<wstring> args; bool test = false; wstring dir;
    for (int i = 1; i < n; i++) { if (!wcscmp(av[i], L"--selftest") && i + 1 < n) { test = true; dir = av[++i]; } else if (!wcscmp(av[i], L"--register-types")) { assocAll(); return 0; } else if (!wcscmp(av[i], L"--unregister-types")) { assocRemove(); return 0; } else if (!wcscmp(av[i], L"--update-now")) host.updateNow = true; else args.push_back(av[i]); }
    if (!test) if (HWND o = FindWindowW(L"SIDPlayerMain", nullptr)) { wstring s; for (auto& a : args) { wchar_t f[2048]; if (GetFullPathNameW(a.c_str(), 2048, f, nullptr)) s += wstring(f) + L"\n"; } DWORD pid; GetWindowThreadProcessId(o, &pid); AllowSetForegroundWindow(pid); COPYDATASTRUCT c{0x534944, DWORD(s.size() * 2), s.data()}; SendMessageTimeoutW(o, WM_COPYDATA, 0, (LPARAM)&c, SMTO_ABORTIFHUNG, 5000, nullptr); return 0; }
    logStart(test); CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); ImGui_ImplWin32_EnableDpiAwareness(); POINT z{0, 0}; host.scale = test ? 1 : ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(z, MONITOR_DEFAULTTOPRIMARY));
    WNDCLASSEXW wc{sizeof wc}; wc.style = CS_DBLCLKS; wc.lpfnWndProc = proc; wc.hInstance = hi; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)); wc.hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0); wc.lpszClassName = test ? L"SIDPlayerTest" : L"SIDPlayerMain"; RegisterClassExW(&wc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0); int W = min<int>(int(1280 * host.scale), test ? 1280 : wa.right - wa.left), H = min<int>(int(704 * host.scale), test ? 704 : wa.bottom - wa.top);
    HWND h = host.hwnd = CreateWindowExW(0, wc.lpszClassName, L"SID Player", WS_OVERLAPPEDWINDOW, wa.left + max<int>(0, (wa.right - wa.left - W) / 2), wa.top + max<int>(0, (wa.bottom - wa.top - H) / 2), W, H, nullptr, nullptr, hi, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{}; sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = h; sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL fl; const D3D_FEATURE_LEVEL want[]{D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0}; HRESULT hr = E_FAIL;
    for (auto swap : {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_DISCARD}) for (auto t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) for (UINT fg : {UINT(D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT), UINT(D3D11_CREATE_DEVICE_BGRA_SUPPORT)}) if (FAILED(hr)) { sd.SwapEffect = swap; hr = D3D11CreateDeviceAndSwapChain(nullptr, t, nullptr, fg, want, 2, D3D11_SDK_VERSION, &sd, &swap_, &host.dev, &fl, &host.ctx); }
    if (FAILED(hr)) { logLine(LogError, "그래픽카드 초기화 실패"); MessageBoxW(h, L"그래픽카드를 초기화하지 못했습니다.\n그래픽 드라이버를 확인해 주세요.", L"SID Player", MB_ICONERROR); return 1; }
    { IDXGIFactory* f; if (SUCCEEDED(swap_->GetParent(IID_PPV_ARGS(&f)))) { f->MakeWindowAssociation(h, DXGI_MWA_NO_ALT_ENTER); f->Release(); } }
    { IDXGIDevice* dd; IDXGIAdapter* ad; DXGI_ADAPTER_DESC ds; if (SUCCEEDED(host.dev->QueryInterface(IID_PPV_ARGS(&dd)))) { if (SUCCEEDED(dd->GetAdapter(&ad))) { if (SUCCEEDED(ad->GetDesc(&ds))) logLine(LogInfo, "그래픽카드: " + u8(ds.Description) + " · 화면 배율 " + to_string(int(host.scale * 100 + .5f)) + "%"); ad->Release(); } dd->Release(); } }
    { ID3D10Multithread* mt; if (SUCCEEDED(host.dev->QueryInterface(IID_PPV_ARGS(&mt)))) { mt->SetMultithreadProtected(TRUE); mt->Release(); videoDevice = host.dev; } }
    makeRtv(); DWORD square = 1; DwmSetWindowAttribute(h, 33, &square, sizeof square); BOOL dark = TRUE; DwmSetWindowAttribute(h, 20, &dark, sizeof dark); SetWindowTheme(h, L"", L""); DWORD nc = 1; DwmSetWindowAttribute(h, 2, &nc, sizeof nc); /* 그림자 없음 */ ImmAssociateContext(h, nullptr); DragAcceptFiles(h, TRUE);
    mainCtx = ImGui::CreateContext(); subs.resize(appSubCount); { WNDCLASSEXW sc = wc; sc.style = 0; sc.lpfnWndProc = subProc; sc.lpszClassName = L"SIDPlayerSub"; RegisterClassExW(&sc); }
    auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.ConfigWindowsMoveFromTitleBarOnly = true; ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(h); ImGui_ImplDX11_Init(host.dev, host.ctx); appInit(test, dir); auto& st = ImGui::GetStyle(); st.ScaleAllSizes(host.scale); st.FontScaleDpi = host.scale; SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED); ShowWindow(h, test ? SW_SHOWNORMAL : show); UpdateWindow(h);
    if (!args.empty()) { vector<wstring> v; for (auto& a : args) { wchar_t f[2048]; if (GetFullPathNameW(a.c_str(), 2048, f, nullptr)) v.push_back(f); } openPaths(v, true); }
    while (!quitting) {
        logBeat();
        frame();
        MSG m; bool any = false; for (int left = 200; left > 0 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); left--) { any = true; TranslateMessage(&m); DispatchMessageW(&m); if (m.message == WM_QUIT) quitting = true; }
        if (!any && input <= 0) { double w = appWait(); if (w > 0) MsgWaitForMultipleObjectsEx(0, nullptr, DWORD(w * 1000), QS_ALLINPUT, MWMO_INPUTAVAILABLE); }
    }
    ShowWindow(h, SW_HIDE); for (auto& x : subs) subClose(x); ImGui::SetCurrentContext(mainCtx); appShutdown(); ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); { auto c = mainCtx; mainCtx = nullptr; ImGui::DestroyContext(c); } if (rtv) rtv->Release(); swap_->Release(); host.ctx->Release(); host.dev->Release(); DestroyWindow(h); logEnd(); return 0;
}
