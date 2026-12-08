// 창 만들기, 그리기 준비, 메시지 처리. 바뀐 것이 있을 때만 다시 그립니다.
#include "app.h"
#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>
#include <dxgi1_3.h>
using namespace std;
AppHost host;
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
static void openPaths(vector<wstring> v) { if (!v.empty()) { appOpen(v); input = 3; } }
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) input = 3; else if ((m >= WM_KEYFIRST && m <= WM_KEYLAST) || m == WM_NCMOUSEMOVE || m == WM_NCMOUSELEAVE || m == WM_MOUSELEAVE || m == WM_ACTIVATE || m == WM_PAINT || m == WM_SIZE || m == WM_SETFOCUS || m == WM_KILLFOCUS) input = 3;
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    switch (m) {
    case WM_APP + 1: posted = false; return 0;
    case WM_NCCALCSIZE:
        if (w) { if (IsZoomed(h) && !host.fullscreen) { auto& r = ((NCCALCSIZE_PARAMS*)l)->rgrc[0]; UINT d = UINT(96 * host.scale); int fx = GetSystemMetricsForDpi(SM_CXFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d), fy = GetSystemMetricsForDpi(SM_CYFRAME, d) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, d); r.left += fx; r.right -= fx; r.top += fy; r.bottom -= fy; } return 0; }
        break;
    case WM_NCHITTEST: {
        if (host.fullscreen) return HTCLIENT; RECT r; GetWindowRect(h, &r); int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l), b = int(6 * host.scale);
        if (!IsZoomed(h)) { bool L = x < r.left + b, R = x >= r.right - b, T = y < r.top + b, B = y >= r.bottom - b; if (T && L) return HTTOPLEFT; if (T && R) return HTTOPRIGHT; if (B && L) return HTBOTTOMLEFT; if (B && R) return HTBOTTOMRIGHT; if (L) return HTLEFT; if (R) return HTRIGHT; if (T) return HTTOP; if (B) return HTBOTTOM; }
        POINT p{x, y}; ScreenToClient(h, &p); if (p.y < 32 * host.scale && p.x < host.captionRight) return HTCAPTION; return HTCLIENT;
    }
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {LONG(1040 * host.scale), LONG(480 * host.scale)}; return 0;
    case WM_SIZE: if (w != SIZE_MINIMIZED) { rw = LOWORD(l); rh = HIWORD(l); } return 0;
    case WM_DPICHANGED: { host.scale = HIWORD(w) / 96.f; auto r = (RECT*)l; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); auto& s = ImGui::GetStyle(); s.FontScaleDpi = host.scale; input = 3; return 0; }
    case WM_DROPFILES: { vector<wstring> v; auto d = (HDROP)w; UINT n = DragQueryFileW(d, ~0u, nullptr, 0); for (UINT i = 0; i < n; i++) { wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0); DragQueryFileW(d, i, s.data(), (UINT)s.size()); s.pop_back(); v.push_back(s); } DragFinish(d); SetForegroundWindow(h); openPaths(v); return 0; }
    case WM_COPYDATA: { auto c = (COPYDATASTRUCT*)l; if (c->dwData != 0x534944) return 0; wstring s((const wchar_t*)c->lpData, c->cbData / 2); vector<wstring> v; size_t p = 0; while (p < s.size()) { size_t e = s.find(L'\n', p); if (e == wstring::npos) e = s.size(); if (e > p) v.push_back(s.substr(p, e - p)); p = e + 1; } if (IsIconic(h)) ShowWindow(h, SW_RESTORE); SetForegroundWindow(h); openPaths(v); return 1; }
    case WM_SYSCOMMAND: if ((w & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_CLOSE: quitting = true; return 0;
    case WM_ERASEBKGND: return 1;
    }
    return DefWindowProcW(h, m, w, l);
}
static void saveShot() {
    ID3D11Texture2D *t, *s; swap_->GetBuffer(0, IID_PPV_ARGS(&t)); D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    if (SUCCEEDED(host.dev->CreateTexture2D(&d, nullptr, &s))) {
        host.ctx->CopyResource(s, t); D3D11_MAPPED_SUBRESOURCE m; if (SUCCEEDED(host.ctx->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
            BITMAPFILEHEADER f{0x4D42, DWORD(54 + d.Width * d.Height * 4), 0, 0, 54}; BITMAPINFOHEADER i{40, (LONG)d.Width, -(LONG)d.Height, 1, 32}; if (FILE* o = _wfopen(host.shot.c_str(), L"wb")) { fwrite(&f, 14, 1, o); fwrite(&i, 40, 1, o); for (UINT y = 0; y < d.Height; y++) fwrite((char*)m.pData + y * m.RowPitch, d.Width * 4, 1, o); fclose(o); } host.ctx->Unmap(s, 0);
        }
        s->Release();
    }
    t->Release(); host.shot.clear();
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    int n; auto av = CommandLineToArgvW(GetCommandLineW(), &n); vector<wstring> args; bool test = false; wstring dir;
    for (int i = 1; i < n; i++) { if (!wcscmp(av[i], L"--selftest") && i + 1 < n) { test = true; dir = av[++i]; } else if (!wcscmp(av[i], L"--update-now")) host.updateNow = true; else args.push_back(av[i]); }
    if (!test) if (HWND o = FindWindowW(L"SIDPlayerMain", nullptr)) { wstring s; for (auto& a : args) { wchar_t f[2048]; if (GetFullPathNameW(a.c_str(), 2048, f, nullptr)) s += wstring(f) + L"\n"; } DWORD pid; GetWindowThreadProcessId(o, &pid); AllowSetForegroundWindow(pid); COPYDATASTRUCT c{0x534944, DWORD(s.size() * 2), s.data()}; SendMessageTimeoutW(o, WM_COPYDATA, 0, (LPARAM)&c, SMTO_ABORTIFHUNG, 5000, nullptr); return 0; }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); ImGui_ImplWin32_EnableDpiAwareness(); POINT z{0, 0}; host.scale = test ? 1 : ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(z, MONITOR_DEFAULTTOPRIMARY));
    WNDCLASSEXW wc{sizeof wc}; wc.style = CS_DBLCLKS; wc.lpfnWndProc = proc; wc.hInstance = hi; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)); wc.hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0); wc.lpszClassName = test ? L"SIDPlayerTest" : L"SIDPlayerMain"; RegisterClassExW(&wc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0); int W = min<int>(int(1280 * host.scale), test ? 1280 : wa.right - wa.left), H = min<int>(int(688 * host.scale), test ? 688 : wa.bottom - wa.top);
    HWND h = host.hwnd = CreateWindowExW(0, wc.lpszClassName, L"SID Player", WS_OVERLAPPEDWINDOW, wa.left + max<int>(0, (wa.right - wa.left - W) / 2), wa.top + max<int>(0, (wa.bottom - wa.top - H) / 2), W, H, nullptr, nullptr, hi, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{}; sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = h; sd.SampleDesc.Count = 1; sd.Windowed = TRUE; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL fl; const D3D_FEATURE_LEVEL want[]{D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0}; HRESULT hr = E_FAIL;
    for (auto swap : {DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_DISCARD}) for (auto t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) if (FAILED(hr)) { sd.SwapEffect = swap; hr = D3D11CreateDeviceAndSwapChain(nullptr, t, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2, D3D11_SDK_VERSION, &sd, &swap_, &host.dev, &fl, &host.ctx); }
    if (FAILED(hr)) { MessageBoxW(h, L"그래픽카드를 초기화하지 못했습니다.\n그래픽 드라이버를 확인해 주세요.", L"SID Player", MB_ICONERROR); return 1; }
    { IDXGIDevice1* dd; if (SUCCEEDED(host.dev->QueryInterface(IID_PPV_ARGS(&dd)))) { dd->SetMaximumFrameLatency(1); dd->Release(); } IDXGIFactory* f; if (SUCCEEDED(swap_->GetParent(IID_PPV_ARGS(&f)))) { f->MakeWindowAssociation(h, DXGI_MWA_NO_ALT_ENTER); f->Release(); } }
    makeRtv(); BOOL dark = TRUE; DwmSetWindowAttribute(h, 20, &dark, sizeof dark); MARGINS mg{0, 0, 0, 1}; DwmExtendFrameIntoClientArea(h, &mg); ImmAssociateContext(h, nullptr); DragAcceptFiles(h, TRUE);
    ImGui::CreateContext(); auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.ConfigFlags |= test ? 0 : ImGuiConfigFlags_ViewportsEnable; io.ConfigViewportsNoTaskBarIcon = true; io.ConfigWindowsMoveFromTitleBarOnly = true; ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(h); ImGui_ImplDX11_Init(host.dev, host.ctx); appInit(test, dir); auto& st = ImGui::GetStyle(); st.ScaleAllSizes(host.scale); st.FontScaleDpi = host.scale; SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED); ShowWindow(h, test ? SW_SHOWNORMAL : show); UpdateWindow(h);
    if (!args.empty()) { vector<wstring> v; for (auto& a : args) { wchar_t f[2048]; if (GetFullPathNameW(a.c_str(), 2048, f, nullptr)) v.push_back(f); } openPaths(v); }
    while (!quitting) {
        bool want = appTick() || input > 0; if (input > 0) input--; bool mini = IsIconic(h);
        if (want && !mini && !quitting) {
            if (occluded && swap_->Present(0, DXGI_PRESENT_TEST) != DXGI_STATUS_OCCLUDED) occluded = false;
            if (rw && rh) { if (rtv) { rtv->Release(); rtv = nullptr; } swap_->ResizeBuffers(0, rw, rh, DXGI_FORMAT_UNKNOWN, 0); rw = rh = 0; makeRtv(); }
            ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame(); appDraw(); ImGui::Render(); float c[4]{0, 0, 0, 1}; host.ctx->OMSetRenderTargets(1, &rtv, nullptr); host.ctx->ClearRenderTargetView(rtv, c); ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) { ImGui::UpdatePlatformWindows(); ImGui::RenderPlatformWindowsDefault(); }
            static int hold = 0; if (!host.shot.empty() && ++hold > 2) { hold = 0; saveShot(); }
            if (swap_->Present(1, 0) == DXGI_STATUS_OCCLUDED) { occluded = true; Sleep(10); }
        }
        MSG m; bool any = false; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { any = true; if (m.message != WM_APP + 1 && m.hwnd != h) input = 3; TranslateMessage(&m); DispatchMessageW(&m); if (m.message == WM_QUIT) quitting = true; }
        if (!any && input <= 0) { double w = appWait(); if (w > 0) MsgWaitForMultipleObjectsEx(0, nullptr, DWORD(w * 1000), QS_ALLINPUT, MWMO_INPUTAVAILABLE); }
    }
    ShowWindow(h, SW_HIDE); appShutdown(); ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext(); if (rtv) rtv->Release(); swap_->Release(); host.ctx->Release(); host.dev->Release(); DestroyWindow(h); return 0;
}
