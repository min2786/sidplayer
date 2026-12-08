// 윈도우 10/11은 사용자가 직접 고른 기본 앱(UserChoice)을 프로그램이 바꾸지 못하게 막습니다.
// 그래서 여기서는 등록까지 하고, 이미 다른 앱이 지정된 확장자는 윈도우 설정으로 안내합니다.
#include "assoc.h"
#include "log.h"
#include "media.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
using namespace std;
static const wchar_t* EXTS[] = {L".mp4", L".mov", L".avi", L".mkv", L".wmv", L".m4v", L".webm", L".mpg", L".mpeg", L".ts", L".m2ts", L".mts", L".flv", L".asf"};
static const wstring ID = L"SIDPlayer.Video", CLS = L"Software\\Classes\\", CAP = L"Software\\SID Player\\Capabilities", BK = L"Software\\SID Player\\Backup";
static wstring exe() { wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); return p; }
static void put(const wstring& k, const wstring& n, const wstring& v) { RegSetKeyValueW(HKEY_CURRENT_USER, k.c_str(), n.empty() ? nullptr : n.c_str(), REG_SZ, v.c_str(), DWORD(v.size() * 2 + 2)); }
static bool get(const wstring& k, const wstring& n, wstring& v) { wchar_t b[1024]; DWORD s = sizeof b; if (RegGetValueW(HKEY_CURRENT_USER, k.c_str(), n.empty() ? nullptr : n.c_str(), RRF_RT_REG_SZ, nullptr, b, &s)) return false; v = b; return true; }
static void del(const wstring& k, const wstring& n) { RegDeleteKeyValueW(HKEY_CURRENT_USER, k.c_str(), n.empty() ? nullptr : n.c_str()); }
static void link(const wstring& e, bool on) {
    wstring c, k = CLS + e;
    if (on) {
        if (!get(k, L"", c) || c != ID) { put(BK, e, c); put(k, L"", ID); }
        put(k + L"\\OpenWithProgids", ID, L""); put(CAP + L"\\FileAssociations", e, ID);
    } else {
        del(CAP + L"\\FileAssociations", e); del(k + L"\\OpenWithProgids", ID); wstring old;
        if (get(k, L"", c) && c == ID) { if (get(BK, e, old) && !old.empty()) put(k, L"", old); else del(k, L""); } del(BK, e);
    }
}
vector<AssocType> assocList() {
    vector<AssocType> r; wstring me = exe();
    for (auto e : EXTS) {
        wstring v; wchar_t b[MAX_PATH] = L""; DWORD n = MAX_PATH; AssocType t{e, get(CAP + L"\\FileAssociations", e, v), false, ""};
        if (SUCCEEDED(AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_EXECUTABLE, e, L"open", b, &n))) t.linked = !_wcsicmp(b, me.c_str());
        if (!t.linked) { wchar_t f[256] = L""; n = 256; if (SUCCEEDED(AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_FRIENDLYAPPNAME, e, L"open", f, &n))) t.now = u8(f); }
        r.push_back(t);
    }
    return r;
}
void assocApply(const vector<wstring>& on) {
    wstring q = L"\"" + exe() + L"\""; put(CLS + ID, L"", L"동영상"); put(CLS + ID + L"\\DefaultIcon", L"", q + L",0"); put(CLS + ID + L"\\shell\\open\\command", L"", q + L" \"%1\"");
    put(CAP, L"ApplicationName", L"SID Player"); put(CAP, L"ApplicationDescription", L"동영상·이미지 시퀀스 플레이어"); put(CAP, L"ApplicationIcon", q + L",0"); put(L"Software\\RegisteredApplications", L"SID Player", CAP);
    int n = 0; for (auto e : EXTS) { bool x = find(on.begin(), on.end(), e) != on.end(); link(e, x); n += x; }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); logLine(LogInfo, "영상파일 연결: " + to_string(n) + "종 등록");
}
void assocAll() { assocApply(vector<wstring>(begin(EXTS), end(EXTS))); }
void assocRemove() {
    for (auto e : EXTS) link(e, false); del(L"Software\\RegisteredApplications", L"SID Player"); SHDeleteKeyW(HKEY_CURRENT_USER, (CLS + ID).c_str()); SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\SID Player"); SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
void assocOpenSettings() { ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps?registeredAppUser=SID%20Player", nullptr, nullptr, SW_SHOWNORMAL); }
