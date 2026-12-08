#include "update.h"
#include "media.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <cstdio>
using namespace std;
#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif
static const wchar_t* FEED = L"https://github.com/min2786/sidplayer/releases/latest/download/latest.txt";

static bool get(const wstring& url, const function<bool(const char*, DWORD, double)>& sink) {
    URL_COMPONENTS u{sizeof u}; wchar_t host[256], path[2048]; u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return false;
    HINTERNET s = WinHttpOpen(L"SIDPlayer", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!s) s = WinHttpOpen(L"SIDPlayer", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0), r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH) : nullptr;
    bool ok = r && WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr);
    DWORD code = 0, n = sizeof code; if (ok) WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr);
    ok = ok && code == 200;
    if (ok) {
        DWORD len = 0; n = sizeof len; WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &len, &n, nullptr);
        vector<char> b(65536); DWORD got = 0; double done = 0;
        do { if (!WinHttpReadData(r, b.data(), (DWORD)b.size(), &got)) { ok = false; break; } done += got; if (got && !sink(b.data(), got, len ? done / len : 0)) { ok = false; break; } } while (got);
        if (len && done != len) ok = false;
    }
    if (r) WinHttpCloseHandle(r); if (c) WinHttpCloseHandle(c); if (s) WinHttpCloseHandle(s);
    return ok;
}
static bool newer(const string& a, const string& b) {
    int x[3]{}, y[3]{}; sscanf(a.c_str(), "%d.%d.%d", x, x + 1, x + 2); sscanf(b.c_str(), "%d.%d.%d", y, y + 1, y + 2);
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i];
    return false;
}
void Updater::check(function<void()> wake) {
    if (state == Checking || state == Downloading) return;
    if (th_.joinable()) th_.join();
    state = Checking;
    th_ = thread([this, wake] {
        string t; bool ok = get(FEED, [&](const char* d, DWORD n, double) { t.append(d, n); return t.size() < 65536 && !stop_; });
        // 1행 버전, 2행 SHA-256, 3행 주소, 나머지 업데이트 내용
        string l[3], rest; size_t p = 0; for (auto& x : l) { size_t e = t.find('\n', p); if (e == string::npos) { ok = false; break; } x = t.substr(p, e - p); if (!x.empty() && x.back() == '\r') x.pop_back(); p = e + 1; }
        if (!ok || l[1].size() != 64 || l[2].rfind("https://github.com/min2786/sidplayer/", 0)) fail("업데이트 정보를 가져오지 못했습니다. 인터넷 연결을 확인해 주세요.");
        else { { lock_guard g(m_); ver_ = l[0]; sha_ = l[1]; url_ = l[2]; notes_ = t.substr(p); } state = newer(l[0], APP_VERSION) ? Available : Latest; }
        wake();
    });
}
void Updater::download(function<void()> wake) {
    if (state == Downloading) return; if (th_.joinable()) th_.join();
    state = Downloading; progress = 0;
    th_ = thread([this, wake] {
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp); file_ = wstring(tmp) + L"SID-Player-Setup.exe";
        HANDLE f = CreateFileW(file_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) { fail("임시 폴더에 저장할 수 없습니다."); wake(); return; }
        BCRYPT_ALG_HANDLE a; BCRYPT_HASH_HANDLE h; BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0); BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0);
        bool ok = get(wide(url_), [&](const char* d, DWORD n, double pr) { DWORD w; BCryptHashData(h, (PUCHAR)d, n, 0); progress = (float)pr; wake(); return WriteFile(f, d, n, &w, nullptr) && !stop_; });
        CloseHandle(f); UCHAR dg[32]; BCryptFinishHash(h, dg, 32, 0); BCryptDestroyHash(h); BCryptCloseAlgorithmProvider(a, 0);
        string hex; char t[3]; for (auto c : dg) { snprintf(t, 3, "%02x", c); hex += t; }
        if (!ok) fail("내려받지 못했습니다. 잠시 뒤 다시 시도해 주세요."); else if (hex != sha_) { DeleteFileW(file_.c_str()); fail("받은 파일이 올바르지 않습니다. 다시 시도해 주세요."); }
        else { progress = 1; state = Ready; }
        wake();
    });
}
bool Updater::launch() { return (INT_PTR)ShellExecuteW(nullptr, L"open", file_.c_str(), L"/S /UPDATE", nullptr, SW_SHOWNORMAL) > 32; }
