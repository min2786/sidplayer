#include "model.h"
#include <shlwapi.h>
#include <algorithm>
#include <numeric>
using namespace std;
static wstring lower(wstring s) { CharLowerBuffW(s.data(), (DWORD)s.size()); return s; }
static wstring extOf(const wstring& f) { auto p = f.find_last_of(L'.'); return p == wstring::npos ? L"" : lower(f.substr(p)); }
bool isImage(const wstring& f) { static const set<wstring> e{L".png", L".jpg", L".jpeg", L".tga", L".tif", L".tiff", L".bmp", L".webp"}; return e.count(extOf(f)); }
bool isVideo(const wstring& f) { static const set<wstring> e{L".mp4", L".mov", L".avi", L".mkv", L".wmv", L".m4v", L".mpg", L".mpeg", L".ts", L".m2ts", L".mts", L".webm", L".flv", L".mxf", L".asf"}; return e.count(extOf(f)); }
bool naturalLess(const wstring& a, const wstring& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; }
static bool split(const wstring& f, wstring& prefix, int& num, wstring& ext) {
    ext = extOf(f); size_t e = f.size() - ext.size(), s = e; while (s > 0 && iswdigit(f[s - 1]) && e - s < 9) s--;
    if (s == e) return false; prefix = lower(f.substr(0, s)); num = _wtoi(f.substr(s, e - s).c_str()); return true;
}
static void walk(const wstring& dir, vector<Fr>& files, vector<wstring>& dirs) {
    WIN32_FIND_DATAW d; HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wstring n = d.cFileName; if (n[0] == L'.' || (d.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) dirs.push_back(n);
        else if (isImage(n) || isVideo(n)) files.push_back({0, n, (uint64_t(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime, (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow});
    } while (FindNextFileW(h, &d));
    FindClose(h);
}
int Item::indexOf(int num) const {
    if (video) return clamp(num - 1, 0, max(0, count() - 1));
    auto i = lower_bound(play.begin(), play.end(), num, [&](int p, int n) { return fr[p].num < n; });
    if (i == play.end()) return max(0, (int)play.size() - 1);
    if (i != play.begin() && fr[*i].num != num && num - fr[*(i - 1)].num < fr[*i].num - num) --i;
    return int(i - play.begin());
}
void Item::rebuild() {
    if (video) return;
    play.clear(); miss.clear(); int g = 0;
    for (size_t i = 0; i < fr.size(); i++) { if (!fr[i].bad) play.push_back((int)i); if (i) g = gcd(g, fr[i].num - fr[i - 1].num); }
    step = g >= 1 && g <= 20 ? g : 1; simDirty = true;
    if (!still) for (size_t i = 1; i < fr.size(); i++) for (int n = fr[i - 1].num + step; n < fr[i].num && miss.size() < 100000; n += step) miss.push_back(n);
}
vector<Fr> listFrames(const wstring& dir, const wstring& prefix, const wstring& ext, bool still) {
    vector<Fr> f, out; vector<wstring> d; walk(dir, f, d);
    if (still) { for (auto& x : f) if (isImage(x.file)) out.push_back(x); sort(out.begin(), out.end(), [](auto& a, auto& b) { return naturalLess(a.file, b.file); }); for (size_t i = 0; i < out.size(); i++) out[i].num = int(i + 1); return out; }
    for (auto& x : f) { wstring p, e; int n; if (split(x.file, p, n, e) && p == prefix && e == ext) { x.num = n; out.push_back(x); } }
    sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.num < b.num; });
    out.erase(unique(out.begin(), out.end(), [](auto& a, auto& b) { return a.num == b.num; }), out.end());
    return out;
}
static atomic<uint32_t> nextUid{1};
static wstring base(const wstring& p) { auto i = p.find_last_of(L"\\/"); return i == wstring::npos || i + 1 == p.size() ? p : p.substr(i + 1); }
static ItemP seqItem(const wstring& dir, const wstring& prefix, const wstring& ext, vector<Fr> fr, bool still, double fps, const string& name) {
    auto it = make_unique<Item>(); it->uid = nextUid++; it->path = dir; it->prefix = prefix; it->ext = ext; it->fr = std::move(fr); it->still = still; it->fps = fps; it->name = name; it->rebuild(); return it;
}
static ItemP videoItem(const wstring& p) {
    auto v = probeVideo(p); if (!v.ok) return nullptr;
    auto it = make_unique<Item>(); it->uid = nextUid++; it->video = true; it->path = p; it->vi = v; it->fps = v.fps; it->w = v.w; it->h = v.h; it->name = u8(base(p)); it->acked = true; return it;
}
static void openDir(const wstring& dir, double fps, ListResult& r, bool deep) {
    vector<Fr> f; vector<wstring> dirs; walk(dir, f, dirs); string nm = u8(base(dir));
    map<pair<wstring, wstring>, vector<Fr>> g; int images = 0; vector<wstring> vids;
    for (auto& x : f) {
        if (isVideo(x.file)) { vids.push_back(x.file); continue; }
        images++; wstring p, e; int n; if (split(x.file, p, n, e)) { x.num = n; g[{p, e}].push_back(x); }
    }
    erase_if(g, [](auto& e) { return e.second.size() < 2; });
    if (!g.empty()) {
        // 가장 긴(같으면 이름이 짧은) 묶음이 본 시퀀스. 그 이름으로 시작하는 나머지는 렌더 엘리먼트로 보고 제외
        auto main = max_element(g.begin(), g.end(), [](auto& a, auto& b) { return a.second.size() != b.second.size() ? a.second.size() < b.second.size() : a.first.first.size() > b.first.first.size(); });
        wstring stem = main->first.first; while (!stem.empty() && wcschr(L"_-. ", stem.back())) stem.pop_back();
        int used = 0;
        for (auto& e : g) {
            bool isMain = e.first == main->first;
            if (!isMain && !stem.empty() && e.first.first.rfind(stem, 0) == 0) { r.skippedElements++; continue; }
            auto fr = listFrames(dir, e.first.first, e.first.second, false); if (fr.empty()) continue;
            wstring fn = fr[0].file; used++;
            r.items.push_back(seqItem(dir, e.first.first, e.first.second, std::move(fr), false, fps, used == 1 && g.size() == 1 ? nm : isMain ? nm : nm + " / " + u8(e.first.first)));
        }
    } else if (images) r.items.push_back(seqItem(dir, L"", L"", listFrames(dir, L"", L"", true), true, fps, nm));
    sort(vids.begin(), vids.end(), naturalLess);
    if (!images) for (auto& v : vids) if (auto it = videoItem(dir + L"\\" + v)) r.items.push_back(std::move(it));
    if (!images && vids.empty() && deep) { sort(dirs.begin(), dirs.end(), naturalLess); for (auto& d : dirs) openDir(dir + L"\\" + d, fps, r, false); }
}
ListResult openPath(const wstring& in, double fps) {
    ListResult r; wstring p = in; while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    DWORD a = GetFileAttributesW(p.c_str()); if (a == INVALID_FILE_ATTRIBUTES) return r;
    if (a & FILE_ATTRIBUTE_DIRECTORY) openDir(p, fps, r, true);
    else if (isVideo(p)) { if (auto it = videoItem(p)) r.items.push_back(std::move(it)); }
    else if (isImage(p)) { // 이미지 한 장을 열면 그 장이 속한 시퀀스를 엽니다
        auto i = p.find_last_of(L"\\/"); wstring dir = p.substr(0, i), fn = p.substr(i + 1), pre, ext; int n; string nm = u8(base(dir));
        if (split(fn, pre, n, ext)) { auto fr = listFrames(dir, pre, ext, false); if (fr.size() > 1) { r.items.push_back(seqItem(dir, pre, ext, std::move(fr), false, fps, nm)); return r; } }
        vector<Fr> one; for (auto& x : listFrames(dir, L"", L"", true)) if (!_wcsicmp(x.file.c_str(), fn.c_str())) { x.num = 1; one.push_back(x); }
        auto it = seqItem(dir, L"\x01", L"", std::move(one), true, fps, u8(fn)); r.items.push_back(std::move(it));
    }
    return r;
}
string rangeText(vector<int> v) {
    sort(v.begin(), v.end()); string s;
    for (size_t i = 0; i < v.size();) { size_t j = i; while (j + 1 < v.size() && v[j + 1] == v[j] + 1) j++; if (!s.empty()) s += ","; s += to_string(v[i]); if (j > i) s += "-" + to_string(v[j]); i = j + 1; }
    return s;
}
