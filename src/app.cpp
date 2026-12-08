// SID Player 화면과 재생 동작
#include "app.h"
#include "assoc.h"
#include "icons.h"
#include "log.h"
#include "model.h"
#include "update.h"
#include "winfont.h"
#include "imgui.h"
#include <d3dcompiler.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <future>
#include <optional>
using namespace std;
#ifndef APP_VERSION
#define APP_VERSION "0.0.0"
#endif

// ================================================================ 설정
struct Settings {
    float fps = 30; bool halfPlay = true, preciseSim = false, autoSim = true, live = true, eco = true, hw = true, stopOnError = false, chain = false;
    int memGB = 1, mode = 0; float threshold = 80, volume = 70; bool osd = true, assoc = false, side = true; int strip = 1; /* 프레임 보기 0 끄기 1 켜기 2 항상(전체 화면에서도) */
} cfg;
static wstring cfgPath() {
    wchar_t p[MAX_PATH]; SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p); wstring d = wstring(p) + L"\\SID Player"; CreateDirectoryW(d.c_str(), nullptr); return d + L"\\settings.txt";
}
template <class F> static void eachSetting(F f) {
    f("fps", cfg.fps); f("half", cfg.halfPlay); f("precise", cfg.preciseSim); f("autosim", cfg.autoSim); f("live", cfg.live); f("eco", cfg.eco); f("hw", cfg.hw);
    f("stop", cfg.stopOnError); f("chain2", cfg.chain); f("mem", cfg.memGB); f("mode", cfg.mode); f("threshold", cfg.threshold); f("volume", cfg.volume); f("osd", cfg.osd); f("assoc", cfg.assoc); f("strip", cfg.strip); f("side", cfg.side);
}
static bool noSave = false;
static void saveCfg() {
    if (noSave) return;
    if (FILE* f = _wfopen(cfgPath().c_str(), L"wb")) { eachSetting([&](const char* k, auto& v) { fprintf(f, "%s=%g\n", k, (double)v); }); fclose(f); }
}
static void loadCfg() {
    if (FILE* f = _wfopen(cfgPath().c_str(), L"rb")) {
        char k[32]; double d; while (fscanf(f, " %31[^=]=%lf", k, &d) == 2) eachSetting([&](const char* n, auto& v) { if (!strcmp(n, k)) v = static_cast<remove_reference_t<decltype(v)>>(d); });
        fclose(f);
    }
    cfg.fps = clamp(cfg.fps, 1.f, 240.f); cfg.memGB = clamp(cfg.memGB, 1, 16); cfg.mode = clamp(cfg.mode, 0, 2); cfg.threshold = clamp(cfg.threshold, 40.f, 99.f); cfg.volume = clamp(cfg.volume, 0.f, 100.f); cfg.strip = clamp(cfg.strip, 0, 2);
}

// ================================================================ 상태
static Loader loader; static Scan scan; static Audio audio; static Updater updater; static unique_ptr<Video> video;
static vector<ItemP> lists[2]; static int tab = 0, sel = -1;
static Item* cur = nullptr; static int curList = 0, k = 0;         // 지금 항목과 그 안의 위치
static bool multiOn = false; static int multiPos = 0, multiN = 0, multiSel = 0; static double multiFps = 30; // 동시재생(목록 1의 항목을 최대 4개까지 한 화면에)
static vector<Item*> tl;                                            // 이어서 재생할 항목들
static bool playing = false, muted = false, scrubbing = false; static int dir = 1;
static bool loop = false; static int ra = -1, rb = -1;              // 구간 반복(전체 위치 기준)
static bool showAlpha = false, grid = false, wSettings = false, wInspect = false, wNotice = false, wUpdate = false, wSim = false, wLog = false, wAssoc = false;
static float zoom = 1; static ImVec2 pan; static string toastMsg; static double toastEnd = 0;
static double nextDue = 0, t0 = 0, audioStart = 0, lateSince = 0; static int k0 = 0; static bool audioOn = false;
static bool dirty = true, wantsDirty = true, ecoNow = false; static int redraw = 3;
static int gridA = -1, gridB = -1;
static uint64_t shownKey = 0; static bool shownHalf = false, shownAlpha = false; static int shownW = 0, shownH = 0;
struct InspectRow { uint32_t uid; int num; bool missing; string why, file, item; };
static vector<InspectRow> inspectRows; static bool inspected = false;
static double volShow = 0;

static void wake() { host.wake(); }
bool copyBitmap(const uint8_t* bgra, int w, int h, int pitch);
static void copyFrame();
static void toast(string s, double sec = 2.5) { toastMsg = s; toastEnd = nowSec() + sec; redraw = 3; }
static Item* byUid(uint32_t u) { for (auto& l : lists) for (auto& i : l) if (i->uid == u) return i.get(); return nullptr; }
static bool media() { return cur || multiOn; }
static double curFps() { return multiOn ? multiFps : cur ? cur->fps : cfg.fps; }
static int total() { if (multiOn) return multiN; int n = 0; for (auto i : tl) n += i->count(); return n; }
static int globalPos() { if (multiOn) return multiPos; int n = 0; for (auto i : tl) { if (i == cur) return n + k; n += i->count(); } return 0; }
static bool locate(int p, Item*& it, int& kk) { if (p < 0) return false; for (auto i : tl) { if (p < i->count()) { it = i; kk = p; return true; } p -= i->count(); } return false; }
static double timeAt(int p) { if (multiOn) return p / multiFps; double t = 0; for (auto i : tl) { int c = i->count(); if (p < c) return t + p / i->fps; t += c / i->fps; p -= c; } return t; }
static int posAtTime(double t) { if (multiOn) return (int)floor(t * multiFps + 1e-6); int p = 0; for (auto i : tl) { double d = i->count() / i->fps; if (t < d) return p + (int)floor(t * i->fps + 1e-6); t -= d; p += i->count(); } return max(0, p - 1); }
static string fmt(const char* f, auto... a) { char b[512]; snprintf(b, sizeof b, f, a...); return b; }
static void L(string s) { logLine(LogInfo, s); }
static string comma(int n) { string s = to_string(n); for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert(i, ","); return s; }
static string tc(double t, double fps) { int s = (int)floor(t + 1e-6), f = (int)floor((t - s) * fps + 1e-4); return fmt("%02d:%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60, max(0, f)); }
static string shortTc(double t, double fps) { string s = tc(t, fps); return s.substr(0, 3) == "00:" ? s.substr(3) : s; }

static Item* multiAudio();
static void syncPlay() {
    if (multiOn) { audio.stop(); audioOn = false; t0 = audioStart = nowSec(); k0 = multiPos; if (Item* m = playing ? multiAudio() : nullptr) if (multiPos / multiFps < m->count() / m->fps) { audio.volume = muted ? 0 : cfg.volume / 100; audio.start(m->path, multiPos / multiFps); audioOn = true; } return; }
    audio.stop(); audioOn = false; double n = nowSec(); t0 = n; k0 = k; nextDue = n + (cur ? 1 / cur->fps : 0); lateSince = 0;
    if (playing && cur && cur->video && cur->vi.audio) { audio.volume = muted ? 0 : cfg.volume / 100; audio.start(cur->path, k / cur->fps); audioOn = true; audioStart = n; }
}
static void setPlaying(bool p) {
    if (!media()) p = false; if (p == playing) return;
    playing = p; if (p) dir = 1; if (p) timeBeginPeriod(1); else timeEndPeriod(1);
    if (p && multiOn) { if (multiPos >= multiN - 1) multiPos = loop && ra >= 0 ? ra : 0; }
    else if (p && cur) { // 끝에서 누르면 처음부터
        int g = globalPos(); if (g >= total() - 1 && total() > 1) { Item* i; int kk; if (locate(loop && ra >= 0 ? ra : 0, i, kk)) { cur = i; k = kk; } }
    }
    syncPlay(); wantsDirty = true; redraw = 3;
}
static void go(Item* it, int kk) {
    if (!it || it->count() == 0) return; kk = clamp(kk, 0, it->count() - 1);
    if (it != cur) { cur = it; } k = kk; wantsDirty = true; redraw = 3; if (playing) syncPlay();
}
static void goPos(int p) { if (multiOn) { p = clamp(p, 0, max(0, multiN - 1)); dir = p >= multiPos ? 1 : -1; multiPos = p; wantsDirty = true; redraw = 3; if (playing) syncPlay(); return; } Item* i; int kk; p = clamp(p, 0, max(0, total() - 1)); int g = globalPos(); if (locate(p, i, kk)) { if (p != g) dir = p > g ? 1 : -1; go(i, kk); } }
static void step(int d) { if (!media()) return; if (playing) setPlaying(false); goPos(globalPos() + d); }
static void resetRange() { ra = rb = -1; }
static void rebuildTl() {
    tl.clear();
    if (cur) { if (curList == 0 && cfg.chain) for (auto& i : lists[0]) tl.push_back(i.get()); else tl.push_back(cur); }
    wantsDirty = true; redraw = 3;
}
static void multiStart(bool play); static void multiStop();
static void activate(int li, int idx, bool play) {
    if (idx < 0 || idx >= (int)lists[li].size()) return; auto it = lists[li][idx].get(); if (it->count() == 0 && !it->video) { toast("재생할 수 있는 이미지가 없습니다."); return; }
    if (li == 1) { multiStart(play); return; } multiStop();
    bool sameTl = li == 0 && curList == 0 && cfg.chain && cur; curList = li; setPlaying(false);
    if (!noSave) if (FILE* f = _wfopen((logDir() + L"\\..\\last.txt").c_str(), L"wb")) { string u = u8(it->path); fwrite(u.data(), 1, u.size(), f); fclose(f); }
    cur = it; k = 0; zoom = 1; pan = {}; if (!sameTl) resetRange(); rebuildTl(); sel = idx; inspected = false; grid = false;
    if (!it->acked && (!it->miss.empty() || it->bads())) wNotice = true;
    if (play && !wNotice) setPlaying(true);
    wantsDirty = true; redraw = 3;
}
static int nextPos(int p) {
    if (loop && ra >= 0 && rb >= ra) { if (p == rb) return ra; }
    if (p + 1 < total()) { if (cfg.mode == 2 && !multiOn) { Item *a, *b; int x; if (locate(p, a, x) && locate(p + 1, b, x) && a != b) { int q = 0; for (auto i : tl) { if (i == a) break; q += i->count(); } return q; } } return p + 1; }
    if (!multiOn && !loop && cfg.mode < 2 && curList == 0 && !cfg.chain && lists[0].size() > 1) return -1; // 다음 항목으로 넘어감
    if (multiOn && cfg.mode) return 0;
    if (cfg.mode == 2) { int q = 0; for (auto i : tl) { if (i == tl.back()) return q; q += i->count(); } }
    return (cfg.mode == 1 || (loop && ra < 0)) ? 0 : -1;
}
static void playEnd() { // 항목 하나가 끝났을 때: 목록의 다음 항목
    if (!multiOn && cur && curList == 0 && !cfg.chain && cfg.mode < 2) { int i = 0; for (; i < (int)lists[0].size(); i++) if (lists[0][i].get() == cur) break; i++; if (i >= (int)lists[0].size() && cfg.mode == 1) i = 0; if (i < (int)lists[0].size() && lists[0].size() > 1) { activate(0, i, true); return; } }
    setPlaying(false);
}
static void removeItem(int li, int idx) {
    bool again = li == 1 && multiOn; if (again) multiStop();
    auto it = lists[li][idx].get(); bool was = it == cur;
    if (was) { setPlaying(false); video.reset(); cur = nullptr; }
    loader.dropItem(it->uid); erase_if(inspectRows, [&](auto& r) { return r.uid == it->uid; });
    tl.clear(); lists[li].erase(lists[li].begin() + idx); sel = min(sel, (int)lists[li].size() - 1);
    if (was) { shownKey = 0; if (!lists[li].empty()) activate(li, min(idx, (int)lists[li].size() - 1), false); else k = 0; }
    resetRange(); rebuildTl(); if (again && !lists[1].empty()) multiStart(false);
}
void appOpen(const vector<wstring>& in, bool external) {
    if (external) tab = 0; // 탐색기에서 연 파일은 재생목록으로 바로 재생
    auto paths = in; sort(paths.begin(), paths.end(), naturalLess);
    int folders = 0; for (auto& p : paths) { DWORD a = GetFileAttributesW(p.c_str()); if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) folders++; }
    if (folders >= 2 && tab == 0 && !external) { cfg.chain = true; saveCfg(); }
    int first = (int)lists[tab].size(), skipped = 0, over = 0;
    for (auto& p : paths) { auto r = openPath(p, cfg.fps); skipped += r.skippedElements; for (auto& i : r.items) { if (tab == 1 && lists[1].size() >= 4) { over++; continue; } if (tab == 1) i->acked = true; lists[tab].push_back(std::move(i)); } }
    int added = (int)lists[tab].size() - first; if (over) toast("동시재생은 4개까지 할 수 있습니다.", 3); if (!added && over) return;
    for (auto& p : paths) L("열기: " + u8(p)); for (int i = first; i < (int)lists[tab].size(); i++) { auto& t = *lists[tab][i]; if (t.video) L(fmt("  동영상 %d×%d %.2ffps %d프레임 소리 %s", t.w, t.h, t.fps, t.count(), t.vi.audio ? "있음" : "없음")); else L(fmt("  시퀀스 %d장, 누락 %d장", t.count(), (int)t.miss.size())); }
    if (!added) { logLine(LogWarn, "  열 수 있는 파일이 없음"); toast("열 수 있는 이미지나 동영상이 없습니다."); return; }
    if (tab == 1) { multiStop(); multiStart(true); }
    else if (cfg.chain && !external && first > 0 && cur && curList == 0) { rebuildTl(); toast(fmt("%d개를 이어 붙였습니다.", added)); for (int i = first; i < (int)lists[0].size(); i++) if (!lists[0][i]->acked && !lists[0][i]->miss.empty()) wNotice = true; }
    else activate(0, first, lists[0][first]->video);
    if (skipped) toast(fmt("렌더 엘리먼트로 보이는 시퀀스 %d개는 뺐습니다.", skipped), 4);
}

// ================================================================ 오류·유사도
static void markBad(Item* it, int num, const char* why) {
    for (auto& f : it->fr) if (f.num == num && !f.bad) {
        FILETIME ft; GetSystemTimeAsFileTime(&ft); uint64_t n = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        if (cfg.live && n > f.mtime && n - f.mtime < 200000000ull) return;  // 방금 저장 중인 파일(20초)은 오류로 보지 않음
        int keep = it == cur && it->count() ? it->numAt(min(k, it->count() - 1)) : -1;
        f.bad = true; f.why = why; logLine(LogWarn, "오류 이미지: " + u8(it->path + L"\\" + f.file) + " (" + why + ")"); it->rebuild();
        if (keep >= 0) k = it->indexOf(keep);
        if (!it->acked) { wNotice = true; }
        if (cfg.stopOnError && it == cur && playing) setPlaying(false);
        wantsDirty = true; redraw = 3; return;
    }
}
static void pairSim(Item* it, int kk) {
    if (kk <= 0 || kk >= it->count()) return; int a = it->numAt(kk - 1), b = it->numAt(kk);
    auto x = it->sig.find(a), y = it->sig.find(b); if (x == it->sig.end() || y == it->sig.end() || it->sim.count(b)) return;
    it->sim[b] = similarity(x->second.data(), y->second.data(), SIGW, SIGH, SIGW, 6); it->simDirty = true;
}
static bool suspect(Item* it, int kk) {
    if (kk <= 0 || kk >= it->count()) return false; int n = it->numAt(kk); auto s = it->sim.find(n); if (s == it->sim.end() || it->okay.count(n)) return false;
    if (s->second.pct < cfg.threshold) return true;
    vector<float> v; for (int d = -6; d <= 6; d++) if (d && kk + d > 0 && kk + d < it->count()) { auto i = it->sim.find(it->numAt(kk + d)); if (i != it->sim.end()) v.push_back(i->second.pct); }
    if (v.size() < 4) return false; nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return s->second.pct < v[v.size() / 2] - 15;
}
static void refreshSuspects(Item* it) {
    static double last = 0; if (!it->simDirty || nowSec() - last < 0.3) return; last = nowSec(); it->simDirty = false; it->suspects.clear();
    for (int i = 1; i < it->count() && it->suspects.size() < 2000; i++) if (suspect(it, i)) it->suspects.push_back(it->numAt(i));
}
static void ackAll() { for (auto i : tl) i->acked = true; wNotice = false; }
static map<uint32_t, map<pair<int, int>, vector<int>>> sizes; static bool scanActive = false;
static int scanThreads() { return ecoNow ? 1 : clamp((int)thread::hardware_concurrency() / 4, 1, 3); }
static void startScan(bool inspect) {
    vector<ScanFrame> f; for (auto it : tl) if (!it->video) for (size_t i = 0; i < it->fr.size(); i++) if (inspect || !it->fr[i].bad) f.push_back({it->uid, it->fr[i].num, it->path + L"\\" + it->fr[i].file, i == 0});
    if (f.empty()) { toast(inspect ? "검수는 이미지 시퀀스에서 쓸 수 있습니다." : "동영상은 재생하면서 자동으로 검사합니다."); return; }
    L(fmt("%s 시작: %d장", inspect ? "검수" : "유사성 분석", (int)f.size())); if (inspect) { inspectRows.clear(); inspected = true; }
    else for (auto it : tl) if (!it->video && cfg.preciseSim) { it->sim.clear(); it->simDirty = true; }
    scan.start(std::move(f), inspect, !inspect, !inspect && cfg.preciseSim, scanThreads(), wake); scanActive = true; sizes.clear(); setPlaying(false); redraw = 3;
}

static void finishInspect() {
    for (auto& s : sizes) if (s.second.size() > 1) { // 혼자 크기가 다른 이미지
        auto m = max_element(s.second.begin(), s.second.end(), [](auto& a, auto& b) { return a.second.size() < b.second.size(); });
        if (auto it = byUid(s.first)) for (auto& e : s.second) if (e.first != m->first) for (int n : e.second) markBad(it, n, "이미지 크기가 다름");
    }
    sizes.clear();
}
static void buildInspectRows() {
    inspectRows.clear();
    for (auto it : tl) {
        vector<InspectRow> v; for (int n : it->miss) v.push_back({it->uid, n, true, "파일 없음", "", it->name});
        for (auto& f : it->fr) if (f.bad) v.push_back({it->uid, f.num, false, f.why, u8(f.file), it->name});
        sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.num < b.num; }); for (auto& r : v) inspectRows.push_back(r);
    }
}

// ================================================================ 뒤쪽 감시: 폴더 새 프레임, 렌더 중인지
struct Watch { uint32_t uid = 0; wstring dir, prefix, ext; };
struct WatchOut { uint32_t uid = 0; vector<Fr> fr; bool eco = false; };
static future<WatchOut> watchJob; static double watchNext = 0;
static bool rendering() {
    static map<DWORD, uint64_t> last; static double lt = 0; map<DWORD, uint64_t> now; double t = nowSec(); uint64_t used = 0; static int hot = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); PROCESSENTRY32W e{sizeof e};
    if (Process32FirstW(s, &e)) do {
        bool m = false; for (auto n : {L"3dsmax.exe", L"3dsmaxcmd.exe", L"AfterFX.exe", L"aerender.exe", L"vray.exe", L"vrayspawner.exe"}) if (!_wcsicmp(n, e.szExeFile)) m = true;
        if (!m) continue;
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID)) {
            FILETIME c, x, kr, us; if (GetProcessTimes(p, &c, &x, &kr, &us)) { auto u = [](FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; }; uint64_t v = u(kr) + u(us); now[e.th32ProcessID] = v; auto i = last.find(e.th32ProcessID); if (i != last.end()) used += v - i->second; }
            CloseHandle(p);
        }
    } while (Process32NextW(s, &e));
    CloseHandle(s); double dt = t - lt; last = now; bool first = lt == 0; lt = t; if (first || dt <= 0) return false;
    double load = used / 1e7 / dt / max(1u, thread::hardware_concurrency()); hot = load > 0.35 ? min(hot + 1, 3) : max(hot - 1, 0); return hot >= 2;
}
static void pollWatch() {
    if (watchJob.valid()) {
        if (watchJob.wait_for(0s) != future_status::ready) return;
        auto o = watchJob.get(); if (o.eco != ecoNow) { ecoNow = o.eco; L(ecoNow ? "렌더 감지: 절전 시작" : "절전 끝"); wantsDirty = true; redraw = 3; }
        Item* it = o.uid ? byUid(o.uid) : nullptr;
        if (it && !o.fr.empty()) {
            unordered_map<int, Fr*> old; for (auto& f : it->fr) old[f.num] = &f; bool ch = o.fr.size() != it->fr.size(); bool grew = o.fr.size() > it->fr.size();
            for (auto& f : o.fr) { auto i = old.find(f.num); if (i == old.end()) { ch = true; continue; } if (i->second->mtime != f.mtime || i->second->size != f.size) { ch = true; loader.invalidate(makeKey(it->uid, f.num)); it->sig.erase(f.num); it->sim.erase(f.num); if (it == cur && it->count() && shownKey == makeKey(it->uid, f.num)) shownKey = 0; } else { f.bad = i->second->bad; f.why = i->second->why; } }
            if (ch) {
                int keep = it == cur && it->count() ? it->numAt(min(k, it->count() - 1)) : -1; vector<int> om = it->miss;
                it->fr = std::move(o.fr); it->rebuild(); if (grew) { it->grew = nowSec(); it->sim.clear(); for (int i = 1; i < it->count(); i++) pairSim(it, i); }
                if (keep >= 0) k = it->indexOf(keep); wantsDirty = true; redraw = 3;
            } else if (it->grew > 0 && nowSec() - it->grew < 33) redraw = max(redraw, 1);
        }
        return;
    }
    if (nowSec() < watchNext) return; watchNext = nowSec() + 3;
    Watch w; if (cfg.live && cur && !cur->video && !cur->still) w = {cur->uid, cur->path, cur->prefix, cur->ext};
    bool eco = cfg.eco;
    watchJob = async(launch::async, [w, eco] { WatchOut o; o.uid = w.uid; if (w.uid) o.fr = listFrames(w.dir, w.prefix, w.ext, false); o.eco = eco && rendering(); return o; });
}

// ================================================================ 텍스처
struct Tex { ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr; int w = 0, h = 0; DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN; uint64_t use = 0; void free() { if (v) v->Release(); if (t) t->Release(); t = nullptr; v = nullptr; } };
static Tex frameTex, uvTex; static bool shownYuv = false; static ID3D11PixelShader* yuvPs = nullptr; static ID3D11Buffer* yuvCb = nullptr; struct YuvCb { float a[4], b[4]; }; static YuvCb yuvVals;
static YuvCb yuvOf(const Image& m) { return {{m.full ? 0 : 16 / 255.f, m.full ? 1 : 255 / 219.f, m.full ? 1 : 255 / 224.f, 0}, {m.bt709 ? 1.5748f : 1.402f, m.bt709 ? .1873f : .3441f, m.bt709 ? .4681f : .7141f, m.bt709 ? 1.8556f : 1.772f}}; }
static Tex iconTex, logoTex, logoGray; static unordered_map<uint64_t, Tex> thumbTex; static uint64_t texUse = 0; static ID3D11SamplerState* smooth = nullptr; static ID3D11BlendState* opaque = nullptr;
static void upload(Tex& x, const uint8_t* px, int w, int h, bool mips, DXGI_FORMAT f = DXGI_FORMAT_B8G8R8A8_UNORM) {
    if (!x.t || x.w != w || x.h != h || x.f != f) {
        x.free(); x.w = w; x.h = h; x.f = f; D3D11_TEXTURE2D_DESC d{}; d.Width = w; d.Height = h; d.MipLevels = mips ? 0 : 1; d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0); d.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
        if (FAILED(host.dev->CreateTexture2D(&d, nullptr, &x.t))) { x.t = nullptr; return; }
        host.dev->CreateShaderResourceView(x.t, nullptr, &x.v);
    }
    host.ctx->UpdateSubresource(x.t, 0, nullptr, px, w * (f == DXGI_FORMAT_R8_UNORM ? 1 : f == DXGI_FORMAT_R8G8_UNORM ? 2 : 4), 0); if (mips) host.ctx->GenerateMips(x.v);
}
static ImTextureRef ref(Tex& t) { return ImTextureRef((ImTextureID)(intptr_t)t.v); }
static Tex* thumbOf(uint64_t key) {
    auto i = thumbTex.find(key); if (i != thumbTex.end()) { i->second.use = ++texUse; return &i->second; }
    auto im = loader.thumb(key); if (!im) return nullptr;
    if (thumbTex.size() > 260) { auto v = min_element(thumbTex.begin(), thumbTex.end(), [](auto& a, auto& b) { return a.second.use < b.second.use; }); v->second.free(); thumbTex.erase(v); }
    Tex t; upload(t, im->px.data(), im->w, im->h, false); t.use = ++texUse; return &(thumbTex[key] = t);
}
static void loadResTex(Tex& t, int id) { // 프로그램 안에 든 PNG
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA); if (!r) return; auto p = (const uint8_t*)LockResource(LoadResource(nullptr, r)); int n = *(const int*)p, h = *(const int*)(p + 4); upload(t, p + 8, n, h, true);
}

// ================================================================ 읽을 프레임 정하기
static size_t memLimit() { size_t l = size_t(cfg.memGB) << 30; return ecoNow ? min<size_t>(l, 512u << 20) : l; }
static int stripBase(int n) { return globalPos() - n / 2; }  // 지금 프레임이 언제나 한가운데
struct Cell { Item* it = nullptr; unique_ptr<Video> vid; Tex tex, uv; uint64_t shown = 0; bool yuv = false, half = false; int w = 0, h = 0; YuvCb vals{}; int at = 0; };
static Cell cells[4]; static int cellN = 0;
static int cellFrame(Cell& c, int pos) { return clamp((int)floor(pos / multiFps * c.it->fps + 1e-4), 0, max(0, c.it->count() - 1)); }
static Item* multiAudio() { for (int o = 0; o < cellN; o++) { Item* i = cells[(multiSel + o) % cellN].it; if (i->video && i->vi.audio) { if (o && cells[multiSel].it->video) return nullptr; return i; } } return nullptr; }
static void multiStop() { if (!multiOn) return; setPlaying(false); multiOn = false; for (auto& c : cells) { c.vid.reset(); c.tex.free(); c.uv.free(); c = Cell{}; } cellN = 0; multiPos = multiN = 0; loop = false; resetRange(); zoom = 1; pan = {}; loader.clear(); wantsDirty = true; redraw = 3; }
static void closeMedia();
static void multiStart(bool play) {
    multiStop(); if (cur) closeMedia(); cellN = 0; double dur = 0; multiFps = 0; for (auto& i : lists[1]) if (cellN < 4 && i->count() > 0) { cells[cellN++].it = i.get(); multiFps = max(multiFps, i->fps); dur = max(dur, i->count() / i->fps); }
    if (!cellN) { toast("재생할 수 있는 항목이 없습니다."); return; } multiOn = true; multiPos = 0; multiN = max(1, (int)lround(dur * multiFps)); multiSel = 0; for (int i = cellN - 1; i >= 0; i--) if (cells[i].it->video && cells[i].it->vi.audio) multiSel = i; grid = false; loop = false; resetRange(); L(fmt("동시재생: %d개", cellN)); wantsDirty = true; if (play) setPlaying(true);
}
static void multiWants() {
    size_t vmem = 0, seqB = 0; bool half = playing || scrubbing; vector<Job> j;
    for (int i = 0; i < cellN; i++) { auto& c = cells[i]; if (c.it->video) vmem += size_t(c.it->w) * c.it->h * 3 / 2 * 10; else seqB += size_t(max(c.it->w, 1920)) * max(c.it->h, 1080) * (half ? 1 : 4); }
    size_t lim = seqB ? memLimit() : 0; loader.setPolicy(max<size_t>(lim, vmem), ecoNow ? 1 : clamp((int)thread::hardware_concurrency() / 3, 2, 4), ecoNow);
    int ahead = playing ? (int)min<size_t>(900, seqB ? memLimit() / 100 * 80 / seqB : 8) : 3;
    for (int n = 0; n <= max(ahead, 8); n++) for (int i = 0; i < cellN; i++) {
        auto& c = cells[i]; int f = cellFrame(c, multiPos), q = f + n; if (playing && loop && ra >= 0 && multiPos + n > rb) q = cellFrame(c, ra + (multiPos + n - rb - 1) % max(1, rb - ra + 1)); if (q >= c.it->count() || (n > ahead && !c.it->video)) continue;
        if (c.it->video) { if (n <= 8) j.push_back({c.it->key(q), L""}); } else j.push_back({c.it->key(q), c.it->fileAt(q), half, false});
    }
    for (int i = 0; i < cellN; i++) if (cells[i].it->video) { auto& c = cells[i]; if (!c.vid) c.vid = make_unique<Video>(c.it->path, c.it->uid, c.it->vi, loader, cfg.hw, wake); c.vid->target(cellFrame(c, multiPos), playing, dir, 5); }
    loader.setWants(std::move(j));
}
static void multiAdvance() {
    double n = nowSec(), c = audioOn ? audio.clock() : -2; if (c == -1 && n - audioStart < 0.8) return; int due;
    if (c >= 0) { due = (int)floor(c * multiFps + 1e-3); t0 = n; k0 = due; } else { if (audioOn) { audioOn = false; t0 = n; k0 = multiPos; } due = k0 + (int)floor((n - t0) * multiFps); }
    if (due <= multiPos) return; if (c < 0 && due > multiPos + 3) due = multiPos + 3;
    if (loop && ra >= 0 && multiPos <= rb && due > rb) { multiPos = ra; syncPlay(); wantsDirty = true; redraw = max(redraw, 1); return; }
    if (due >= multiN) { int p = nextPos(multiN - 1); if (p < 0) { multiPos = multiN - 1; setPlaying(false); } else { multiPos = p; syncPlay(); } wantsDirty = true; redraw = 3; return; }
    bool ready = true; for (int i = 0; i < cellN; i++) { auto& x = cells[i]; if (x.vid && x.vid->failed) continue; if (x.vid && x.vid->frames < x.it->vi.frames) x.it->vi.frames = max(1, (int)x.vid->frames); if (!loader.has(x.it->key(cellFrame(x, due)))) { ready = false; if (x.vid) x.vid->target(cellFrame(x, due), true, 1, 5); } }
    if (!ready) { if (!lateSince) lateSince = n; if (c < 0) { t0 = n; k0 = multiPos; t0 -= 1 / multiFps; } if (n - lateSince < (c < 0 ? 2.0 : 0.15)) return; } lateSince = 0;
    multiPos = due; wantsDirty = true; redraw = max(redraw, 1);
}
static void multiUpload() {
    for (int i = 0; i < cellN; i++) { auto& c = cells[i]; if (!c.it->count()) continue; c.at = cellFrame(c, multiPos); uint64_t key = c.it->key(c.at); if (key == c.shown && !c.half) continue; auto im = loader.get(key); if (!im || (key == c.shown && im->half)) continue;
        if (im->yuv && yuvPs) { upload(c.tex, im->px.data(), im->w, im->h, true, DXGI_FORMAT_R8_UNORM); upload(c.uv, im->px.data() + size_t(im->w) * im->h, (im->w + 1) / 2, (im->h + 1) / 2, true, DXGI_FORMAT_R8G8_UNORM); c.vals = yuvOf(*im); } else upload(c.tex, im->px.data(), im->w, im->h, true); c.yuv = im->yuv; c.shown = key; c.half = im->half; c.w = im->fw; c.h = im->fh; redraw = max(redraw, 1); if (c.half && !playing && !scrubbing) wantsDirty = true; }
}
static void updateWants() {
    if (multiOn) { video.reset(); multiWants(); return; }
    size_t vf = cur ? size_t(cur->w) * cur->h * 3 / 2 : 0; loader.setPolicy(cur && cur->video ? min<size_t>(memLimit(), max<size_t>(vf * (playing ? 10 : 20), 16u << 20)) : memLimit(), ecoNow ? 1 : clamp((int)thread::hardware_concurrency() / 3, 2, 4), ecoNow);
    if (!cur || cur->count() == 0) { loader.setWants({}); video.reset(); return; }
    k = clamp(k, 0, cur->count() - 1); vector<Job> j;
    if (cur->video) {
        if (!video || video->uid != cur->uid) { video.reset(); video = make_unique<Video>(cur->path, cur->uid, cur->vi, loader, cfg.hw, wake); }
        int ahead = 6;
        video->sigs = wSim; video->target(k, playing, dir, ahead);
        for (int i = 0; i <= ahead + 1 && k + i < cur->count(); i++) j.push_back({cur->key(k + i), L""});
        for (int i = 1; i < 13 && k - i >= 0; i++) j.push_back({cur->key(k - i), L""});
    } else {
        if (video) video.reset();
        bool half = (playing && cfg.halfPlay) || scrubbing; size_t fb = max<size_t>(1, size_t(max(cur->w, 1920)) * max(cur->h, 1080) * (half ? 1 : 4));
        int cap = (int)min<size_t>(1500, max<size_t>(3, memLimit() / 100 * 85 / fb)); int g = globalPos();
        auto add = [&](int p, bool h, bool th) { Item* i; int kk; if (locate(p, i, kk) && !i->video) j.push_back({i->key(kk), i->fileAt(kk), h, th}); };
        add(g, half, false);
        if (playing) { int p = g; for (int n = 1; n < cap; n++) { p = nextPos(p); if (p < 0 || p == g) break; add(p, half, false); } }
        else if (!scrubbing) for (int n = 1; n <= min(8, cap / 2); n++) { add(g + n * dir, false, false); if (n <= 3) add(g - n * dir, false, false); }
        if (!playing) { if (grid) for (int i = gridA; i >= 0 && i <= gridB; i++) add(i, true, true); int ns = host.fullscreen ? 25 : 15, b = stripBase(ns); for (int i = 0; i < ns; i++) add(b + i, true, true); }
    }
    loader.setWants(std::move(j));
}
static void advance() {
    if (playing && multiOn) { multiAdvance(); return; }
    if (!playing || !cur) return; double n = nowSec();
    auto moveTo = [&](int p) {
        Item* i; int kk; if (p < 0 || !locate(p, i, kk)) { playEnd(); return; }
        int from = k; Item* was = cur; cur = i; k = kk; wantsDirty = true; redraw = max(redraw, 1);
        if (was != cur || (cur->video && kk != from + 1 && kk <= from)) syncPlay();
        if (cfg.autoSim && suspect(cur, k) && !wSim) toast(fmt("연속성 저하: %d 프레임, 유사도 %.1f%%", cur->numAt(k), cur->sim[cur->numAt(k)].pct));
        if (cfg.stopOnError && was == cur && !cur->video && kk == from + 1 && cur->numAt(kk) - cur->numAt(from) != cur->step) { setPlaying(false); toast("빠진 프레임 위치에서 멈췄습니다."); }
    };
    if (cur->video) {
        if (video && video->failed) { logLine(LogError, "동영상 재생 실패: " + u8(cur->path)); setPlaying(false); toast("이 동영상은 재생할 수 없습니다."); return; }
        if (video && video->uid == cur->uid && video->frames != cur->vi.frames) { cur->vi.frames = max(1, (int)video->frames); redraw = 1; }
        double c = audioOn ? audio.clock() : -2; int due;
        if (c == -1 && n - audioStart < 0.8) return;
        if (c >= 0) { due = (int)floor(c * cur->fps + 1e-3); t0 = n; k0 = due; }
        else { if (audioOn) { if (n - audioStart < 1.5) logLine(LogWarn, "소리 장치를 쓸 수 없어 소리 없이 재생합니다."); audioOn = false; t0 = n; k0 = k; } due = k0 + (int)floor((n - t0) * cur->fps); }
        if (due <= k) return;
        int g = globalPos(), base = g - k;
        if (loop && ra >= 0 && g <= rb && base + due > rb) { moveTo(ra); syncPlay(); return; }
        if (due >= cur->count()) { int nx = nextPos(base + cur->count() - 1); moveTo(nx); if (playing && nx >= 0) syncPlay(); return; }
        if (loader.has(cur->key(due))) { lateSince = 0; moveTo(base + due); }
        else {
            for (int q = due - 1; q > k && q > due - 4; q--) if (loader.has(cur->key(q))) { moveTo(base + q); break; }
            if (video) video->target(due, true, 1, 6);
            if (!lateSince) lateSince = n; else if (n - lateSince > 0.4 && c < 0) { t0 = n; k0 = k; lateSince = 0; }
        }
    } else {
        if (n < nextDue) return;
        int p = nextPos(globalPos()); if (p < 0) { playEnd(); return; }
        Item* i; int kk; if (!locate(p, i, kk)) return;
        if (!i->video && !loader.has(i->key(kk))) { nextDue = n; return; }
        double per = 1 / cur->fps; nextDue += per; if (n - nextDue > per) nextDue = n + per * 0.5;
        Item* was = cur; moveTo(p); if (was != cur && playing) nextDue = n + per;
    }
}

// ================================================================ 자체 점검(--selftest)
static void closeMedia(); static void togglePlay(); extern bool noticeManual;
static bool testing = false; static wstring testDir; static int testStep = 0; static double testAt = 0; static FILE* testLog = nullptr;
static void tlog(const string& s) { if (testLog) { fprintf(testLog, "%s\n", s.c_str()); fflush(testLog); } }
static void shot(const wchar_t* n) { host.shot = testDir + L"\\" + n + L".bmp"; redraw = 4; }
static size_t memMB() { PROCESS_MEMORY_COUNTERS_EX m{sizeof m}; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m); return m.PrivateUsage >> 20; }
static int testVal = 0; static double testCpu = 0;
static void runTest() {
    double n = nowSec(); if (n < testAt) return; auto next = [&](double s) { testStep++; testAt = n + s; redraw = 3; };
    switch (testStep) {
    case 0: tlog(fmt("version=%s", APP_VERSION)); tlog(fmt("idle_mem_mb=%d", (int)memMB())); testVal = 0; shot(L"00-empty"); next(2); break;
    case 1: { vector<wstring> seqs; WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW((testDir + L"\\media\\shot*").c_str(), &d); if (h != INVALID_HANDLE_VALUE) { do seqs.push_back(testDir + L"\\media\\" + d.cFileName); while (FindNextFileW(h, &d)); FindClose(h); } appOpen(seqs); tlog(fmt("items=%d total=%d", (int)lists[0].size(), total())); for (auto& i : lists[0]) tlog(fmt("seq %s play=%d miss=%s", i->name.c_str(), i->count(), rangeText(i->miss).c_str())); next(2.5); break; }
    case 2: tlog(fmt("notice=%d", wNotice)); shot(L"01-notice"); next(1); break;
    case 3: ackAll(); goPos(30); next(1.5); break;
    case 4: tlog(fmt("shown_full=%d", shownKey == cur->key(k) && !shownHalf)); shot(L"02-player"); next(1); break;
    case 5: goPos(0); testVal = 0; setPlaying(true); next(3); break;
    case 6: tlog(fmt("seq_play_3s pos=%d half=%d mem=%d cache=%d", globalPos(), shownHalf, (int)memMB(), (int)loader.count())); setPlaying(false); next(0.6); break;
    case 7: tlog(fmt("pause_full=%d", !shownHalf)); wSettings = true; shot(L"03-settings"); next(1); break;
    case 8: wSettings = false; wInspect = true; startScan(true); next(4); break;
    case 9: if (scan.running()) { testAt = n + 0.5; break; } tlog(fmt("inspect rows=%d", (int)inspectRows.size())); for (auto& r : inspectRows) tlog(fmt("  %s %d %s", r.item.c_str(), r.num, r.why.c_str())); wSim = true; shot(L"04-inspect"); next(1); break;
    case 10: wInspect = false; wNotice = false; startScan(false); next(3); break;
    case 11: { if (scan.running()) { testAt = n + 0.5; break; } for (auto it : tl) { it->simDirty = true; it->suspects.clear(); for (int i = 1; i < it->count(); i++) if (suspect(it, i)) it->suspects.push_back(it->numAt(i)); string s; for (int x : it->suspects) s += fmt("%d(%.1f) ", x, it->sim[x].pct); tlog(fmt("sim %s n=%d suspects=%s", it->name.c_str(), (int)it->sim.size(), s.c_str())); if (!it->suspects.empty()) go(it, it->indexOf(it->suspects[0]) - 1); } next(1); break; }
    case 12: shot(L"05-sim"); next(1); break;
    case 13: wSim = false; showAlpha = true; { Item* a = nullptr; for (auto i : tl) if (i->name.find("alpha") != string::npos) a = i; if (a) go(a, 5); } next(1.5); break;
    case 14: tlog(fmt("alpha=%d", shownAlpha)); shot(L"06-alpha"); next(1); break;
    case 15: showAlpha = false; grid = true; next(3); break;
    case 16: host.setFullscreen(true); grid = false; cfg.strip = 2; loop = true; ra = 30; rb = 34; goPos(32); shot(L"07-fullscreen"); next(1); break;
    case 17: host.setFullscreen(false); grid = false; loop = true; ra = 10; rb = 20; goPos(12); setPlaying(true); next(2); break;
    case 18: tlog(fmt("range_ok=%d", globalPos() >= 10 && globalPos() <= 20)); setPlaying(false); loop = false; resetRange(); { FILETIME c, e, kk, u; GetProcessTimes(GetCurrentProcess(), &c, &e, &kk, &u); cfg.chain = false; testCpu = ((uint64_t(kk.dwHighDateTime) << 32 | kk.dwLowDateTime) + (uint64_t(u.dwHighDateTime) << 32 | u.dwLowDateTime)) / 1e7; vector<wstring> v{testDir + L"\\media\\video.mp4"}; tab = 0; appOpen(v); } next(3); break;
    case 19: tlog(fmt("video_mem=%d cpu_total=%.2f", (int)memMB(), [] { FILETIME c, e, k, u; GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u); return ((uint64_t(k.dwHighDateTime) << 32 | k.dwLowDateTime) + (uint64_t(u.dwHighDateTime) << 32 | u.dwLowDateTime)) / 1e7; }() - testCpu)); tlog(fmt("av_diff=%.3f", audio.clock() >= 0 ? k / cur->fps - audio.clock() : 0.0)); tlog(fmt("video playing=%d pos=%d frames=%d shown=%d audio=%.2f hw=%d", playing, k, cur ? cur->count() : 0, cur && shownKey == cur->key(k), audio.clock(), video ? (int)video->hwUsed : 0)); shot(L"08-video"); next(1); break;
    case 20: setPlaying(false); goPos(50); next(1); break;
    case 21: tlog(fmt("video_seek k=%d shown=%d", k, shownKey == cur->key(k))); step(-1); next(0.6); break;
    case 22: tlog(fmt("video_back k=%d shown=%d", k, shownKey == cur->key(k))); step(-1); next(0.6); break;
    case 23: tlog(fmt("video_back k=%d shown=%d", k, shownKey == cur->key(k))); goPos(total() - 1); next(1); break;
    case 24: tlog(fmt("video_end k=%d of %d shown=%d", k, cur->count(), shownKey == cur->key(k))); { vector<wstring> v{testDir + L"\\media\\prores.mov"}; tab = 0; appOpen(v); } next(3); break;
    case 25: tlog(fmt("prores k=%d of %d shown=%d alpha=%d", k, cur->count(), shownKey != 0 && shownKey >> 32 == cur->uid, shownAlpha)); setPlaying(false); wUpdate = true; updater.check(wake); next(5); break;
    case 26: { closeMedia(); bool a = !cur && !lists[0].empty(); togglePlay(); tlog(fmt("stop_ok=%d mem=%d", a && cur && cur->video, (int)memMB())); closeMedia(); } tlog(fmt("update_state=%d ver=%s err=%s", (int)updater.state.load(), updater.version().c_str(), updater.error().c_str())); shot(L"09-update"); next(1); break;
    case 27: wUpdate = false; wLog = true; wAssoc = true; tlog(fmt("log_lines=%d", (int)logTail().size())); testVal = 0; shot(L"10-log"); next(2); break;
    case 28: { wUpdate = wLog = wAssoc = false; tab = 1; appOpen({testDir + L"\\media\\shot_010_001", testDir + L"\\media\\video.mp4", testDir + L"\\media\\prores.mov", testDir + L"\\media\\shot_010_003_alpha", testDir + L"\\media\\shot_010_001"}); tlog(fmt("multi cells=%d n=%d playing=%d", cellN, multiN, playing)); next(2.5); break; }
    case 29: { setPlaying(false); next(0.8); break; }
    case 30: { int ok = 0; for (int i = 0; i < cellN; i++) ok += cells[i].shown == cells[i].it->key(cellFrame(cells[i], multiPos)); tlog(fmt("multi_ok=%d pos=%d moved=%d mem=%d", ok, multiPos, multiPos > 10, (int)memMB())); shot(L"11-multi"); next(1); break; }
    case 31: copyFrame(); next(0.5); break;
    case 32: { closeMedia(); tab = 0; activate(0, 0, false); copyFrame(); int bw = 0; if (OpenClipboard(host.hwnd)) { if (auto h = GetClipboardData(CF_DIB)) if (auto p = (BITMAPINFOHEADER*)GlobalLock(h)) { bw = p->biWidth; GlobalUnlock(h); } CloseClipboard(); } tlog(fmt("copy_w=%d multi_off=%d", bw, !multiOn)); testVal = 0; next(0.5); break; }
    case 33: if (testVal < 30) { testVal++; bool o = testVal & 1; wSettings = wSim = wLog = wAssoc = wUpdate = wInspect = o; noticeManual = wNotice = o; testAt = n + 0.15; redraw = 3; break; } tlog(fmt("subs_cycled=%d", testVal)); next(0.5); break;
    case 34: tlog(fmt("end_mem_mb=%d", (int)memMB())); tlog("done=1"); fclose(testLog); testLog = nullptr; host.quit(); next(100); break;
    }
}

// ================================================================ 매번 처리
bool appTick() {
    for (auto& r : loader.drain()) {
        Item* it = byUid(uint32_t(r.key >> 32)); if (!it) continue; int num = int(uint32_t(r.key)) + (it->video ? 1 : 0);
        if (r.err) { markBad(it, num, r.err); continue; }
        it->w = r.w; it->h = r.h;
        if (!r.sig.empty()) {
            if (it->sig.size() > 8000) it->sig.clear();
            it->sig[num] = std::move(r.sig); int kk = it->indexOf(num);
            if (it->count() && it->numAt(kk) == num) { pairSim(it, kk); pairSim(it, kk + 1); }
        }
        if (multiOn || !playing || (cur && !cur->video && !loader.has(cur->key(min(k, max(0, cur->count() - 1)))))) redraw = max(redraw, 1);
        if (it == cur && it->count() && r.key == it->key(min(k, it->count() - 1))) redraw = max(redraw, 1);
    }
    for (auto& r : scan.drain()) {
        Item* it = byUid(r.uid); if (!it) continue; redraw = max(redraw, 1);
        if (r.err && scan.isInspect) markBad(it, r.num, r.err); else if (!r.err && scan.isInspect) sizes[r.uid][{r.w, r.h}].push_back(r.num);
        if (r.hasSim) { it->sim[r.num] = r.sim; it->simDirty = true; }
        if (!r.sig.empty() && it->sig.size() < 8000) it->sig[r.num] = std::move(r.sig);
    }
    bool run = scan.running(); if (scanActive && !run) { scanActive = false; L(fmt("%s 끝: %d/%d장", scan.isInspect ? "검수" : "유사성 분석", (int)scan.done, scan.total)); if (scan.isInspect) { finishInspect(); buildInspectRows(); if (inspected) wNotice = false; } redraw = 3; }
    if (run && scan.isInspect) { static double l = 0; if (nowSec() - l > 0.5) { l = nowSec(); buildInspectRows(); redraw = max(redraw, 1); } }
    if (!wInspect && scan.running() && scan.isInspect) { scan.cancel(); redraw = 3; }
    pollWatch(); if (testing) runTest(); advance();
    if (multiOn) multiUpload();
    if (cur && cur->count()) {
        k = clamp(k, 0, cur->count() - 1); uint64_t key = cur->key(k);
        if (key != shownKey || shownHalf) if (auto im = loader.get(key)) if (key != shownKey || !im->half) { if (im->yuv && yuvPs) { upload(frameTex, im->px.data(), im->w, im->h, true, DXGI_FORMAT_R8_UNORM); upload(uvTex, im->px.data() + size_t(im->w) * im->h, (im->w + 1) / 2, (im->h + 1) / 2, true, DXGI_FORMAT_R8G8_UNORM); yuvVals = yuvOf(*im); host.ctx->UpdateSubresource(yuvCb, 0, nullptr, &yuvVals, 0, 0); } else upload(frameTex, im->px.data(), im->w, im->h, true); shownYuv = im->yuv; shownKey = key; shownHalf = im->half; shownAlpha = im->alpha; shownW = im->fw; shownH = im->fh; if (shownHalf && !playing && !scrubbing) wantsDirty = true; redraw = max(redraw, 1); }
    }
    if (wantsDirty) { wantsDirty = false; updateWants(); }
    static Updater::State us = Updater::Idle; if (updater.state != us) { us = updater.state; redraw = 3; if (us == Updater::Failed) logLine(LogWarn, "업데이트: " + updater.error()); else if (us == Updater::Latest) L("업데이트: 최신 버전"); else if (us == Updater::Available) L("업데이트: 새 버전 " + updater.version()); else if (us == Updater::Ready) L("업데이트: 설치 시작 " + updater.version()); if (us == Updater::Available) { wUpdate = true; if (host.updateNow) updater.download(wake); } if (us == Updater::Ready) { if (updater.launch()) { saveCfg(); host.quit(); } else toast("설치 파일을 실행하지 못했습니다."); } }
    if (us == Updater::Downloading) redraw = max(redraw, 1);
    static double checkAt = nowSec() + (host.updateNow ? 1 : 4); if (!testing && nowSec() > checkAt) { checkAt = nowSec() + 6 * 3600; updater.check(wake); }
    if (toastEnd && nowSec() > toastEnd) { toastEnd = 0; redraw = max(redraw, 1); }
    if (redraw > 0) { redraw--; return true; } return false;
}
static RECT vidRect{};
void appVideoRect(RECT& r) { r = vidRect; }
bool appPlaying() { return playing; }
double appWait() {
    if (redraw > 0) return 0;
    double w = testing ? 0.05 : 1.0;
    if (playing && multiOn) w = 0.006;
    if (playing && cur) w = cur->video ? clamp(1 / cur->fps * .25, 0.004, 0.012) : clamp(nextDue - nowSec(), 0.001, 0.05);
    if (toastEnd) w = min(w, max(0.02, toastEnd - nowSec()));
    return w;
}

// ================================================================ 화면
#define C(r, g, b) IM_COL32(r, g, b, 255)
static const ImU32 BG = C(12, 12, 12), PN = C(26, 26, 26), P2 = C(42, 42, 42), LN = C(66, 66, 66), TX = C(255, 255, 255), DM = C(224, 224, 224), AC = C(181, 211, 52), ON = C(0, 0, 0), SELC = C(47, 54, 24), YE = C(236, 229, 28), WARN = C(245, 165, 36), ERR = C(255, 107, 111), HV = C(62, 62, 62);
static const ImU32 BLOCK[] = {C(110, 168, 255), C(95, 208, 138), C(245, 184, 61), C(214, 139, 255), C(255, 140, 120), C(90, 210, 220)};
static float S = 1; static ImFont *FR, *FB, *FN, *FT; static bool winFont = false; /* FT: 로고 글자 */ static float px(float v) { return floorf(v * S + 0.5f); }
static float fz(ImFont* f, float sz) { return sz * S * (f == FN && !winFont || f == FT ? 1.1f : 1.f); }
static void T(ImDrawList* d, ImFont* f, float sz, ImVec2 p, ImU32 c, const string& s) { d->AddText(f, fz(f, sz), {floorf(p.x), floorf(p.y)}, c, s.data(), s.data() + s.size()); }
static ImVec2 TS(ImFont* f, float sz, const string& s) { return f->CalcTextSizeA(fz(f, sz), FLT_MAX, 0, s.data(), s.data() + s.size()); }
static void Tc(ImDrawList* d, ImFont* f, float sz, ImVec2 a, ImVec2 b, ImU32 c, const string& s) { auto t = TS(f, sz, s); T(d, f, sz, {floorf((a.x + b.x - t.x) / 2), floorf((a.y + b.y - t.y) / 2)}, c, s); }
static string clipText(ImFont* f, float sz, const string& s, float w) { if (TS(f, sz, s).x <= w) return s; string r = s; while (!r.empty() && TS(f, sz, r + "…").x > w) { do r.pop_back(); while (!r.empty() && (r.back() & 0xC0) == 0x80); if (!r.empty() && (r.back() & 0x80)) r.pop_back(); } return r + "…"; }
static void icon(ImDrawList* d, int i, ImVec2 c, float sz, ImU32 col) {
    float u = float(i % ICON_COLS), v = float(i / ICON_COLS), W = ICON_COLS * ICON_CELL, H = ICON_ROWS * ICON_CELL, h = floorf(sz * S / 2 + .5f); c = {floorf(c.x), floorf(c.y)};
    d->AddImage(ref(iconTex), {c.x - h, c.y - h}, {c.x + h, c.y + h}, {(u * ICON_CELL + 4) / W, (v * ICON_CELL + 4) / H}, {(u * ICON_CELL + 44) / W, (v * ICON_CELL + 44) / H}, col);
}
static void setImage(const ImDrawList*, const ImDrawCmd*);
static void photo(ImDrawList* d, ImTextureRef t, ImVec2 a, ImVec2 b, ImVec2 u = {0, 0}, ImVec2 v = {1, 1}, ImU32 c = IM_COL32_WHITE) { d->AddCallback(setImage, nullptr); d->AddImage(t, a, b, u, v, c); d->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr); }
static bool iconBtn(const char* id, int ic, ImVec2 p, ImVec2 sz, ImU32 col, const char* tip, float isz = 17, ImU32 bg = 0) {
    auto d = ImGui::GetWindowDrawList(); ImGui::SetCursorScreenPos(p); bool r = ImGui::InvisibleButton(id, sz); bool h = ImGui::IsItemHovered();
    if (bg || h) d->AddRectFilled(p, {p.x + sz.x, p.y + sz.y}, bg && !h ? bg : bg ? bg : HV, px(4));
    icon(d, ic, {p.x + sz.x / 2, p.y + sz.y / 2}, isz, col); if (h && tip) ImGui::SetTooltip("%s", tip); return r;
}
static bool textBtn(const char* id, const string& s, ImVec2 p, ImVec2 sz, ImU32 bg, ImU32 col, const char* tip = nullptr, int ic = -1, ImU32 icol = 0, float fs = 14) {
    auto d = ImGui::GetWindowDrawList(); ImGui::SetCursorScreenPos(p); bool r = ImGui::InvisibleButton(id, sz); bool h = ImGui::IsItemHovered();
    d->AddRectFilled(p, {p.x + sz.x, p.y + sz.y}, h && bg == P2 ? HV : bg, px(4)); float tw = TS(FR, fs, s).x, iw = ic >= 0 ? px(18) : 0, x = p.x + (sz.x - tw - iw) / 2;
    if (ic >= 0) icon(d, ic, {x + px(7), p.y + sz.y / 2}, 14, icol ? icol : col);
    Tc(d, FR, fs, {x + iw, p.y}, {x + iw + tw, p.y + sz.y}, col, s); if (h && tip) ImGui::SetTooltip("%s", tip); return r;
}
static bool primary(const char* l, ImVec2 sz) {
    ImGui::PushStyleColor(ImGuiCol_Button, AC); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, C(200, 228, 80)); ImGui::PushStyleColor(ImGuiCol_ButtonActive, C(160, 190, 40)); ImGui::PushStyleColor(ImGuiCol_Text, ON); ImGui::PushFont(FB, 0);
    bool r = ImGui::Button(l, sz); ImGui::PopFont(); ImGui::PopStyleColor(4); return r;
}
static ID3D11PixelShader* imgPs = nullptr; static ID3D11BlendState* alphaBl = nullptr;
static void setImage(const ImDrawList*, const ImDrawCmd*) { host.ctx->OMSetBlendState(alphaBl, nullptr, ~0u); host.ctx->PSSetShader(imgPs, nullptr, 0); }
static void setOpaque(const ImDrawList*, const ImDrawCmd*) { host.ctx->PSSetShader(imgPs, nullptr, 0); host.ctx->OMSetBlendState(opaque, nullptr, ~0u); host.ctx->PSSetSamplers(0, 1, &smooth); }
static void setYuv(const ImDrawList*, const ImDrawCmd*) { host.ctx->OMSetBlendState(opaque, nullptr, ~0u); host.ctx->PSSetSamplers(0, 1, &smooth); host.ctx->PSSetShader(yuvPs, nullptr, 0); host.ctx->PSSetConstantBuffers(0, 1, &yuvCb); host.ctx->PSSetShaderResources(1, 1, &uvTex.v); }
static void setSmooth(const ImDrawList*, const ImDrawCmd*) { host.ctx->OMSetBlendState(alphaBl, nullptr, ~0u); host.ctx->PSSetShader(imgPs, nullptr, 0); host.ctx->PSSetSamplers(0, 1, &smooth); }

static vector<wstring> pick(bool folders) {
    vector<wstring> out; IFileOpenDialog* d; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    DWORD o; d->GetOptions(&o); d->SetOptions(o | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | (folders ? FOS_PICKFOLDERS : 0)); d->SetTitle(folders ? L"이미지 시퀀스 폴더 열기" : L"동영상 또는 이미지 열기");
    COMDLG_FILTERSPEC f[]{{L"동영상·이미지", L"*.mp4;*.mov;*.avi;*.mkv;*.wmv;*.m4v;*.webm;*.mpg;*.ts;*.png;*.jpg;*.jpeg;*.tga;*.tif;*.tiff;*.bmp"}, {L"모든 파일", L"*.*"}}; if (!folders) d->SetFileTypes(2, f);
    logModal(1); HRESULT shown = d->Show(host.hwnd); logModal(-1); if (SUCCEEDED(shown)) { IShellItemArray* a; if (SUCCEEDED(d->GetResults(&a))) { DWORD n = 0; a->GetCount(&n); for (DWORD i = 0; i < n; i++) { IShellItem* it; PWSTR p; if (SUCCEEDED(a->GetItemAt(i, &it))) { if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out.push_back(p); CoTaskMemFree(p); } it->Release(); } } a->Release(); } }
    d->Release(); return out;
}
static void revealCurrent() {
    if (!cur) return; wstring p = cur->count() ? cur->fileAt(min(k, cur->count() - 1)) : cur->path; if (auto l = ILCreateFromPathW(p.c_str())) { SHOpenFolderAndSelectItems(l, 0, nullptr, 0); ILFree(l); }
}
static void setIn() { if (!media()) return; ra = globalPos(); if (rb < ra) rb = total() - 1; loop = true; redraw = 3; }
static void setOut() { if (!media()) return; rb = globalPos(); if (ra < 0 || ra > rb) ra = 0; loop = true; redraw = 3; }
static bool single() { return tl.size() == 1; }
static string frameLabel() { if (multiOn) return fmt("%05d", multiPos + 1); if (!cur || !cur->count()) return "0"; return fmt("%05d", single() ? cur->numAt(k) : globalPos() + 1); }
static int lastLabel() { if (multiOn) return multiN; if (!cur || !cur->count()) return 0; return single() ? cur->numAt(cur->count() - 1) : total(); }
static void jumpFrame(int n) { if (multiOn) { goPos(n - 1); return; } if (!cur) return; if (single()) go(cur, cur->indexOf(n)); else goPos(n - 1); }
static void jumpTime(const char* s) {
    vector<double> v; string t; for (const char* p = s;; p++) { if (*p && (isdigit((unsigned char)*p) || *p == '.')) t += *p; else { if (!t.empty()) v.push_back(atof(t.c_str())); t.clear(); if (!*p) break; } }
    if (v.empty() || !media()) return; double sec = 0, f = 0; if (v.size() >= 4) { f = v[3]; v.resize(3); } for (double x : v) sec = sec * 60 + x; goPos(posAtTime(sec + f / curFps() + 1e-6));
}

static void wheel(float w) {
    static float acc = 0; static double last = 0; static int run = 0, ld = 0; acc += w;
    while (fabsf(acc) >= 1) {
        int d = acc < 0 ? 1 : -1; acc += d; double n = nowSec(); run = (n - last < 0.09 && d == ld) ? run + 1 : 0; last = n; ld = d;
        step(d * (run < 3 ? 1 : min(24, 1 + (int)pow(run - 2, 1.4))));
    }
}
static void zoomBy(float f, ImVec2 at, ImVec2 c) { float z = clamp(zoom * f, .1f, 32.f); if (fabsf(z - 1) < .03f && fabsf(f - 1) > .03f) z = 1; f = z / zoom; pan = {(pan.x + c.x - at.x) * f - c.x + at.x, (pan.y + c.y - at.y) * f - c.y + at.y}; zoom = z; if (z == 1) pan = {}; redraw = 3; }

static int menuLater = 0; static uint32_t lastUid = 0;
static wstring lastPath() { wstring w; if (FILE* f = _wfopen((logDir() + L"\\..\\last.txt").c_str(), L"rb")) { char b[4096]; size_t n = fread(b, 1, sizeof b, f); fclose(f); w = wide(string(b, n)); } return w; }
static void playLast() {
    for (int l = 0; l < 2; l++) for (int i = 0; i < (int)lists[l].size(); i++) if (lists[l][i]->uid == lastUid) { tab = l; activate(l, i, true); return; }
    wstring p = lastPath(); if (!p.empty() && GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) { appOpen({p}); if (cur && !wNotice) setPlaying(true); if (cur) return; }
    menuLater = 1; // 없으면 파일 열기
}
static bool videoHot = false, midZoom = false, openMenu = false;
static void checker(ImDrawList* d, ImVec2 m, ImVec2 n) { d->AddRectFilled(m, n, C(208, 208, 208)); float cs = px(12); for (int y = 0; m.y + y * cs < n.y; y++) for (int x = y & 1; m.x + x * cs < n.x; x += 2) d->AddRectFilled({m.x + x * cs, m.y + y * cs}, {min(n.x, m.x + (x + 1) * cs), min(n.y, m.y + (y + 1) * cs)}, C(154, 154, 154)); }
static void drawToast(ImVec2 a, ImVec2 b) { auto d = ImGui::GetWindowDrawList(); ImVec2 c{(a.x + b.x) / 2, (a.y + b.y) / 2};
    if (toastEnd) { auto t = TS(FR, 15, toastMsg); ImVec2 p{floorf(c.x - t.x / 2) - px(14), b.y - px(52)}; d->AddRectFilled(p, {p.x + t.x + px(28), p.y + px(34)}, IM_COL32(20, 20, 20, 230), px(6)); T(d, FR, 15, {p.x + px(14), p.y + (px(34) - t.y) / 2}, TX, toastMsg); }
}
static void setYuvCell(const ImDrawList*, const ImDrawCmd* cmd) { auto c = (Cell*)cmd->UserCallbackData; host.ctx->UpdateSubresource(yuvCb, 0, nullptr, &c->vals, 0, 0); host.ctx->OMSetBlendState(opaque, nullptr, ~0u); host.ctx->PSSetSamplers(0, 1, &smooth); host.ctx->PSSetShader(yuvPs, nullptr, 0); host.ctx->PSSetConstantBuffers(0, 1, &yuvCb); host.ctx->PSSetShaderResources(1, 1, &c->uv.v); }
static void cellRect(int i, ImVec2 a, ImVec2 b, ImVec2& p, ImVec2& q) { int cols = cellN > 1 ? 2 : 1, rows = cellN > 2 ? 2 : 1; float g = px(2), w = floorf((b.x - a.x - g * (cols - 1)) / cols), h = floorf((b.y - a.y - g * (rows - 1)) / rows); p = {a.x + (i % cols) * (w + g), a.y + (i / cols) * (h + g)}; q = {p.x + w, p.y + h}; }
static void drawCells(ImVec2 a, ImVec2 b) { // 동시재생 화면
    auto o = ImGui::GetMainViewport()->Pos; vidRect = {LONG(a.x - o.x), LONG(a.y - o.y), LONG(b.x - o.x), LONG(b.y - o.y)};
    auto d = ImGui::GetWindowDrawList(); auto m = ImGui::GetIO().MousePos; d->AddRectFilled(a, b, C(0, 0, 0));
    for (int i = 0; i < cellN; i++) {
        auto& c = cells[i]; ImVec2 p, q; cellRect(i, a, b, p, q); d->AddRectFilled(p, q, C(8, 8, 8)); d->PushClipRect(p, q, true);
        if (c.tex.v && c.w) {
            float s = min((q.x - p.x) / c.w, (q.y - p.y) / c.h) * zoom, w = floorf(c.w * s), h = floorf(c.h * s); ImVec2 t{floorf((p.x + q.x - w) / 2 + pan.x), floorf((p.y + q.y - h) / 2 + pan.y)}, u{t.x + w, t.y + h}; if (showAlpha && !c.yuv) checker(d, {max(p.x, t.x), max(p.y, t.y)}, {min(q.x, u.x), min(q.y, u.y)});
            if (c.yuv) d->AddCallback(setYuvCell, &c); else d->AddCallback(showAlpha ? setSmooth : setOpaque, nullptr); d->AddImage(ref(c.tex), t, u); d->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
        }
        if (c.vid && c.vid->failed) Tc(d, FR, 14, p, q, ERR, "재생할 수 없는 동영상입니다");
        if (cfg.osd) { string t = clipText(FR, 14, c.it->name, (q.x - p.x) * .6f), f = comma(c.it->count()) + " / " + comma(c.at + 1); float w = px(34) + TS(FR, 14, t).x + px(14) + TS(FB, 14, f).x + px(12); d->AddRectFilled({p.x + px(8), p.y + px(8)}, {p.x + px(8) + w, p.y + px(34)}, IM_COL32(20, 20, 20, 215), px(3)); ImVec2 n0{p.x + px(14), p.y + px(13)}, n1{n0.x + px(18), n0.y + px(16)}; d->AddRectFilled(n0, n1, BLOCK[i], px(3)); Tc(d, FB, 12, n0, n1, C(0, 0, 0), to_string(i + 1)); T(d, FR, 14, {p.x + px(40), p.y + px(13)}, DM, t); T(d, FB, 14, {p.x + px(54) + TS(FR, 14, t).x, p.y + px(13)}, TX, f); }
        bool snd = multiSel == i; if (snd && cellN > 1) { icon(d, muted ? IC_SPEAKER0 : IC_VOL, {q.x - px(20), p.y + px(21)}, 16, AC); d->AddRect({p.x + 1, p.y + 1}, {q.x - 1, q.y - 1}, AC); } d->PopClipRect();
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(0) && !ImGui::IsMouseDragging(0) && m.x >= p.x && m.x < q.x && m.y >= p.y && m.y < q.y && multiSel != i && ImGui::GetMouseDragDelta(0, 0).x == 0) { multiSel = i; if (playing) syncPlay(); } // 누른 화면의 소리를 들음
    }
    if (loop) { string t = ra >= 0 ? fmt("구간 반복 %s – %s", comma(ra + 1).c_str(), comma(rb + 1).c_str()) : "전체 반복"; auto z = TS(FR, 14, t); ImVec2 p{b.x - z.x - px(26), b.y - px(34)}; d->AddRectFilled(p, {p.x + z.x + px(18), p.y + px(26)}, IM_COL32(20, 20, 20, 215), px(3)); T(d, FR, 14, {p.x + px(9), p.y + px(5)}, YE, t); }
}
static void drawVideo(ImVec2 a, ImVec2 b) {
    auto d = ImGui::GetWindowDrawList(); auto& io = ImGui::GetIO(); d->AddRectFilled(a, b, C(0, 0, 0)); ImVec2 c{(a.x + b.x) / 2, (a.y + b.y) / 2};
    ImGui::SetCursorScreenPos(a); ImGui::SetNextItemAllowOverlap(); ImGui::InvisibleButton("video", {b.x - a.x, b.y - a.y}, ImGuiButtonFlags_MouseButtonLeft); videoHot = ImGui::IsItemHovered() && zoom <= 1;
    if (ImGui::IsItemHovered()) {
        if (io.MouseWheel) { if (io.KeyCtrl) zoomBy(powf(1.2f, io.MouseWheel), io.MousePos, c); else wheel(io.MouseWheel); }
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) openMenu = true;
        if (ImGui::IsMouseDoubleClicked(0)) { if (media()) host.setFullscreen(!host.fullscreen); else if (tab == 1 && !lists[1].empty()) multiStart(true); else playLast(); } // 영상이 없을 때는 바로 전 파일을 재생
    }
    if (midZoom) { // Ctrl+휠 버튼: 위아래로 끌면 확대·축소, 그냥 누르면 화면 맞춤 ↔ 실제 크기
        static bool moved = false; static ImVec2 at; if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) { moved = false; at = io.MousePos; }
        if (fabsf(io.MousePos.y - at.y) > px(4)) moved = true; if (moved && io.MouseDelta.y) zoomBy(powf(1.008f, -io.MouseDelta.y), at, c);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) { midZoom = false; if (!moved && shownW) { float fit = min((b.x - a.x) / shownW, (b.y - a.y) / shownH); if (fabsf(zoom - 1) > .01f) { zoom = 1; pan = {}; } else zoomBy(fit < .95f ? 1 / fit : 2, at, c); } }
        redraw = max(redraw, 2);
    }
    if (ImGui::IsItemActive() && zoom > 1) { pan.x += io.MouseDelta.x; pan.y += io.MouseDelta.y; }
    if (multiOn) { drawCells(a, b); drawToast(a, b); return; }
    if (!cur) {
        photo(d, ref(logoGray), {c.x - px(44), c.y - px(100)}, {c.x + px(44), c.y - px(12)}, {0, 0}, {1, 1}, IM_COL32(255, 255, 255, 130)); Tc(d, FB, 18, {a.x, c.y}, {b.x, c.y + px(30)}, TX, "폴더나 동영상을 여기에 끌어다 놓으세요"); Tc(d, FR, 14, {a.x, c.y + px(28)}, {b.x, c.y + px(52)}, DM, "여러 개를 한 화면에서 보려면 동시재생목록에 놓으세요");
        ImVec2 bs{px(120), px(32)}; if (textBtn("e1", "폴더 열기", {c.x - bs.x - px(4), c.y + px(66)}, bs, AC, ON)) { auto v = pick(true); if (!v.empty()) appOpen(v); } if (textBtn("e2", "파일 열기", {c.x + px(4), c.y + px(66)}, bs, P2, TX)) { auto v = pick(false); if (!v.empty()) appOpen(v); }
        return;
    }
    if (frameTex.v && shownKey && shownW) {
        float W = b.x - a.x, H = b.y - a.y, s = min(W / shownW, H / shownH) * zoom, w = floorf(shownW * s), h = floorf(shownH * s);
        pan.x = clamp(pan.x, -max(0.f, (w - W) / 2), max(0.f, (w - W) / 2)); pan.y = clamp(pan.y, -max(0.f, (h - H) / 2), max(0.f, (h - H) / 2));
        ImVec2 p{floorf(c.x - w / 2 + pan.x), floorf(c.y - h / 2 + pan.y)}, q{p.x + w, p.y + h}; d->PushClipRect(a, b, true);
        if (showAlpha) {
            ImVec2 m{max(a.x, p.x), max(a.y, p.y)}, n{min(b.x, q.x), min(b.y, q.y)}; d->AddRectFilled(m, n, C(208, 208, 208)); float cs = px(12);
            for (int y = 0; m.y + y * cs < n.y; y++) for (int x = y & 1; m.x + x * cs < n.x; x += 2) d->AddRectFilled({m.x + x * cs, m.y + y * cs}, {min(n.x, m.x + (x + 1) * cs), min(n.y, m.y + (y + 1) * cs)}, C(154, 154, 154));
        }
        d->AddCallback(shownYuv ? setYuv : showAlpha ? setSmooth : setOpaque, nullptr); d->AddImage(ref(frameTex), p, q); d->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr); d->PopClipRect();
    }
    if (cfg.osd && cur->count()) {
        struct Ln { string s; ImU32 c; float sz; }; vector<Ln> l; l.push_back({comma(total()) + " / " + comma(globalPos() + 1), TX, 26}); if (zoom != 1) l.push_back({fmt("확대 %d%%", int(zoom * 100 + .5f)), DM, 14}); if (loop) l.push_back({ra >= 0 ? fmt("구간 반복 %s – %s", comma(ra + 1).c_str(), comma(rb + 1).c_str()) : "전체 반복", YE, 14});
        float w = 0, h = px(12); auto of = [](float z) { return z > 20 ? FB : FN; }; for (auto& x : l) { w = max(w, TS(of(x.sz), x.sz, x.s).x); h += px(x.sz + 6); } ImVec2 p{a.x + px(10), a.y + px(10)}; d->AddRectFilled(p, {p.x + w + px(24), p.y + h}, IM_COL32(20, 20, 20, 215), px(3)); float y = p.y + px(6); for (auto& x : l) { T(d, of(x.sz), x.sz, {p.x + px(12), y}, x.c, x.s); y += px(x.sz + 6); }
    }
    drawToast(a, b);
}
// 구간 시작·끝 프레임 표시
static void rangeMark(ImDrawList* d, int pos, ImVec2 p, ImVec2 q) {
    if (!loop || ra < 0 || pos < ra || pos > rb) return; d->AddRectFilled({p.x, p.y}, {q.x, p.y + px(3)}, YE); if (pos != ra && pos != rb) return;
    d->AddRect(p, q, YE, 0, px(2)); bool one = ra == rb; string t = one ? "시작·끝" : pos == ra ? "시작" : "끝"; auto ts = TS(FB, 12, t); float w = ts.x + px(8), x = pos == ra ? p.x : q.x - w; d->AddRectFilled({x, p.y}, {x + w, p.y + px(17)}, YE); T(d, FB, 12, {x + px(4), p.y + px(1)}, C(0, 0, 0), t);
    if (!one) { float bx = pos == ra ? p.x : q.x - px(4); d->AddRectFilled({bx, p.y}, {bx + px(4), q.y}, YE); }
}
static void drawGrid(ImVec2 a, ImVec2 b) {
    ImGui::SetCursorScreenPos(a); ImGui::PushStyleColor(ImGuiCol_ChildBg, BG); ImGui::BeginChild("grid", {b.x - a.x, b.y - a.y}); ImGui::PopStyleColor();
    auto d = ImGui::GetWindowDrawList(); float W = ImGui::GetContentRegionAvail().x - px(8); int cols = max(3, int(W / px(132))); float cw = floorf(W / cols), ih = floorf((cw - px(8)) * 9 / 16), ch = ih + px(26);
    struct Cell { int pos; string lab; const char* bad; }; vector<Cell> cells; int p = 0; // 확인 전에는 누락·오류 칸도 표시
    for (auto it : tl) {
        if (it->video) { for (int i = 0; i < it->count(); i += max(1, it->count() / 60)) cells.push_back({p + i, fmt("%05d", i + 1), nullptr}); p += it->count(); continue; }
        size_t m = 0, q = 0; vector<int> miss = it->acked ? vector<int>() : it->miss;
        for (auto& f : it->fr) { while (m < miss.size() && miss[m] < f.num) cells.push_back({-1, fmt("%05d", miss[m++]), "누락"}); if (f.bad) { if (!it->acked) cells.push_back({-1, fmt("%05d", f.num), "오류"}); } else cells.push_back({p + (int)q++, fmt("%05d", f.num), nullptr}); }
        p += it->count();
    }
    int rows = ((int)cells.size() + cols - 1) / cols, ga = INT_MAX, gb = -1, g = globalPos(); ImGuiListClipper cl; cl.Begin(rows, ch);
    while (cl.Step()) for (int r = cl.DisplayStart; r < cl.DisplayEnd; r++) {
        ImVec2 o = ImGui::GetCursorScreenPos();
        for (int x = 0; x < cols && r * cols + x < (int)cells.size(); x++) {
            auto& c = cells[r * cols + x]; ImVec2 q{o.x + px(6) + x * cw, o.y + px(4)}; ImGui::SetCursorScreenPos(q); ImGui::PushID(r * cols + x); bool hit = ImGui::InvisibleButton("c", {cw - px(4), ch - px(4)}); bool dbl = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0); ImGui::PopID();
            bool on = c.pos == g; d->AddRectFilled(q, {q.x + cw - px(4), q.y + ch - px(4)}, on ? AC : PN, px(2)); ImVec2 i0{q.x + px(2), q.y + px(2)}, i1{q.x + cw - px(6), q.y + ih};
            if (c.bad) { ImU32 col = c.bad == string("누락") ? WARN : ERR; d->AddRect(i0, i1, col); Tc(d, FR, 14, i0, i1, col, c.bad); }
            else { Item* it; int kk; if (locate(c.pos, it, kk)) if (auto t = thumbOf(it->key(kk))) photo(d, ref(*t), i0, i1); ga = min(ga, c.pos); gb = max(gb, c.pos); if (hit) { if (playing) setPlaying(false); goPos(c.pos); } if (dbl) { grid = false; goPos(c.pos); setPlaying(true); } }
            Tc(d, FN, 13, {q.x, i1.y}, {q.x + cw - px(4), q.y + ch - px(4)}, on ? ON : DM, c.lab); if (c.pos >= 0) rangeMark(d, c.pos, q, {q.x + cw - px(4), q.y + ch - px(4)});
        }
        ImGui::SetCursorScreenPos(o); ImGui::Dummy({W, ch});
    }
    if (gb >= 0 && (ga != gridA || gb != gridB)) { gridA = ga; gridB = min(gb, ga + 200); wantsDirty = true; }
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) openMenu = true;
    ImGui::EndChild();
}
static void drawStrip(ImVec2 a, ImVec2 b) {
    auto d = ImGui::GetWindowDrawList(); d->AddRectFilled(a, b, BG); if (!cur) return; int n = max(11, int((b.x - a.x) / px(90)) | 1), g = globalPos(), b0 = stripBase(n); float w = floorf((b.x - a.x - px(8) - px(2) * (n - 1)) / n);
    float x0 = floorf((a.x + b.x - (w * n + px(2) * (n - 1))) / 2);
    for (int i = 0; i < n && b0 + i < total(); i++) {
        Item* it; int kk; if (!locate(b0 + i, it, kk)) continue; ImVec2 p{x0 + i * (w + px(2)), a.y + px(2)}, q{p.x + w, b.y - px(2)}; ImGui::SetCursorScreenPos(p); ImGui::PushID(i + 900); if (ImGui::InvisibleButton("t", {w, q.y - p.y})) { if (playing) setPlaying(false); goPos(b0 + i); } if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel) wheel(ImGui::GetIO().MouseWheel); ImGui::PopID();
        bool on = b0 + i == g; if (on) d->AddRectFilled(p, q, AC, px(2)); ImVec2 i0{p.x + px(2), p.y + px(2)}, i1{q.x - px(2), q.y - px(15)};
        if (auto t = thumbOf(it->key(kk))) { float s = max((i1.x - i0.x) / t->w, (i1.y - i0.y) / t->h), uw = (i1.x - i0.x) / (t->w * s), uh = (i1.y - i0.y) / (t->h * s); photo(d, ref(*t), i0, i1, {(1 - uw) / 2, (1 - uh) / 2}, {(1 + uw) / 2, (1 + uh) / 2}); } else d->AddRectFilled(i0, i1, P2);
        Tc(d, FN, 12, {p.x, i1.y}, {q.x, q.y}, on ? ON : DM, fmt("%05d", it->numAt(kk))); rangeMark(d, b0 + i, p, q);
    }
}
static void drawSeek(ImVec2 a, ImVec2 b) {
    auto d = ImGui::GetWindowDrawList(); float x0 = a.x + px(8), x1 = b.x - px(8), y = floorf((a.y + b.y) / 2); int n = total(); auto X = [&](double p) { return x0 + (x1 - x0) * float(n > 1 ? p / (n - 1) : 0); };
    ImGui::SetCursorScreenPos(a); ImGui::InvisibleButton("seek", {b.x - a.x, b.y - a.y}); bool act = ImGui::IsItemActive(), h = ImGui::IsItemHovered(); if (h && ImGui::GetIO().MouseWheel) wheel(ImGui::GetIO().MouseWheel);
    static bool resume = false; static int grip = 0; float mx = ImGui::GetIO().MousePos.x; int near_ = 0; if (loop && ra >= 0 && media()) { if (fabsf(mx - X(rb)) < px(6)) near_ = 2; else if (fabsf(mx - X(ra)) < px(6)) near_ = 1; } if (h && near_ && !act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActivated()) { grip = near_; if (!grip) { resume = playing; setPlaying(false); } } if (!act) grip = 0;
    if (act && grip && n > 1) { int p = clamp((int)llround((mx - x0) / (x1 - x0) * (n - 1)), 0, n - 1); if (grip == 1) ra = min(p, rb); else rb = max(p, ra); ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW); redraw = max(redraw, 1); }
    else if (act && n > 1) { scrubbing = true; int p = (int)llround((ImGui::GetIO().MousePos.x - x0) / (x1 - x0) * (n - 1)); p = clamp(p, 0, n - 1); if (p != globalPos()) goPos(p); } else if (scrubbing) { scrubbing = false; wantsDirty = true; redraw = 3; if (resume) setPlaying(true); }
    float t = px(h || act ? 3 : 2); d->AddRectFilled({x0, y - t}, {x1, y + t}, LN); if (!media() || n < 1) return; int g = globalPos();
    d->AddRectFilled({x0, y - t}, {X(g), y + t}, AC); if (loop && ra >= 0) { d->AddRectFilled({X(ra), y - px(6)}, {X(rb), y + px(6)}, IM_COL32(236, 229, 28, 76)); d->AddRectFilled({X(ra) - px(2), y - px(6)}, {X(ra) + px(1), y + px(6)}, YE); d->AddRectFilled({X(rb) - px(1), y - px(6)}, {X(rb) + px(2), y + px(6)}, YE); }
    if (tl.size() > 1) { int p = 0; for (size_t i = 0; i + 1 < tl.size(); i++) { p += tl[i]->count(); d->AddRectFilled({X(p), y - px(5)}, {X(p) + px(1), y + px(5)}, TX); } }
    d->AddCircleFilled({X(g), y}, px(6), C(255, 255, 255)); if (h && n > 1 && !act) { int p = clamp((int)llround((ImGui::GetIO().MousePos.x - x0) / (x1 - x0) * (n - 1)), 0, n - 1); ImGui::SetTooltip("%s  %s", comma(p + 1).c_str(), tc(timeAt(p), curFps()).c_str()); }
}
static bool field(const char* id, string& text, ImVec2 p, float w, const char* tip) { // 프레임·시간 입력칸
    static char buf[2][32]; static int editing = -1; int i = id[2] == 'f' ? 0 : 1; if (editing != i) snprintf(buf[i], 32, "%s", text.c_str());
    ImGui::SetCursorScreenPos(p); ImGui::SetNextItemWidth(w); ImGui::PushFont(FN, winFont ? 15 : 16.5f); ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(6), px(3)}); ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1); ImGui::PushStyleColor(ImGuiCol_FrameBg, BG);
    bool r = ImGui::InputText(id, buf[i], 32, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll); if (ImGui::IsItemActive()) { editing = i; redraw = max(redraw, 1); } else if (editing == i) editing = -1; if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    ImGui::PopStyleColor(); ImGui::PopStyleVar(2); ImGui::PopFont(); if (r) text = buf[i]; return r;
}
static void closeMedia();
static void togglePlay() { // 멈춘 뒤 다시 누르면 마지막에 보던 항목부터
    if (media()) { setPlaying(!playing); return; } if (tab == 1) { if (!lists[1].empty()) multiStart(true); return; } int li = tab, idx = sel >= 0 ? sel : 0; if (sel < 0) for (int l = 0; l < 2; l++) for (int i = 0; i < (int)lists[l].size(); i++) if (lists[l][i]->uid == lastUid) { li = l; idx = i; }
    if (idx < (int)lists[li].size()) activate(li, idx, true); else playLast();
}
static void cycleStrip() { cfg.strip = (cfg.strip + 1) % 3; const char* n[]{"프레임 보기 끔", "프레임 보기 켬", "프레임 항상 보기 (전체 화면 포함)"}; toast(n[cfg.strip], 1.5); wantsDirty = true; saveCfg(); redraw = 3; }
// 프레임 보기 단추: 꺼짐(회색 테두리) → 켜짐(라임 테두리) → 항상(라임으로 채움 + 전체 화면 모서리)
static void stripBtn(ImVec2 p, float B) {
    auto d = ImGui::GetWindowDrawList(); ImGui::SetCursorScreenPos(p); bool hit = ImGui::InvisibleButton("strip", {B, B}), h = ImGui::IsItemHovered(); if (h) { d->AddRectFilled(p, {p.x + B, p.y + B}, HV, px(4)); const char* n[]{"프레임 보기: 꺼짐", "프레임 보기: 켜짐", "프레임 보기: 항상 켜짐 (전체 화면 포함)"}; ImGui::SetTooltip("%s\n누를 때마다 켜짐 → 항상 켜짐 → 꺼짐 (T)", n[cfg.strip]); }
    ImU32 c = cfg.strip ? AC : C(150, 150, 150); ImVec2 m{floorf(p.x + B / 2), floorf(p.y + B / 2)}; float w = px(4), g = px(2), hh = px(cfg.strip == 2 ? 3 : 4); for (int i = -1; i <= 1; i++) { float x = m.x + i * (w + g) - floorf(w / 2); if (cfg.strip == 2 || (cfg.strip == 1 && i == 0)) d->AddRectFilled({x, m.y - hh}, {x + w, m.y + hh}, c); else d->AddRect({x, m.y - hh}, {x + w, m.y + hh}, c); }
    if (cfg.strip == 0) d->AddLine({m.x - px(8), m.y + px(7)}, {m.x + px(8), m.y - px(7)}, c, px(1.5f));
    if (cfg.strip == 2) for (int sx : {-1, 1}) for (int sy : {-1, 1}) { ImVec2 k{m.x + sx * px(10), m.y + sy * px(8)}; d->AddLine(k, {k.x - sx * px(4), k.y}, c, px(1.5f)); d->AddLine(k, {k.x, k.y - sy * px(4)}, c, px(1.5f)); }
    if (hit) cycleStrip();
}
static void drawControls(ImVec2 a, ImVec2 b) {
    auto d = ImGui::GetWindowDrawList(); d->AddRectFilled(a, b, PN); float B = px(28), y = floorf(a.y + (b.y - a.y - B) / 2 - px(2)), x = a.x + px(10); auto ib = [&](const char* id, int ic, ImU32 c, const char* tip, float sz = 17) { bool r = iconBtn(id, ic, {x, y}, {B, B}, c, tip, sz); x += B + px(2); return r; };
    if (iconBtn("play", playing ? IC_PAUSE : IC_PLAY, {x, y}, {px(40), B}, ON, "재생 / 일시정지 (스페이스바)", 17, AC)) togglePlay(); x += px(44);
    { ImVec2 p{x, y}; ImGui::SetCursorScreenPos(p); bool hit = ImGui::InvisibleButton("stop", {B, B}), h = ImGui::IsItemHovered(); if (h) { d->AddRectFilled(p, {p.x + B, p.y + B}, HV, px(4)); ImGui::SetTooltip("멈춤 (S): 영상을 끄고 처음 화면으로. 재생목록은 그대로 있습니다."); } d->AddRectFilled({p.x + px(8), p.y + px(8)}, {p.x + px(20), p.y + px(20)}, media() ? TX : C(110, 110, 110), px(1)); if (hit && media()) closeMedia(); x += B + px(4); }
    if (ib("first", IC_FIRST, TX, "처음으로 (Home)")) { setPlaying(false); goPos(0); } if (ib("prev", IC_PREV, TX, "이전 프레임 (←)")) step(-1); if (ib("next", IC_NEXT, TX, "다음 프레임 (→)")) step(1); if (ib("last", IC_LAST, TX, "끝으로 (End)")) { setPlaying(false); goPos(total() - 1); }
    { ImVec2 lp{x, y}; bool rg = loop && ra >= 0; if (ib("loop", IC_LOOP, rg ? YE : loop ? AC : TX, rg ? "구간 반복 중 · 한 번 더 누르면 전체 반복" : loop ? "전체 반복 중 · 한 번 더 누르면 끔" : "반복 재생: 한 번 누르면 구간 반복, 한 번 더 누르면 전체 반복") && media()) {
        static int sa = -1, sb = -1; if (!loop) { loop = true; if (sb >= 0 && sb < total()) { ra = sa; rb = sb; } else { ra = 0; rb = max(0, total() - 1); } sa = sb = -1; toast("구간 반복: 노란 손잡이를 끌거나 I·O 키로 구간을 정하세요.", 3); } else if (ra >= 0) { sa = ra; sb = rb; resetRange(); toast("전체 반복", 1.5); } else { loop = false; toast("반복 끔", 1.5); } redraw = 3; }
      if (loop) { string t = rg ? "A-B" : "∞"; auto z = TS(FB, 9, rg ? "AB" : "All"); (void)t; T(d, FB, 9, {lp.x + B - z.x - px(1), lp.y + B - px(9)}, rg ? YE : AC, rg ? "AB" : "All"); } }
    if (textBtn("in", "I", {x, y + px(2)}, {px(24), px(24)}, P2, YE, "구간 시작 (I)")) setIn(); x += px(26); if (textBtn("out", "O", {x, y + px(2)}, {px(24), px(24)}, P2, YE, "구간 끝 (O) · 구간 지우기 (Backspace)")) setOut(); x += px(34);
    string f = frameLabel(); if (field("##f", f, {x, y + px(2)}, px(66), "프레임 번호를 넣고 Enter")) jumpFrame(atoi(f.c_str())); x += px(70); string last = fmt("/ %05d", lastLabel()); T(d, FN, 15, {x, y + px(6)}, DM, last); x += TS(FN, 15, last).x + px(10);
    string t = media() ? tc(timeAt(globalPos()), curFps()) : "00:00:00:00"; bool room = x + px(106) < b.x - px(350); if (room && field("##t", t, {x, y + px(2)}, px(100), "시:분:초:프레임을 넣고 Enter")) jumpTime(t.c_str()); float left = room ? x + px(106) : x;
    // 오른쪽
    x = b.x - px(8) - B; if (iconBtn("full", IC_FULL, {x, y}, {B, B}, TX, "전체 화면 (휠 버튼, F, 더블클릭)")) host.setFullscreen(!host.fullscreen);
    x -= px(64); { ImVec2 p{x, y + B / 2 - px(2)}; ImGui::SetCursorScreenPos({x, y}); ImGui::InvisibleButton("vol", {px(56), B}); if (ImGui::IsItemActive()) { cfg.volume = clamp((ImGui::GetIO().MousePos.x - x) / px(56) * 100, 0.f, 100.f); muted = false; audio.volume = cfg.volume / 100; } if (ImGui::IsItemHovered()) { ImGui::SetTooltip("음량 %d (↑↓)", (int)cfg.volume); if (float w = ImGui::GetIO().MouseWheel) { cfg.volume = clamp(cfg.volume + w * 5, 0.f, 100.f); audio.volume = cfg.volume / 100; } } d->AddRectFilled(p, {p.x + px(56), p.y + px(4)}, LN); d->AddRectFilled(p, {p.x + px(56) * cfg.volume / 100, p.y + px(4)}, muted ? DM : AC); }
    x -= B + px(4); if (iconBtn("mute", muted ? IC_SPEAKER0 : IC_VOL, {x, y}, {B, B}, TX, "음소거 (M)")) { muted = !muted; audio.volume = muted ? 0 : cfg.volume / 100; }
    auto zc = [&](float z) { auto v = ImGui::GetMainViewport(); ImVec2 c{v->Pos.x, v->Pos.y}; zoomBy(z, c, c); }; x -= B; if (iconBtn("zin", IC_ZIN, {x, y}, {B, B}, TX, "확대 (Ctrl+휠, Ctrl+휠 버튼 끌기)")) zc(1.25f); x -= B; if (iconBtn("zout", IC_ZOUT, {x, y}, {B, B}, TX, "축소 (Ctrl+휠)")) zc(0.8f);
    x -= B; stripBtn({x, y}, B);
    x -= B; if (iconBtn("alpha", IC_ALPHA, {x, y}, {B, B}, showAlpha ? AC : TX, "투명한 곳을 체크무늬로 보기 (A)", 15)) { showAlpha = !showAlpha; if (showAlpha && cur && !shownAlpha) toast("이 이미지에는 투명한 곳이 없습니다."); }
    bool narrow = x - px(168) < left; float sw = px(narrow ? 28 : 96), iw = px(narrow ? 28 : 58); // 창이 좁으면 아이콘만
    if (!multiOn && tab == 0) {
    x -= sw + px(6); if (textBtn("simb", narrow ? "" : "유사성 검사", {x, y + px(1)}, {sw, px(26)}, P2, TX, "유사성 검사: 앞뒤 프레임 비교", IC_WAVE, AC, 13)) wSim = !wSim;
    x -= iw + px(4); if (textBtn("ins", narrow ? "" : "검수", {x, y + px(1)}, {iw, px(26)}, P2, TX, "검수: 누락·오류 이미지 찾기", IC_SEARCH, 0, 13)) { if (wInspect) wInspect = false; else { wInspect = true; if (cur && !scan.running()) startScan(true); } } }
}
static void drawSide(ImVec2 a, ImVec2 b) {
    auto d = ImGui::GetWindowDrawList(); d->AddRectFilled(a, b, PN); d->AddRectFilled(a, {a.x + px(1), b.y}, LN); a.x += px(1); float W = b.x - a.x, y = a.y, th = px(32);
    const char* names[]{"재생목록", "동시재생목록"}; float tw = floorf((W - px(30)) / 2); d->AddRectFilled({a.x, y}, {b.x, y + th}, BG);
    for (int i = 0; i < 2; i++) { ImVec2 p{a.x + i * tw, y}, q{p.x + tw, y + th}; ImGui::SetCursorScreenPos(p); if (ImGui::InvisibleButton(names[i], {tw, th})) { tab = i; sel = -1; } if (tab == i) { d->AddRectFilled(p, q, PN); d->AddRectFilled({p.x, q.y - px(2)}, q, AC); } Tc(d, FB, 14, p, q, tab == i ? AC : DM, names[i]); }
    if (iconBtn("grid", IC_GRID, {b.x - px(29), y + px(2)}, {px(28), px(28)}, grid ? AC : TX, "썸네일로 펼쳐 보기", 15) && cur) { grid = !grid; wantsDirty = true; } y += th;
    auto& L = lists[tab]; // 이 함수 안의 L 은 목록
    float botH = px(52), rowH = px(26), chainH = tab == 0 && cfg.chain ? px(56) : px(30), listEnd = b.y - botH - chainH;
    ImGui::SetCursorScreenPos({a.x, y + px(3)}); ImGui::BeginChild("list", {W, listEnd - y - px(3)}); auto ld = ImGui::GetWindowDrawList(); int kill = -1; static int dragging = -1;
    for (int i = 0; i < (int)L.size(); i++) {
        auto it = L[i].get(); ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + W, p.y + rowH}; ImGui::PushID(it->uid); ImGui::SetNextItemAllowOverlap(); ImGui::InvisibleButton("row", {W, rowH}); bool h = ImGui::IsItemHovered(), on = it == cur || (multiOn && tab == 1);
        if (h && ImGui::IsMouseDoubleClicked(0)) activate(tab, i, true); else if (ImGui::IsItemClicked()) sel = i;
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) { dragging = it->uid; int to = clamp(i + (int)floorf((ImGui::GetIO().MousePos.y - p.y) / rowH), 0, (int)L.size() - 1); if (to != i) { int st = to > i ? i + 1 : i - 1; swap(L[i], L[st]); if (tab == 1) { if (multiOn) { int keep = multiPos; multiStart(false); goPos(keep); } } else if (curList == tab) { resetRange(); rebuildTl(); } sel = st; } } else if (dragging == (int)it->uid && !ImGui::IsMouseDown(0)) dragging = -1;
        ld->AddRectFilled(p, q, on ? SELC : sel == i || h ? C(42, 42, 42) : 0); float x = p.x + px(8), cy = p.y + rowH / 2; icon(ld, IC_DRAG, {x + px(5), cy}, 13, DM); x += px(16);
        bool num = tab == 1 || cfg.chain; ImVec2 c0{x, cy - px(8)}, c1{x + px(18), cy + px(8)}; ld->AddRectFilled(c0, c1, num ? BLOCK[i % 6] : P2, px(3)); Tc(ld, FB, 12, c0, c1, num ? C(0, 0, 0) : TX, to_string(i + 1)); x += px(25);
        string dur = shortTc(it->count() / it->fps, it->fps), cnt = comma(it->count()) + "f"; float rx = q.x - px(26) - TS(FN, 13, dur).x; T(ld, FN, 13, {rx, p.y + px(6)}, on ? AC : TX, dur); rx -= TS(FN, 12, cnt).x + px(8); T(ld, FN, 12, {rx, p.y + px(7)}, DM, cnt); float tx = rx;
        if (!it->miss.empty() || it->bads()) { tx -= px(18); if (!it->acked) icon(ld, IC_WARN, {tx + px(7), cy}, 14, WARN); }
        T(ld, on ? FB : FR, 14, {x, p.y + px(5)}, on ? AC : TX, clipText(on ? FB : FR, 14, it->name, tx - x - px(6))); if (h) ImGui::SetTooltip("%s", u8(it->path).c_str());
        if (iconBtn("x", IC_X, {q.x - px(22), cy - px(9)}, {px(18), px(18)}, DM, "목록에서 빼기", 12)) kill = i; ImGui::SetCursorScreenPos({p.x, q.y}); ImGui::Dummy({0, 0}); ImGui::SetCursorScreenPos({p.x, q.y}); ImGui::PopID();
    }
    if (L.empty()) { ImVec2 p = ImGui::GetCursorScreenPos(); Tc(ld, FR, 14, {p.x, p.y + px(16)}, {p.x + W, p.y + px(40)}, DM, tab ? "폴더나 동영상을 4개까지 끌어다 놓으세요" : "폴더나 동영상을 끌어다 놓으세요"); }
    if (cur && cfg.live && nowSec() - cur->grew < 30 && curList == tab) { ImVec2 p = ImGui::GetCursorScreenPos(); ld->AddCircleFilled({p.x + px(14), p.y + px(13)}, px(4), YE); T(ld, FR, 13, {p.x + px(24), p.y + px(5)}, DM, "렌더 중 · 새 프레임 자동 추가"); }
    ImGui::Dummy({0, 0}); ImGui::EndChild(); if (kill >= 0) removeItem(tab, kill);
    y = listEnd; if (tab == 0 && cfg.chain) { int n = 0; for (auto& i : L) n += max(1, i->count()); float x = a.x + px(6), bw = W - px(12); for (size_t i = 0; i < L.size(); i++) { float w = bw * max(1, L[i]->count()) / max(1, n); ImVec2 p{x, y}, q{x + w - px(1), y + px(20)}; ImGui::SetCursorScreenPos(p); ImGui::PushID((int)i + 5000); if (w > 2 && ImGui::InvisibleButton("bl", {max(1.f, w - px(1)), px(20)})) activate(0, (int)i, playing); ImGui::PopID(); d->AddRectFilled(p, q, BLOCK[i % 6]); if (L[i].get() == cur) d->AddRect(p, q, C(255, 255, 255), 0, px(2)); Tc(d, FB, 12, p, q, C(0, 0, 0), to_string(i + 1)); x += w; } y += px(26); }
    d->AddRectFilled({a.x, y}, {b.x, y + px(1)}, LN); ImGui::SetCursorScreenPos({a.x + px(8), y + px(5)});
    if (tab == 1) T(d, FR, 13, {a.x + px(8), y + px(7)}, DM, fmt("%d / 4", (int)L.size()));
    if (tab == 0) { T(d, FR, 13, {a.x + px(8), y + px(7)}, TX, "연속 재생"); ImVec2 p{a.x + px(70), y + px(7)}; ImGui::SetCursorScreenPos(p); if (ImGui::InvisibleButton("chain", {px(30), px(16)})) { cfg.chain = !cfg.chain; resetRange(); rebuildTl(); saveCfg(); } d->AddRectFilled(p, {p.x + px(28), p.y + px(16)}, cfg.chain ? AC : LN, px(8)); d->AddCircleFilled({p.x + px(cfg.chain ? 20 : 8), p.y + px(8)}, px(6), C(255, 255, 255)); }
    ImGui::SetCursorScreenPos({b.x - px(134), y + px(3)}); ImGui::SetNextItemWidth(px(128)); ImGui::PushFont(FR, 13); ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(8), px(3)}); if (ImGui::Combo("##mode", &cfg.mode, "목록 순서대로\0전체 반복\0현재 항목 반복\0")) saveCfg(); ImGui::PopStyleVar(); ImGui::PopFont();
    y = b.y - botH; d->AddRectFilled({a.x, y}, {b.x, y + px(1)}, LN); float x = a.x + px(6), bh = px(26), by = y + px(12); if (textBtn("add", "추가", {x, by}, {px(58), bh}, P2, TX, nullptr, IC_PLUS, 0, 13)) ImGui::OpenPopup("addp"); x += px(62);
    if (tab == 1) { if (textBtn("go4", multiOn ? "멈춤" : "동시재생", {x, by}, {px(74), bh}, multiOn ? P2 : AC, multiOn ? TX : L.empty() ? C(90, 100, 40) : ON, "목록을 한 화면에서 같이 재생", -1, 0, 13) && !L.empty()) { if (multiOn) multiStop(); else multiStart(true); } x += px(78); }
    if (textBtn("del", "삭제", {x, by}, {px(58), bh}, P2, sel >= 0 ? TX : DM, "고른 항목을 목록에서 빼기 (파일은 지우지 않음)", IC_TRASH, 0, 13) && sel >= 0 && sel < (int)L.size()) removeItem(tab, sel);
    int nf = 0; double ns = 0; for (auto& i : L) { nf += i->count(); ns += i->count() / i->fps; } string info = comma(nf) + "f · " + shortTc(ns, cfg.fps).substr(0, 5); auto ts = TS(FN, 13, info); T(d, FN, 13, {b.x - px(8) - ts.x, by + (bh - ts.y) / 2}, DM, info);
    if (ImGui::BeginPopup("addp")) { if (ImGui::MenuItem("폴더 추가 (이미지 시퀀스)")) { auto v = pick(true); if (!v.empty()) appOpen(v); } if (ImGui::MenuItem("파일 추가 (동영상·이미지)")) { auto v = pick(false); if (!v.empty()) appOpen(v); } ImGui::EndPopup(); }
}
static void drawTitle(ImVec2 a, ImVec2 b) {
    auto d = ImGui::GetWindowDrawList(); d->AddRectFilled(a, b, PN); d->AddRectFilled({a.x, b.y - px(1)}, b, LN); photo(d, ref(logoTex), {a.x + px(10), a.y + px(9)}, {a.x + px(25), a.y + px(24)}); T(d, FT, 17, {a.x + px(29), a.y + px(6)}, TX, "SID Player"); float tx = a.x + px(34) + TS(FT, 17, "SID Player").x; T(d, FT, 11, {tx, a.y + px(12)}, C(98, 98, 98), "v" APP_VERSION); tx += TS(FT, 11, "v" APP_VERSION).x + px(14);
    float x = b.x, w = px(40), h = b.y - a.y - px(1); auto btn = [&](const char* id, int ic, const char* tip, float s) { x -= w; return iconBtn(id, ic, {x, a.y}, {w, h}, TX, tip, s); };
    if (btn("close", IC_X, nullptr, 15)) PostMessageW(host.hwnd, WM_CLOSE, 0, 0); bool z = IsZoomed(host.hwnd); if (btn("max", z ? IC_RESTORE : IC_MAX, nullptr, 13)) ShowWindow(host.hwnd, z ? SW_RESTORE : SW_MAXIMIZE); if (btn("min", IC_MIN, nullptr, 15)) ShowWindow(host.hwnd, SW_MINIMIZE);
    d->AddRectFilled({x - px(4), a.y + px(9)}, {x - px(3), a.y + px(23)}, LN); x -= px(8); w = px(28); if (btn("gear", IC_GEAR, "설정", 14)) wSettings = !wSettings; if (updater.state == Updater::Available) d->AddCircleFilled({x + w - px(6), a.y + px(9)}, px(3), YE); if (btn("open", IC_FOLDER, "폴더 열기", 14)) { auto v = pick(true); if (!v.empty()) appOpen(v); }
    host.captionRight = x - a.x; string s; if (cur && cur->count()) { int i = 0; for (auto& q : lists[curList]) { i++; if (q.get() == cur) break; } s = fmt("[%d/%d] ", i, (int)lists[curList].size()) + cur->name; if (!cur->video) s += " · " + u8(cur->fr[cur->play[k]].file); }
    if (multiOn) s = fmt("동시재생 %d개", cellN);
    if (ecoNow) s += "   렌더 감지 · 절전 중"; T(d, FN, 14, {tx, a.y + px(8)}, DM, clipText(FN, 14, s, host.captionRight - (tx - a.x) - px(10)));
}

// ---------------------------------------------------------------- 서브창
static int subNow = 0;
static void copyFrame();
static void keys(); static void closeMedia();
static bool beginSub() {
    auto v = ImGui::GetMainViewport(); ImGui::SetNextWindowPos(v->Pos); ImGui::SetNextWindowSize(v->Size); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0); ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    bool r = ImGui::Begin("##sub", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground); ImGui::PopStyleVar(2);
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) { *appSubs[subNow].open = false; if (appSubs[subNow].closed) appSubs[subNow].closed(); } else keys(); return r;
}
static void endSub() { auto& st = ImGui::GetStyle(); appSubs[subNow].height = ceilf(ImGui::GetCursorPosY() - st.ItemSpacing.y + st.WindowPadding.y); ImGui::End(); if (ImGui::IsAnyItemActive()) redraw = max(redraw, 1); }
static float fullW() { return ImGui::GetContentRegionAvail().x; }
static void colored(ImU32 c, const string& s) { ImGui::PushStyleColor(ImGuiCol_Text, c); ImGui::TextUnformatted(s.c_str()); ImGui::PopStyleColor(); }
static void stat3(const char* l, const string& v, ImU32 c, float w) { auto d = ImGui::GetWindowDrawList(); ImVec2 p = ImGui::GetCursorScreenPos(), q{p.x + w, p.y + px(46)}; d->AddRectFilled(p, q, P2, px(4)); Tc(d, FR, 13, p, {q.x, p.y + px(22)}, DM, l); Tc(d, FN, 20, {p.x, p.y + px(19)}, q, c, v); ImGui::Dummy({w, px(46)}); }
static void winInspect() {
    if (!wInspect) return;
    if (beginSub()) {
        bool run = scan.running() && scan.isInspect; int all = 0, miss = 0, bad = 0; for (auto i : tl) { if (i->video) continue; all += (int)i->fr.size() + (int)i->miss.size(); miss += (int)i->miss.size(); bad += i->bads(); }
        if (run) { ImGui::Text("검수 중… %s / %s", comma(scan.done).c_str(), comma(scan.total).c_str()); ImGui::PushStyleColor(ImGuiCol_PlotHistogram, AC); ImGui::ProgressBar(scan.total ? float(scan.done) / scan.total : 0, {-1, px(8)}, ""); ImGui::PopStyleColor(); }
        else if (!inspected) ImGui::TextUnformatted("검수를 누르면 모든 이미지를 열어 확인합니다."); else if (miss + bad) { colored(WARN, "누락되거나 오류 난 프레임이 있습니다."); colored(DM, "재생할 때 이 프레임은 건너뜁니다."); } else colored(AC, "모든 이미지가 정상입니다.");
        float w = (fullW() - px(12)) / 3; stat3("전체 프레임", comma(all), TX, w); ImGui::SameLine(0, px(6)); stat3("누락 프레임", comma(miss), miss ? WARN : TX, w); ImGui::SameLine(0, px(6)); stat3("오류 파일", comma(bad), bad ? ERR : TX, w);
        if (!inspectRows.empty() && ImGui::BeginTable("r", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH, {0, px(min<float>(26 * (inspectRows.size() + 1.f), 168))})) {
            ImGui::TableSetupScrollFreeze(0, 1); ImGui::TableSetupColumn("프레임", ImGuiTableColumnFlags_WidthFixed, px(64)); ImGui::TableSetupColumn("상태", ImGuiTableColumnFlags_WidthFixed, px(52)); ImGui::TableSetupColumn("내용"); ImGui::TableHeadersRow(); ImGuiListClipper c; c.Begin((int)inspectRows.size());
            while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; i++) { auto& r = inspectRows[i]; ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::PushID(i); if (ImGui::Selectable(fmt("%05d", r.num).c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) if (auto it = byUid(r.uid)) go(it, it->indexOf(r.num)); ImGui::PopID(); ImGui::TableNextColumn(); colored(r.missing ? WARN : ERR, r.missing ? "누락" : "오류"); ImGui::TableNextColumn(); ImGui::TextUnformatted(((tl.size() > 1 ? r.item + " · " : "") + (r.missing ? r.why : r.file)).c_str()); if (ImGui::IsItemHovered() && !r.missing) ImGui::SetTooltip("%s", r.why.c_str()); }
            ImGui::EndTable();
        }
        if (cur && !cur->video) { vector<int> v = cur->miss; for (auto& f : cur->fr) if (f.bad) v.push_back(f.num); if (!v.empty()) { string s = rangeText(v); if (tl.size() > 1) colored(DM, cur->name); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(clipText(FR, 14, s, fullW() - px(96)).c_str()); ImGui::SameLine(ImGui::GetWindowWidth() - px(96)); if (ImGui::Button("번호 복사", {px(86), 0})) { ImGui::SetClipboardText(s.c_str()); toast("복사했습니다. 3ds Max 렌더 설정의 Frames 칸에 붙여 넣으세요.", 4); } } }
        float bw = (fullW() - px(12)) / 3; if (primary("확인", {bw, px(32)})) { ackAll(); wInspect = false; } ImGui::SameLine(0, px(6)); if (ImGui::Button(run ? "중지" : "다시 검수", {bw, px(32)})) { if (run) scan.cancel(); else startScan(true); } ImGui::SameLine(0, px(6)); if (ImGui::Button("폴더 열기", {bw, px(32)})) revealCurrent();
    }
    endSub();
}
bool noticeManual = false;
static void noticeClosed() { noticeManual = false; ackAll(); }
static void winNotice() {
    if (!wNotice) return; int miss = 0, bad = 0; for (auto i : tl) { if (i->acked) continue; miss += (int)i->miss.size(); bad += i->bads(); } bool none = !miss && !bad; if (none && !noticeManual) { wNotice = false; }
    if (beginSub()) {
        auto d = ImGui::GetWindowDrawList(); ImVec2 p = ImGui::GetCursorScreenPos(); icon(d, none ? IC_CHECK : IC_WARN, {p.x + fullW() / 2, p.y + px(22)}, 36, none ? AC : WARN); ImGui::Dummy({0, px(44)}); auto mid = [](ImFont* f, const string& s, ImU32 c) { ImGui::PushFont(f, 0); ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(s.c_str()).x) / 2); colored(c, s); ImGui::PopFont(); };
        if (none) { mid(FB, tl.empty() ? "열려 있는 시퀀스가 없습니다." : "누락되거나 오류 난 파일이 없습니다.", TX); mid(FR, "오류가 있으면 시퀀스를 열 때 여기서 알려 드립니다.", DM); }
        else { mid(FB, "누락되거나 오류 난 파일이 있습니다.", TX); mid(FR, fmt("누락 %d개 / 오류 %d개", miss, bad), WARN); mid(FR, "확인하면 다시 알리지 않고 건너뛰어 재생합니다.", DM); } ImGui::Spacing();
        float bw = (fullW() - px(6)) / 2; if (primary("확인", {bw, px(32)})) noticeClosed(); ImGui::SameLine(0, px(6)); ImGui::BeginDisabled(tl.empty()); if (ImGui::Button("자세히 검수", {bw, px(32)})) { noticeClosed(); wInspect = true; startScan(true); } ImGui::EndDisabled();
        ImGui::Separator(); colored(DM, "재생 동작"); int m = cfg.stopOnError; if (ImGui::RadioButton("오류 프레임 건너뛰고 재생 (권장)", &m, 0) || ImGui::RadioButton("오류 위치에서 일시 정지", &m, 1)) {} if (m != cfg.stopOnError) { cfg.stopOnError = m; saveCfg(); }
    }
    endSub();
}
static void winUpdate() {
    if (!wUpdate) return;
    if (beginSub()) {
        auto st = updater.state.load(); ImGui::Text("지금 버전 v%s", APP_VERSION);
        if (st == Updater::Checking) colored(DM, "새 버전을 확인하는 중…"); else if (st == Updater::Latest) colored(AC, "최신 버전을 쓰고 있습니다."); else if (st == Updater::Failed) { ImGui::PushTextWrapPos(); colored(ERR, updater.error()); ImGui::PopTextWrapPos(); }
        else if (st != Updater::Idle) { ImGui::PushFont(FB, 18); ImGui::TextUnformatted("새 업데이트가 있습니다."); ImGui::PopFont(); colored(AC, fmt("v%s → v%s", APP_VERSION, updater.version().c_str())); ImGui::PushStyleColor(ImGuiCol_ChildBg, P2); ImGui::BeginChild("n", {0, px(96)}, ImGuiChildFlags_AlwaysUseWindowPadding); ImGui::PushTextWrapPos(); ImGui::TextUnformatted(updater.notes().c_str()); ImGui::PopTextWrapPos(); ImGui::EndChild(); ImGui::PopStyleColor(); }
        if (st == Updater::Downloading || st == Updater::Ready) { float p = updater.progress; ImGui::TextUnformatted(st == Updater::Ready ? "설치하는 중…" : "내려받는 중…"); ImGui::SameLine(ImGui::GetWindowWidth() - px(52)); ImGui::Text("%d%%", int(p * 100)); ImGui::PushStyleColor(ImGuiCol_PlotHistogram, AC); ImGui::ProgressBar(p, {-1, px(8)}, ""); ImGui::PopStyleColor(); }
        float bw = (fullW() - px(6)) / 2; bool can = st == Updater::Available; if (can) { if (primary("업데이트 설치", {bw, px(32)})) { saveCfg(); updater.download(wake); } } else { ImGui::BeginDisabled(st == Updater::Checking || st == Updater::Downloading || st == Updater::Ready); if (ImGui::Button("업데이트 조회", {bw, px(32)})) updater.check(wake); ImGui::EndDisabled(); } ImGui::SameLine(0, px(6)); if (ImGui::Button(can ? "나중에" : "닫기", {bw, px(32)})) wUpdate = false;
        if (can || st == Updater::Downloading) colored(DM, "설치가 끝나면 자동으로 다시 시작합니다.");
    }
    endSub();
}
static void winSim() {
    if (!wSim) return;
    if (beginSub()) {
        auto d = ImGui::GetWindowDrawList();
        if (!cur || !cur->count()) colored(DM, "먼저 시퀀스나 동영상을 여세요.");
        else {
            Item* it = cur; float gap = px(8), w = floorf((fullW() - gap * 2) / 3), h = floorf(w * 9 / 16); ImVec2 p = ImGui::GetCursorScreenPos(); const char* nm[]{"이전 프레임", "현재 프레임", "다음 프레임"};
            for (int i = 0; i < 3; i++) { int kk = k + i - 1; ImVec2 a{p.x + i * (w + gap), p.y}, b{a.x + w, a.y + h}; d->AddRectFilled(a, {b.x, b.y + px(40)}, P2, px(4)); bool has = kk >= 0 && kk < it->count(); if (has) if (auto t = thumbOf(it->key(kk))) { float s = min(w / t->w, h / t->h); ImVec2 m{(a.x + b.x) / 2, (a.y + b.y) / 2}; photo(d, ref(*t), {m.x - t->w * s / 2, m.y - t->h * s / 2}, {m.x + t->w * s / 2, m.y + t->h * s / 2}); } Tc(d, FR, 13, {a.x, b.y + px(2)}, {b.x, b.y + px(20)}, TX, nm[i]); Tc(d, FN, 14, {a.x, b.y + px(19)}, {b.x, b.y + px(38)}, DM, has ? fmt("%05d", it->numAt(kk)) : "없음"); if (i == 1) d->AddRect(a, {b.x, b.y + px(40)}, AC, px(4), px(2)); }
            ImGui::Dummy({fullW(), h + px(40)}); float bw = (fullW() - gap) / 2; int warnK = -1;
            for (int i = 0; i < 2; i++) { int kk = k + i; ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + bw, a.y + px(50)}; d->AddRectFilled(a, b, P2, px(4)); Tc(d, FR, 13, a, {b.x, a.y + px(22)}, DM, i ? "뒤 프레임과 유사도" : "앞 프레임과 유사도"); string t = "-"; ImU32 c = DM; if (kk > 0 && kk < it->count()) { auto s = it->sim.find(it->numAt(kk)); if (s != it->sim.end()) { t = fmt("%.1f%%", s->second.pct); bool bad = suspect(it, kk); c = bad ? ERR : AC; if (bad && (warnK < 0 || s->second.pct < it->sim[it->numAt(warnK)].pct)) warnK = kk; } } Tc(d, FN, 22, {a.x, a.y + px(18)}, b, c, t); ImGui::Dummy({bw, px(50)}); if (!i) ImGui::SameLine(0, gap); }
            if (warnK >= 0) { ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + fullW(), a.y + px(54)}; d->AddRectFilled(a, b, C(58, 29, 36), px(4)); d->AddRect(a, b, ERR, px(4)); icon(d, IC_WARN, {a.x + px(24), a.y + px(27)}, 24, ERR); T(d, FB, 15, {a.x + px(46), a.y + px(8)}, C(255, 145, 148), "연속성 저하 감지"); auto& s = it->sim[it->numAt(warnK)]; T(d, FR, 13, {a.x + px(46), a.y + px(29)}, C(255, 217, 218), fmt("%05d → %05d  유사도 %.1f%%", it->numAt(warnK - 1), it->numAt(warnK), s.pct)); if (textBtn("okm", "정상으로 표시", {b.x - px(108), a.y + px(13)}, {px(100), px(28)}, P2, TX, "이 구간은 다시 경고하지 않음", -1, 0, 13)) { it->okay.insert(it->numAt(warnK)); it->simDirty = true; } ImGui::SetCursorScreenPos(a); ImGui::Dummy({fullW(), px(54)}); }
            // 그래프
            if (it->sim.size() > 1) {
                ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + fullW(), a.y + px(84)}; ImGui::InvisibleButton("graph", {b.x - a.x, b.y - a.y}); if (ImGui::IsItemActive()) { if (playing) setPlaying(false); go(it, (int)((ImGui::GetIO().MousePos.x - a.x) / (b.x - a.x) * it->count())); } d->AddRectFilled(a, b, BG, px(3)); auto Y = [&](float v) { return b.y - px(4) - (clamp(v, 40.f, 100.f) - 40) / 60 * (b.y - a.y - px(8)); };
                for (float x = a.x; x < b.x; x += px(8)) d->AddLine({x, Y(cfg.threshold)}, {x + px(4), Y(cfg.threshold)}, WARN); int n = it->count(), W = int(b.x - a.x); ImVec2 pv{}; bool hp = false; vector<ImVec2> dots;
                for (int x = 0; x < W; x++) { int k0 = int((long long)x * n / W), k1 = max(k0 + 1, int((long long)(x + 1) * n / W)); float lo = 1e9f; bool sus = false; for (int i = k0; i < k1 && i < n; i++) if (i > 0) { auto s = it->sim.find(it->numAt(i)); if (s != it->sim.end()) { if (s->second.pct < lo) lo = s->second.pct; } } if (lo < 1e8f) { ImVec2 q{a.x + x, Y(lo)}; if (hp) d->AddLine(pv, q, AC, px(1.5f)); pv = q; hp = true; if (lo < cfg.threshold) dots.push_back(q); } (void)sus; }
                for (auto& q : dots) d->AddCircleFilled(q, px(3), ERR); float cx = a.x + (b.x - a.x) * (k + .5f) / n; d->AddLine({cx, a.y}, {cx, b.y}, C(255, 255, 255));
            }
            refreshSuspects(it);
            if (!it->suspects.empty()) { colored(ERR, fmt("의심 구간 %d곳", (int)it->suspects.size())); ImGui::BeginChild("sus", {0, px(min<float>(28.f * it->suspects.size(), 84))}); ImGuiListClipper c; c.Begin((int)it->suspects.size()); while (c.Step()) for (int i = c.DisplayStart; i < c.DisplayEnd; i++) { int nn = it->suspects[i], kk = it->indexOf(nn); auto& s = it->sim[nn]; ImGui::PushID(i); string t = fmt("%05d → %05d     %.1f%%     %s", kk > 0 ? it->numAt(kk - 1) : nn, nn, s.pct, s.badBlocks > .5f ? "화면 전체가 급변" : "화면 일부가 튐"); if (ImGui::Selectable(t.c_str(), k == kk)) { if (playing) setPlaying(false); go(it, kk); } ImGui::PopID(); } ImGui::EndChild(); }
        }
        if (scan.running() && scan.isSim) { ImGui::PushStyleColor(ImGuiCol_PlotHistogram, AC); ImGui::ProgressBar(scan.total ? float(scan.done) / scan.total : 0, {-1, px(8)}, ""); ImGui::PopStyleColor(); }
        ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("경고 기준"); ImGui::SameLine(); ImGui::SetNextItemWidth(px(120)); if (ImGui::SliderFloat("##th", &cfg.threshold, 40, 99, "%.0f%%")) { for (auto i : tl) i->simDirty = true; } if (ImGui::IsItemDeactivatedAfterEdit()) saveCfg();
        ImGui::SameLine(); ImGui::SetNextItemWidth(px(140)); int pm = cfg.preciseSim; if (ImGui::Combo("##pm", &pm, "축소본 (빠름)\0원본 (정밀)\0")) { cfg.preciseSim = pm; saveCfg(); }
        if (ImGui::Checkbox("재생 중 자동 검사", &cfg.autoSim)) saveCfg(); ImGui::SameLine(ImGui::GetWindowWidth() - px(122)); bool run = scan.running() && scan.isSim; if (primary(run ? "중지" : "전체 분석", {px(112), px(32)})) { if (run) scan.cancel(); else startScan(false); }
    }
    endSub();
}
static void winLog() {
    if (!wLog) return;
    if (beginSub()) {
        static bool only = false; static unsigned seen = 0; static vector<LogLine> ls; static bool stick = true; if (seen != logVersion() || ls.empty()) { seen = logVersion(); ls = logTail(); }
        ImGui::Checkbox("주의·오류만 보기", &only); ImGui::SameLine(); colored(DM, "문제가 생기면 전체 복사를 눌러 그대로 보내 주세요.");
        ImGui::PushStyleColor(ImGuiCol_ChildBg, BG); ImGui::BeginChild("lines", {0, px(340)}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar); ImGui::PushFont(FR, 13);
        for (auto& l : ls) if (!only || l.level != LogInfo) colored(l.level == LogError ? ERR : l.level == LogWarn ? WARN : DM, l.text);
        ImGui::PopFont(); if (stick) ImGui::SetScrollHereY(1); stick = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1; ImGui::EndChild(); ImGui::PopStyleColor();
        if (primary("전체 복사", {px(110), px(32)})) { string t; for (auto& l : ls) t += l.text + "\r\n"; ImGui::SetClipboardText(t.c_str()); toast("로그를 복사했습니다."); } ImGui::SameLine(); if (ImGui::Button("로그 폴더 열기", {px(120), px(32)})) ShellExecuteW(nullptr, L"open", logDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); ImGui::SameLine(); if (ImGui::Button("닫기", {px(80), px(32)})) wLog = false;
    }
    endSub();
}
static void winAssoc() {
    static vector<AssocType> ts; static double at = 0; if (!wAssoc) { ts.clear(); }
    if (ts.empty() || (nowSec() - at > 2 && !ImGui::IsAnyMouseDown())) { // 윈도우 설정에서 바꾸고 돌아오면 상태 새로 고침
        auto n = assocList(); if (!ts.empty()) for (size_t i = 0; i < n.size(); i++) n[i].on = ts[i].on; ts = n; at = nowSec();
    }
    if (beginSub()) {
        ImGui::TextUnformatted("탐색기에서 더블클릭하면 SID Player로 열 파일을 고르세요."); int other = 0;
        if (ImGui::BeginTable("a", 2, ImGuiTableFlags_BordersInnerV)) { for (auto& t : ts) { ImGui::TableNextColumn(); ImGui::PushID(&t); ImGui::Checkbox(u8(t.ext).c_str(), &t.on); ImGui::SameLine(px(92)); if (t.linked) colored(AC, "연결됨"); else { colored(t.on ? WARN : DM, clipText(FR, 15, t.now.empty() ? "연결 안 됨" : t.now, px(120))); other += t.on; } ImGui::PopID(); } ImGui::EndTable(); }
        if (other) { ImGui::PushTextWrapPos(); colored(WARN, fmt("%d종은 이미 다른 프로그램이 기본 앱입니다. 윈도우 보안 때문에 이 파일들은 '윈도우 설정 열기'에서 직접 SID Player로 바꿔 주셔야 합니다.", other)); ImGui::PopTextWrapPos(); }
        float bw = (fullW() - px(18)) / 4; auto save = [&] { vector<wstring> v; for (auto& t : ts) if (t.on) v.push_back(t.ext); assocApply(v); ts = assocList(); at = nowSec(); };
        if (primary("모두 연결", {bw, px(32)})) { for (auto& t : ts) t.on = true; save(); } ImGui::SameLine(0, px(6)); if (ImGui::Button("모두 해제", {bw, px(32)})) { for (auto& t : ts) t.on = false; save(); } ImGui::SameLine(0, px(6)); if (ImGui::Button("적용", {bw, px(32)})) { save(); toast("적용했습니다."); } ImGui::SameLine(0, px(6)); if (ImGui::Button("윈도우 설정 열기", {bw, px(32)})) { save(); assocOpenSettings(); }
    }
    endSub();
}
static void winSettings() {
    // 왼쪽은 창 열기, 오른쪽은 재생·성능 설정. 줄마다 카드로 나눠 넉넉하게
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(20), px(18)}); ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(8), px(8)}); ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(10), px(6)}); ImGui::PushStyleColor(ImGuiCol_FrameBg, BG); beginSub();
    const ImU32 card = C(38, 38, 38), sub = C(176, 176, 176); float gap = px(24), cw = floorf((fullW() - gap) / 2), pad = px(14); bool ch = false; auto d = ImGui::GetWindowDrawList();
    auto head = [&](const char* s) { ImVec2 p = ImGui::GetCursorScreenPos(); T(d, FB, 17, p, AC, s); ImGui::Dummy({cw, px(26)}); };
    auto box = [&](float h) { ImVec2 p = ImGui::GetCursorScreenPos(); d->AddRectFilled(p, {p.x + cw, p.y + h}, card, px(4)); ImGui::Dummy({cw, h}); return p; };
    ImGui::BeginGroup(); head("창 열기"); struct R { const char *n, *t; bool* b; } rs[]{{"검수 결과", "누락·오류 프레임 목록", &wInspect}, {"유사성 검사", "앞뒤 프레임 연속성 경고", &wSim}, {"시퀀스 안내", "오류가 있을 때 처음 한 번 안내", nullptr}, {"업데이트", "새 버전 조회와 설치", &wUpdate}, {"영상파일 연결", "더블클릭하면 SID Player로 열기", &wAssoc}, {"로그", "오류가 났을 때 확인 (F12)", &wLog}};
    for (auto& r : rs) {
        float h = px(60); ImVec2 p = box(h), q = ImGui::GetCursorScreenPos(); T(d, FB, 16, {p.x + pad, p.y + px(10)}, TX, r.n); T(d, FR, 14, {p.x + pad, p.y + px(34)}, sub, r.t); bool on = r.b ? *r.b : wNotice; ImGui::PushID(r.n); ImGui::SetCursorScreenPos({p.x + cw - pad - px(72), p.y + px(14)});
        if (on ? primary("닫기", {px(72), px(32)}) : ImGui::Button("열기", {px(72), px(32)})) { if (!r.b) { if (wNotice) noticeClosed(); else { for (auto i : tl) i->acked = false; noticeManual = wNotice = true; } } else { *r.b = !on; if (r.b == &wUpdate && *r.b && updater.state == Updater::Idle) updater.check(wake); } }
        ImGui::PopID(); ImGui::SetCursorScreenPos(q);
    }
    ImGui::Dummy({0, 0}); ImGui::EndGroup(); ImGui::SameLine(0, gap); ImGui::BeginGroup();
    ImVec2 after; auto row = [&](const char* l, float = 0) { float h = px(48); ImVec2 p = box(h); after = ImGui::GetCursorScreenPos(); T(d, FR, 16, {p.x + pad, p.y + px(15)}, TX, l); ImGui::SetCursorScreenPos({p.x + cw - pad - px(150), p.y + px(8)}); ImGui::SetNextItemWidth(px(150)); }; auto end = [&] { ImGui::SetCursorScreenPos(after); };
    auto check = [&](const char* l, bool* b) { ImVec2 p = box(px(44)); after = ImGui::GetCursorScreenPos(); ImGui::SetCursorScreenPos({p.x + pad, p.y + px(9)}); ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {px(4), px(4)}); ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, {px(12), 0}); ImGui::PushFont(FR, 16); bool r = ImGui::Checkbox(l, b); ImGui::PopFont(); ImGui::PopStyleVar(2); end(); return r; };
    head("재생"); { static const float F[]{23.976f, 24, 25, 29.97f, 30, 50, 59.94f, 60}; row("시퀀스 속도"); if (ImGui::BeginCombo("##fps", fmt("%g fps", cfg.fps).c_str())) { for (float f : F) if (ImGui::Selectable(fmt("%g fps", f).c_str(), f == cfg.fps)) { cfg.fps = f; for (auto& l : lists) for (auto& i : l) if (!i->video) i->fps = f; syncPlay(); ch = true; } ImGui::EndCombo(); } end(); }
    row("재생 중 해상도"); int hp = !cfg.halfPlay; if (ImGui::Combo("##half", &hp, "절반 (빠름)\0원본\0")) { cfg.halfPlay = !hp; wantsDirty = true; ch = true; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("이미지 시퀀스에만 적용됩니다.\n멈추면 언제나 원본으로 보여 줍니다."); end();
    row("유사성 검사"); int pm = cfg.preciseSim; if (ImGui::Combo("##pm", &pm, "축소본 (빠름)\0원본 (정밀)\0")) { cfg.preciseSim = pm; ch = true; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("원본은 작은 점 같은 오류도 찾지만 느립니다.\n전체 분석에 적용됩니다."); end();
    row("프레임 보기"); if (ImGui::Combo("##strip", &cfg.strip, "끄기\0켜기\0항상 켜기\0")) { ch = true; redraw = 3; wantsDirty = true; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("항상 켜기: 전체 화면에서도 보입니다. (T)"); end();
    ImGui::Dummy({0, px(2)}); head("성능"); row("메모리 한도"); { static const int G[]{1, 2, 4, 8}; if (ImGui::BeginCombo("##mem", fmt("%d GB", cfg.memGB).c_str())) { for (int g : G) if (ImGui::Selectable(fmt("%d GB", g).c_str(), g == cfg.memGB)) { cfg.memGB = g; wantsDirty = true; ch = true; } ImGui::EndCombo(); } end(); }
    ch |= check("렌더 중 새 프레임 자동 추가", &cfg.live); ch |= check("3ds Max·AE 렌더 중에는 절전", &cfg.eco); if (check("동영상 그래픽카드 가속", &cfg.hw)) { ch = true; video.reset(); wantsDirty = true; }
    ImGui::Dummy({0, 0}); ImGui::EndGroup(); if (ch) saveCfg();
    { ImVec2 p = ImGui::GetCursorScreenPos(); T(d, FR, 13, p, sub, fmt("SID Player v%s  ·  프레임 메모리 %d MB", APP_VERSION, int(loader.bytes() >> 20))); ImGui::Dummy({px(10), px(16)}); }
    endSub(); ImGui::PopStyleColor(1); ImGui::PopStyleVar(3);
}
SubDef appSubs[]{{L"옵션", &wSettings, 240, 50, 780, winSettings, nullptr, 520}, {L"검수 결과", &wInspect, 24, 60, 350, winInspect, nullptr, 300}, {L"유사성 검사 (연속성 분석)", &wSim, 400, 60, 480, winSim, nullptr, 300}, {L"시퀀스 안내", &wNotice, 340, 180, 360, winNotice, noticeClosed, 260}, {L"업데이트", &wUpdate, 400, 220, 350, winUpdate, nullptr, 160}, {L"영상파일 연결", &wAssoc, 300, 100, 490, winAssoc, nullptr, 360}, {L"로그", &wLog, 80, 80, 780, winLog, nullptr, 440}};
const int appSubCount = 7;
void appDrawSub(int i) { subNow = i; S = host.scale; appSubs[i].draw(); }
static void keys() {
    auto& io = ImGui::GetIO(); if (io.WantTextInput) return; auto K = [](ImGuiKey k, bool rep = false) { return ImGui::IsKeyPressed(k, rep); };
    if (K(ImGuiKey_Space)) togglePlay(); if (K(ImGuiKey_S) && !io.KeyCtrl && media()) closeMedia(); if (io.KeyCtrl && K(ImGuiKey_C)) copyFrame(); int m = io.KeyShift ? 10 : 1; if (K(ImGuiKey_RightArrow, true)) step(m); if (K(ImGuiKey_LeftArrow, true)) step(-m); if (K(ImGuiKey_Home)) { setPlaying(false); goPos(0); } if (K(ImGuiKey_End)) { setPlaying(false); goPos(total() - 1); }
    for (int s : {1, -1}) if (K(s > 0 ? ImGuiKey_UpArrow : ImGuiKey_DownArrow, true)) { cfg.volume = clamp(cfg.volume + s * 5, 0.f, 100.f); muted = false; audio.volume = cfg.volume / 100; toast(fmt("음량 %d", (int)cfg.volume), 1); }
    if (K(ImGuiKey_F12)) wLog = !wLog; if (K(ImGuiKey_F3)) menuLater = 1; if (K(ImGuiKey_F2)) menuLater = 2; if (K(ImGuiKey_F4) && !io.KeyAlt && media()) closeMedia(); if (K(ImGuiKey_F5)) wSettings = !wSettings; if (K(ImGuiKey_F6)) { cfg.side = !cfg.side; saveCfg(); } if (K(ImGuiKey_F8) && cur) { grid = !grid; wantsDirty = true; } if (K(ImGuiKey_F1)) { wUpdate = true; if (updater.state == Updater::Idle) updater.check(wake); } if (K(ImGuiKey_T)) cycleStrip(); if (K(ImGuiKey_I)) setIn(); if (K(ImGuiKey_O)) setOut(); if (K(ImGuiKey_Backspace)) { resetRange(); loop = false; } if (K(ImGuiKey_A)) showAlpha = !showAlpha; if (K(ImGuiKey_M)) { muted = !muted; audio.volume = muted ? 0 : cfg.volume / 100; }
    if (K(ImGuiKey_F) || K(ImGuiKey_Enter)) host.setFullscreen(!host.fullscreen); if (K(ImGuiKey_Escape)) { if (host.fullscreen) host.setFullscreen(false); else if (grid) grid = false; else zoom = 1, pan = {}; } if (K(ImGuiKey_Tab)) { cfg.osd = !cfg.osd; saveCfg(); } if (K(ImGuiKey_Delete) && sel >= 0 && sel < (int)lists[tab].size()) removeItem(tab, sel);
}
static string missingText() { if (!cur || cur->video) return ""; vector<int> v = cur->miss; for (auto& f : cur->fr) if (f.bad) v.push_back(f.num); return rangeText(v); }
static void closeMedia() { if (multiOn) { multiStop(); return; } if (cur) { lastUid = cur->uid; sel = -1; } setPlaying(false); video.reset(); audio.stop(); cur = nullptr; tl.clear(); k = 0; shownKey = 0; shownW = shownH = 0; zoom = 1; pan = {}; loop = false; resetRange(); grid = false; wNotice = false; loader.clear(); for (auto& t : thumbTex) t.second.free(); thumbTex.clear(); frameTex.free(); uvTex.free(); frameTex = uvTex = {}; wantsDirty = true; redraw = 3; }
static void openFiles(bool folder) { auto v = pick(folder); if (!v.empty()) appOpen(v); }
static void fitWindow(float f) { // 영상이 f배로 보이도록 창 크기 맞춤
    if (!shownW || host.fullscreen) return; if (IsZoomed(host.hwnd)) ShowWindow(host.hwnd, SW_RESTORE); MONITORINFO mi{sizeof mi}; GetMonitorInfoW(MonitorFromWindow(host.hwnd, MONITOR_DEFAULTTONEAREST), &mi); int mw = mi.rcWork.right - mi.rcWork.left, mh = mi.rcWork.bottom - mi.rcWork.top, W = min<int>(mw, int(shownW * f + (cfg.side ? px(320) : 0))), H = min<int>(mh, int(shownH * f + px(164))); RECT r; GetWindowRect(host.hwnd, &r);
    SetWindowPos(host.hwnd, nullptr, clamp<int>(r.left, mi.rcWork.left, mi.rcWork.right - W), clamp<int>(r.top, mi.rcWork.top, mi.rcWork.bottom - H), W, H, SWP_NOZORDER); zoom = 1; pan = {};
}
static void copyFrame() {
    if (multiOn) { host.copy = true; redraw = 3; toast("화면을 복사했습니다.", 1.5); return; } if (!cur || !cur->count()) return; ImageP im;
    if (cur->video) { im = loader.get(cur->key(k)); if (im && im->yuv) im = yuvToBgra(*im); } else { ImageDecoder d; AVFrame* f = nullptr; if (!d.decode(cur->fileAt(k), false, f)) im = d.toImage(f, false); }
    if (!im) { toast("복사할 화면이 없습니다."); return; } toast(copyBitmap(im->px.data(), im->w, im->h, im->w * 4) ? fmt("현재 화면을 복사했습니다. (%d × %d)", im->w, im->h) : "복사하지 못했습니다.", 2);
}
static void contextMenu() {
    if (openMenu) { openMenu = false; ImGui::OpenPopup("ctx"); }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(16), px(12)}); ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(16), px(12)}); ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0); ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1); ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1); ImGui::PushStyleColor(ImGuiCol_HeaderHovered, C(74, 86, 28)); ImGui::PushStyleColor(ImGuiCol_Header, C(74, 86, 28)); HWND fg = GetForegroundWindow(); bool away = fg && fg != host.hwnd && GetWindow(fg, GW_OWNER) == host.hwnd;
    if (ImGui::BeginPopup("ctx")) { if (away) ImGui::CloseCurrentPopup();
        auto M = [](const char* l, const char* key = nullptr, bool on = false, bool en = true) { return ImGui::MenuItem(l, key, on, en); }; bool has = multiOn || (cur && cur->count()), one = cur && cur->count(), seq = one && !cur->video; static int later = 0;
        if (M("파일 열기...", "F3")) later = 1; if (M("폴더 열기...", "F2")) later = 2; if (M("현재 화면 복사", "Ctrl+C", false, has)) copyFrame(); if (M("파일 위치 열기", nullptr, false, one)) revealCurrent(); if (M("멈춤", "S", false, has)) closeMedia();
        ImGui::Separator();
        if (ImGui::BeginMenu("재생")) {
            if (M(playing ? "일시정지" : "재생", "Space", false, has)) setPlaying(!playing); if (M("처음으로", "Home", false, has)) { setPlaying(false); goPos(0); } if (M("끝으로", "End", false, has)) { setPlaying(false); goPos(total() - 1); }
            ImGui::Separator(); if (M("이전 프레임", "←", false, has)) step(-1); if (M("다음 프레임", "→", false, has)) step(1); if (M("10프레임 앞으로", "Shift+←", false, has)) step(-10); if (M("10프레임 뒤로", "Shift+→", false, has)) step(10);
            ImGui::Separator(); const char* md[]{"목록 순서대로", "전체 반복", "현재 항목 반복"}; for (int i = 0; i < 3; i++) if (M(md[i], nullptr, cfg.mode == i)) { cfg.mode = i; saveCfg(); } ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("구간 반복")) { if (M("여기를 시작으로", "I", false, has)) setIn(); if (M("여기를 끝으로", "O", false, has)) setOut(); if (M("전체 반복", nullptr, loop && ra < 0, has)) { if (loop && ra < 0) loop = false; else { loop = true; resetRange(); } } if (M("구간 지우기", "Backspace", false, ra >= 0)) { resetRange(); loop = false; } ImGui::EndMenu(); }
        if (ImGui::BeginMenu("시퀀스")) {
            if (ImGui::BeginMenu("재생 속도")) { for (float f : {23.976f, 24.f, 25.f, 29.97f, 30.f, 50.f, 59.94f, 60.f}) if (M(fmt("%g fps", f).c_str(), nullptr, cfg.fps == f)) { cfg.fps = f; for (auto& l : lists) for (auto& i : l) if (!i->video) i->fps = f; syncPlay(); saveCfg(); } ImGui::EndMenu(); }
            if (ImGui::BeginMenu("재생 중 해상도")) { if (M("절반 (빠름)", nullptr, cfg.halfPlay)) { cfg.halfPlay = true; wantsDirty = true; saveCfg(); } if (M("원본", nullptr, !cfg.halfPlay)) { cfg.halfPlay = false; wantsDirty = true; saveCfg(); } ImGui::EndMenu(); }
            ImGui::Separator(); if (M("썸네일로 펼쳐 보기", "F8", grid, one)) { grid = !grid; wantsDirty = true; } if (M("누락·오류 검수", nullptr, wInspect, seq)) { wInspect = true; startScan(true); } if (M("유사성 검사", nullptr, wSim, one)) wSim = !wSim; string mt = missingText(); if (M("누락 프레임 번호 복사", nullptr, false, !mt.empty())) { ImGui::SetClipboardText(mt.c_str()); toast("복사했습니다. 3ds Max 렌더 설정의 Frames 칸에 붙여 넣으세요.", 4); } ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("영상")) { if (M("투명한 곳 체크무늬", "A", showAlpha, has)) showAlpha = !showAlpha; if (M("화면 정보 표시", "Tab", cfg.osd)) { cfg.osd = !cfg.osd; saveCfg(); } if (M("그래픽카드 가속", nullptr, cfg.hw)) { cfg.hw = !cfg.hw; video.reset(); wantsDirty = true; saveCfg(); } ImGui::EndMenu(); }
        if (ImGui::BeginMenu("소리")) { auto vol = [](float d) { cfg.volume = clamp(cfg.volume + d, 0.f, 100.f); muted = false; audio.volume = cfg.volume / 100; toast(fmt("음량 %d", (int)cfg.volume), 1); }; if (M("크게", "↑")) vol(5); if (M("작게", "↓")) vol(-5); if (M("음소거", "M", muted)) { muted = !muted; audio.volume = muted ? 0 : cfg.volume / 100; } ImGui::EndMenu(); }
        ImGui::Separator(); auto v = ImGui::GetMainViewport()->Pos;
        if (ImGui::BeginMenu("확대·축소")) { if (M("확대", "Ctrl+휠 위", false, has)) zoomBy(1.25f, v, v); if (M("축소", "Ctrl+휠 아래", false, has)) zoomBy(.8f, v, v); if (M("화면에 맞춤", "Esc", false, has)) { zoom = 1; pan = {}; } ImGui::EndMenu(); }
        if (ImGui::BeginMenu("화면 크기", one && !host.fullscreen)) { for (int p : {50, 75, 100, 150}) if (M(fmt("원본의 %d%%", p).c_str())) fitWindow(p / 100.f); ImGui::EndMenu(); }
        if (M("전체 화면", "Enter", host.fullscreen)) later = 3; if (ImGui::BeginMenu("프레임 보기")) { const char* sn[]{"끄기", "켜기", "항상 켜기 (전체 화면 포함)"}; for (int i = 0; i < 3; i++) if (M(sn[i], i == 0 ? "T" : nullptr, cfg.strip == i)) { cfg.strip = i; wantsDirty = true; saveCfg(); } ImGui::EndMenu(); }
        ImGui::Separator(); if (M("옵션...", "F5", wSettings)) wSettings = !wSettings; if (M("재생목록", "F6", cfg.side)) { cfg.side = !cfg.side; saveCfg(); } if (M("영상파일 연결...")) wAssoc = true; if (M("로그...", "F12", wLog)) wLog = !wLog; if (M("업데이트...", "F1", wUpdate)) { wUpdate = true; if (updater.state == Updater::Idle) updater.check(wake); }
        ImGui::Separator(); if (M("종료", "Alt+F4")) PostMessageW(host.hwnd, WM_CLOSE, 0, 0);
        ImGui::EndPopup(); if (later) { menuLater = later; later = 0; }
    }
    ImGui::PopStyleColor(2); ImGui::PopStyleVar(5);
}
void appDraw() {
    S = host.scale; auto v = ImGui::GetMainViewport(); ImGui::SetNextWindowPos(v->Pos); ImGui::SetNextWindowSize(v->Size); ImGui::SetNextWindowViewport(v->ID); ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0}); ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0); ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse); if (cur && cur->count()) k = clamp(k, 0, cur->count() - 1);
    ImVec2 a = v->Pos, b{a.x + v->Size.x, a.y + v->Size.y}; videoHot = false; keys(); if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) { if (ImGui::GetIO().KeyCtrl) midZoom = true; else host.setFullscreen(!host.fullscreen); } ImGui::PopStyleVar(1); ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(8), px(6)});
    if (host.fullscreen) {
        auto m = ImGui::GetIO().MousePos; static double seen = 0; bool bar = m.y > b.y - px(96) && m.y < b.y + 2; if (bar) seen = nowSec(); bar = bar || nowSec() - seen < 0.6; float bh = bar ? px(68) : 0, sh = cfg.strip == 2 && cur ? px(64) : 0; drawVideo(a, {b.x, b.y - bh - sh}); if (sh) drawStrip({a.x, b.y - bh - sh}, {b.x, b.y - bh}); if (bar) { ImVec2 s{a.x, b.y - bh}; ImGui::GetWindowDrawList()->AddRectFilled(s, b, PN); drawSeek(s, {b.x, s.y + px(16)}); drawControls({a.x, s.y + px(16)}, b); redraw = max(redraw, nowSec() - seen < 0.7 ? 1 : 0); }
    } else {
        float th = px(32), sw = cfg.side ? px(320) : 0, x = b.x - sw, cy = b.y - px(52), sy = cy - px(16), ty = cur && cfg.strip ? sy - px(64) : sy; drawTitle(a, {b.x, a.y + th}); if (grid && cur) drawGrid({a.x, a.y + th}, {x, ty}); else drawVideo({a.x, a.y + th}, {x, ty}); if (cur && cfg.strip) drawStrip({a.x, ty}, {x, sy}); ImGui::GetWindowDrawList()->AddRectFilled({a.x, sy}, {x, cy}, PN); drawSeek({a.x, sy}, {x, cy}); drawControls({a.x, cy}, {x, b.y}); if (cfg.side) drawSide({x, a.y + th}, b);
    }
    contextMenu(); if (menuLater) { int m = menuLater; menuLater = 0; if (m == 3) host.setFullscreen(!host.fullscreen); else openFiles(m == 2); }
    if (!host.fullscreen && !IsZoomed(host.hwnd)) { float t = px(2); auto d = ImGui::GetWindowDrawList(); ImU32 c = C(84, 84, 84); d->AddRectFilled(a, {b.x, a.y + t}, c); d->AddRectFilled({a.x, b.y - t}, b, c); d->AddRectFilled(a, {a.x + t, b.y}, c); d->AddRectFilled({b.x - t, a.y}, b, c); }
    static bool can = false; if (ImGui::IsMouseClicked(0)) can = !host.fullscreen && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && (videoHot || !ImGui::IsAnyItemHovered()); if (!ImGui::IsMouseDown(0)) can = false;
    if (can && ImGui::IsMouseDragging(0, px(4))) { can = false; host.startDrag = true; }
    ImGui::End(); ImGui::PopStyleVar(4);
    if (ImGui::IsAnyItemActive()) redraw = max(redraw, 1);
}
void appInit(bool st, const wstring& dirPath) {
    testing = noSave = st; testDir = dirPath; if (st) { testLog = _wfopen((dirPath + L"\\result.txt").c_str(), L"wb"); testAt = nowSec() + 2; } else loadCfg();
    auto& io = ImGui::GetIO(); auto font = [&](int id, ImFont* merge) { HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA); ImFontConfig c; c.FontDataOwnedByAtlas = false; c.RasterizerMultiply = 1.25f; c.MergeMode = merge != nullptr; c.DstFont = merge; return io.Fonts->AddFontFromMemoryTTF(LockResource(LoadResource(nullptr, r)), (int)SizeofResource(nullptr, r), 15, &c); };
    winFont = winFontReady(); // 맑은 고딕이 있으면 윈도우 글꼴 엔진으로 또렷하게, 없는 글자만 내장 글꼴로
    if (winFont) { FR = winFontAdd(false, nullptr); font(101, FR); FB = winFontAdd(true, nullptr); font(101, FB); FN = FR; FT = font(103, nullptr); }
    else { FR = font(101, nullptr); FB = font(102, nullptr); font(101, FB); FN = font(103, nullptr); font(101, FN); FT = FN; }
    L(winFont ? "글꼴: 맑은 고딕(윈도우)" : "글꼴: 내장 글꼴");
    auto& s = ImGui::GetStyle(); s.FontSizeBase = 15; auto V4 = [](ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); };
    s.WindowRounding = 5; s.FrameRounding = 4; s.PopupRounding = 4; s.ChildRounding = 3; s.GrabRounding = 4; s.WindowPadding = {10, 10}; s.FramePadding = {8, 4}; s.ItemSpacing = {8, 7}; s.WindowBorderSize = 1; s.FrameBorderSize = 1; s.ScrollbarSize = 10; s.WindowTitleAlign = {0, .5f}; s.WindowMenuButtonPosition = ImGuiDir_None; s.Colors[ImGuiCol_Text] = V4(TX); s.Colors[ImGuiCol_TextDisabled] = V4(DM);
    struct { int i; ImU32 c; } cs[]{{ImGuiCol_WindowBg, PN}, {ImGuiCol_PopupBg, P2}, {ImGuiCol_ChildBg, 0}, {ImGuiCol_Border, LN}, {ImGuiCol_TitleBg, PN}, {ImGuiCol_TitleBgActive, P2}, {ImGuiCol_FrameBg, BG}, {ImGuiCol_FrameBgHovered, HV}, {ImGuiCol_FrameBgActive, HV}, {ImGuiCol_Button, P2}, {ImGuiCol_ButtonHovered, HV}, {ImGuiCol_ButtonActive, LN}, {ImGuiCol_Header, SELC}, {ImGuiCol_HeaderHovered, HV}, {ImGuiCol_HeaderActive, LN}, {ImGuiCol_CheckMark, AC}, {ImGuiCol_SliderGrab, AC}, {ImGuiCol_SliderGrabActive, AC}, {ImGuiCol_Separator, LN}, {ImGuiCol_TableHeaderBg, P2}, {ImGuiCol_TableBorderLight, LN}, {ImGuiCol_ScrollbarBg, 0}, {ImGuiCol_ScrollbarGrab, LN}, {ImGuiCol_TextSelectedBg, C(90, 106, 26)}, {ImGuiCol_ModalWindowDimBg, 0}};
    for (auto& c : cs) s.Colors[c.i] = V4(c.c);
    loadResTex(iconTex, 111); loadResTex(logoTex, 112); if (HRSRC rr = FindResourceW(nullptr, MAKEINTRESOURCEW(112), (LPCWSTR)RT_RCDATA)) { auto p = (const uint8_t*)LockResource(LoadResource(nullptr, rr)); int n = *(const int*)p, h2 = *(const int*)(p + 4); vector<uint8_t> g(p + 8, p + 8 + size_t(n) * h2 * 4); for (size_t i = 0; i < g.size(); i += 4) g[i] = g[i + 1] = g[i + 2] = uint8_t((g[i] * 29 + g[i + 1] * 150 + g[i + 2] * 77) >> 8); upload(logoGray, g.data(), n, h2, true); } D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX; host.dev->CreateSamplerState(&sd, &smooth); D3D11_BLEND_DESC bd{}; bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE; host.dev->CreateBlendState(&bd, &opaque);
    const char* hl = "struct P{float4 p:SV_POSITION;float4 c:COLOR0;float2 uv:TEXCOORD0;};sampler s:register(s0);Texture2D ty:register(t0);Texture2D tc:register(t1);cbuffer B:register(b0){float4 a,b;};float4 main(P i):SV_Target{float y=(ty.Sample(s,i.uv).r-a.x)*a.y;float2 c=(tc.Sample(s,i.uv).rg-128.0/255.0)*a.z;return float4(saturate(float3(y+b.x*c.y,y-b.y*c.x-b.z*c.y,y+b.w*c.x)),1);}";
    const char* hi = "struct P{float4 p:SV_POSITION;float4 c:COLOR0;float2 uv:TEXCOORD0;};sampler s:register(s0);Texture2D t:register(t0);float4 main(P i):SV_Target{return i.c*t.Sample(s,i.uv);}";
    { ID3DBlob* b2 = nullptr; if (SUCCEEDED(D3DCompile(hi, strlen(hi), nullptr, nullptr, nullptr, "main", "ps_4_0", 0, 0, &b2, nullptr))) { host.dev->CreatePixelShader(b2->GetBufferPointer(), b2->GetBufferSize(), nullptr, &imgPs); b2->Release(); } D3D11_BLEND_DESC ab{}; auto& q = ab.RenderTarget[0]; q.BlendEnable = TRUE; q.SrcBlend = D3D11_BLEND_SRC_ALPHA; q.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; q.BlendOp = q.BlendOpAlpha = D3D11_BLEND_OP_ADD; q.SrcBlendAlpha = D3D11_BLEND_ONE; q.DestBlendAlpha = D3D11_BLEND_ONE; q.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL; host.dev->CreateBlendState(&ab, &alphaBl); }
    ID3DBlob* bl = nullptr; if (SUCCEEDED(D3DCompile(hl, strlen(hl), nullptr, nullptr, nullptr, "main", "ps_4_0", 0, 0, &bl, nullptr))) { host.dev->CreatePixelShader(bl->GetBufferPointer(), bl->GetBufferSize(), nullptr, &yuvPs); bl->Release(); D3D11_BUFFER_DESC cb{sizeof(YuvCb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER}; host.dev->CreateBuffer(&cb, nullptr, &yuvCb); } else logLine(LogError, "동영상 셰이더를 만들지 못함");
    loader.start(4, wake); if (logLastCrashed()) toast("지난번에 정상적으로 닫히지 않았습니다. 설정 > 로그에서 확인하세요.", 6);
    if (!st && !cfg.assoc) { cfg.assoc = true; saveCfg(); bool any = false; for (auto& t : assocList()) any |= t.on; if (!any) assocAll(); for (auto& t : assocList()) if (!t.linked) wAssoc = true; } // 처음 한 번 자동 연결
}
void appShutdown() { saveCfg(); playing = false; audio.stop(); scan.cancel(); video.reset(); loader.stop(); if (watchJob.valid()) watchJob.wait(); for (auto& t : thumbTex) t.second.free(); frameTex.free(); uvTex.free(); if (yuvPs) yuvPs->Release(); if (yuvCb) yuvCb->Release(); iconTex.free(); logoTex.free(); logoGray.free(); if (smooth) smooth->Release(); if (opaque) opaque->Release(); if (imgPs) imgPs->Release(); if (alphaBl) alphaBl->Release(); }
