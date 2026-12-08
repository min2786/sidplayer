#include "log.h"
#include "media.h"
#include <shlobj.h>
#include <cstdio>
#include <cstdarg>
#include <exception>
using namespace std;
#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif
static mutex m; static deque<LogLine> lines; static atomic<unsigned> ver{0}; static FILE* file = nullptr; static bool crashed = false, off = false; static atomic<unsigned> beat{0}; static atomic<int> modal{0}; static atomic<bool> stop{false}; static HANDLE mainThread = nullptr; static thread dog;
wstring logDir() { wchar_t p[MAX_PATH]; SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p); wstring d = wstring(p) + L"\\SID Player"; CreateDirectoryW(d.c_str(), nullptr); d += L"\\logs"; CreateDirectoryW(d.c_str(), nullptr); return d; }
static wstring mark() { return logDir() + L"\\running"; }
void logLine(LogLevel l, const string& s) {
    SYSTEMTIME t; GetLocalTime(&t); char h[64]; snprintf(h, 64, "%04d-%02d-%02d %02d:%02d:%02d.%03d %s ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, l == LogError ? "[오류]" : l == LogWarn ? "[주의]" : "[정보]");
    lock_guard g(m); lines.push_back({l, h + s}); if (lines.size() > 1000) lines.pop_front(); ver++; if (file) { fprintf(file, "%s%s\r\n", h, s.c_str()); fflush(file); }
}
vector<LogLine> logTail() { lock_guard g(m); return {lines.begin(), lines.end()}; }
unsigned logVersion() { return ver; }
bool logLastCrashed() { return crashed; }
void logBeat() { beat++; }
void logModal(int d) { modal += d; }
static string where(DWORD64 a) {
    HMODULE h = nullptr; wchar_t n[MAX_PATH] = L"?"; if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &h)) GetModuleFileNameW(h, n, MAX_PATH);
    wstring w = n; w = w.substr(w.find_last_of(L'\\') + 1); char b[64]; snprintf(b, 64, "+0x%llx", (unsigned long long)(a - (DWORD64)h)); return u8(w) + b;
}
static int walk(CONTEXT c, DWORD64* out, int max) { // 호출 위치 목록
    int n = 0;
    while (n < max && c.Rip) {
        out[n++] = c.Rip; DWORD64 base; auto f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        if (!f) { if (n > 1 || IsBadReadPtr((void*)c.Rsp, 8)) break; c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8; } else { void* d; DWORD64 e; RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &d, &e, nullptr); }
    }
    return n;
}
static string stackText(const DWORD64* a, int n) { string s; for (int i = 0; i < n; i++) s += (i ? " < " : "") + where(a[i]); return s; }
static LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
    static atomic<bool> once{false}; if (once.exchange(true)) return EXCEPTION_EXECUTE_HANDLER; DWORD64 a[40]; int n = walk(*e->ContextRecord, a, 40); char b[64]; snprintf(b, 64, "강제 종료: 코드 0x%08lx, 위치 ", e->ExceptionRecord->ExceptionCode);
    logLine(LogError, b + stackText(a, n)); MessageBoxW(nullptr, L"오류가 나서 SID Player를 닫습니다.\n\n다시 실행한 뒤 설정 > 로그에서 내용을 확인할 수 있습니다.", L"SID Player", MB_ICONERROR); return EXCEPTION_EXECUTE_HANDLER;
}
static void watchdog() { // 화면이 5초 넘게 멈추면 어디서 멈췄는지 기록
    unsigned last = beat; int still = 0; bool hung = false;
    while (!stop) {
        for (int i = 0; i < 10 && !stop; i++) Sleep(100);
        if (beat != last || modal > 0) { if (hung) { char b[64]; snprintf(b, 64, "응답이 돌아왔습니다. (약 %d초 멈춤)", still); logLine(LogWarn, b); } hung = false; still = 0; last = beat; continue; }
        if (++still == 5) {
            hung = true; DWORD64 a[40]; int n = 0; alignas(16) CONTEXT c{}; c.ContextFlags = CONTEXT_FULL;
            if (SuspendThread(mainThread) != (DWORD)-1) { if (GetThreadContext(mainThread, &c)) n = walk(c, a, 40); ResumeThread(mainThread); }
            logLine(LogError, "응답 없음: 화면이 5초 넘게 멈췄습니다. 위치 " + stackText(a, n));
        } else if (still == 30) logLine(LogError, "응답 없음이 30초째 이어지고 있습니다.");
    }
}
void logStart(bool test) {
    off = test; SetUnhandledExceptionFilter(onCrash); set_terminate([] { logLine(LogError, "강제 종료: 처리되지 않은 예외"); CONTEXT c; RtlCaptureContext(&c); DWORD64 a[40]; int n = walk(c, a, 40); logLine(LogError, stackText(a, n)); _exit(3); });
    if (!off) {
        wstring d = logDir(), f = d + L"\\player.log"; WIN32_FILE_ATTRIBUTE_DATA fa; if (GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > (2u << 20)) MoveFileExW(f.c_str(), (d + L"\\player.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
        // 지난 기록의 끝부분을 로그 창에도 보여 줌
        if (FILE* o = _wfopen(f.c_str(), L"rb")) { fseek(o, 0, SEEK_END); long n = ftell(o), s = max(0l, n - 40000); fseek(o, s, SEEK_SET); string b(n - s, 0); b.resize(fread(b.data(), 1, b.size(), o)); fclose(o); size_t p = s ? b.find('\n') + 1 : 0; while (p < b.size()) { size_t e = b.find('\n', p); if (e == string::npos) e = b.size(); string t = b.substr(p, e - p); while (!t.empty() && t.back() == '\r') t.pop_back(); if (!t.empty()) lines.push_back({t.find("[오류]") != string::npos ? LogError : t.find("[주의]") != string::npos ? LogWarn : LogInfo, t}); p = e + 1; } }
        file = _wfsopen(f.c_str(), L"ab", 0x20 /*읽기는 허용*/); crashed = GetFileAttributesW(mark().c_str()) != INVALID_FILE_ATTRIBUTES; if (FILE* r = _wfopen(mark().c_str(), L"wb")) fclose(r);
    }
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &mainThread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    typedef LONG(WINAPI * RV)(OSVERSIONINFOEXW*); OSVERSIONINFOEXW o{sizeof o}; if (auto f = (RV)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&o); MEMORYSTATUSEX ms{sizeof ms}; GlobalMemoryStatusEx(&ms); char b[256];
    snprintf(b, 256, "SID Player v%s 시작 · 윈도우 %lu.%lu.%lu · CPU %u개 · RAM %lluGB (여유 %lluGB)", APP_VERSION, o.dwMajorVersion, o.dwMinorVersion, o.dwBuildNumber, thread::hardware_concurrency(), (unsigned long long)((ms.ullTotalPhys + (1ull << 29)) >> 30), (unsigned long long)(ms.ullAvailPhys >> 30)); logLine(LogInfo, b);
    if (crashed) logLine(LogWarn, "지난번에 정상적으로 닫히지 않았습니다. 위쪽 기록을 확인하세요.");
    dog = thread(watchdog);
}
void logEnd() { stop = true; if (dog.joinable()) dog.join(); logLine(LogInfo, "정상 종료"); if (!off) DeleteFileW(mark().c_str()); lock_guard g(m); if (file) fclose(file); file = nullptr; }
