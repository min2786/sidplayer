#include "winfont.h"
#include "imgui.h"
#include "imgui_internal.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>
using namespace std;
static const wchar_t* FACES[] = {L"Malgun Gothic", L"NanumGothic"};
static const wchar_t* face() {
    static const wchar_t* f = [] { HDC dc = GetDC(nullptr); const wchar_t* r = nullptr; for (auto n : FACES) { LOGFONTW l{}; l.lfCharSet = DEFAULT_CHARSET; wcscpy(l.lfFaceName, n); bool ok = false; EnumFontFamiliesExW(dc, &l, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *(bool*)p = true; return 0; }, (LPARAM)&ok, 0); if (ok && !r) r = n; } ReleaseDC(nullptr, dc); return r; }();
    return f;
}
bool winFontReady() { return face(); }
struct Src { HDC dc; bool bold; map<int, HFONT> fonts; HBITMAP bmp = nullptr; uint32_t* bits = nullptr; int bw = 0, bh = 0;
    void canvas(int w, int h) { if (w > bw || h > bh) { HBITMAP old = bmp; bw = max(w, bw); bh = max(h, bh); BITMAPINFO b{}; b.bmiHeader = {sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32, BI_RGB}; bmp = CreateDIBSection(dc, &b, DIB_RGB_COLORS, (void**)&bits, nullptr, 0); SelectObject(dc, bmp); if (old) DeleteObject(old); } } HFONT get(int em) { auto& f = fonts[em]; if (!f) f = CreateFontW(-em, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, 0, CLEARTYPE_QUALITY, 0, face()); return f; } };
static int emOf(const ImFontBaked* b) { return max(12, int(lround(b->Size - 2))); }
static const ImFontLoader* loader() {
    static ImFontLoader l; if (l.Name) return &l; l.Name = "windows";
    l.FontSrcInit = [](ImFontAtlas*, ImFontConfig* s) { auto d = new Src{CreateCompatibleDC(nullptr), s->FontLoaderFlags == 1, {}}; SetTextColor(d->dc, RGB(255, 255, 255)); SetBkColor(d->dc, RGB(0, 0, 0)); SelectObject(d->dc, d->get(13)); s->FontLoaderData = d; return true; };
    l.FontSrcDestroy = [](ImFontAtlas*, ImFontConfig* s) { if (auto d = (Src*)s->FontLoaderData) { SelectObject(d->dc, GetStockObject(SYSTEM_FONT)); for (auto& f : d->fonts) DeleteObject(f.second); DeleteDC(d->dc); if (d->bmp) DeleteObject(d->bmp); delete d; s->FontLoaderData = nullptr; } };
    l.FontSrcGetGlyphIndexFromCodepoint = [](ImFontAtlas*, ImFontConfig* s, ImWchar c) { wchar_t w = (wchar_t)c; WORD g = 0xffff; GetGlyphIndicesW(((Src*)s->FontLoaderData)->dc, &w, 1, &g, GGI_MARK_NONEXISTING_GLYPHS); return g == 0xffff ? 0 : (int)g; };
    l.FontSrcContainsGlyph = [](ImFontAtlas*, ImFontConfig*, int g) { return g > 0; };
    l.FontBakedInit = [](ImFontAtlas*, ImFontConfig* s, ImFontBaked* b, void*) { if (s->MergeMode) return true; auto d = (Src*)s->FontLoaderData; SelectObject(d->dc, d->get(emOf(b))); TEXTMETRICW t; GetTextMetricsW(d->dc, &t); b->Ascent = floorf((b->Size - t.tmHeight) / 2 + t.tmAscent + .5f); b->Descent = b->Ascent - b->Size; return true; };
    // 글자를 검은 바탕에 흰색 ClearType으로 그린 뒤, R·G·B 밝기를 그대로 색별 농도로 씁니다.
    l.FontBakedLoadGlyph = [](ImFontAtlas* at, ImFontConfig* s, ImFontBaked* b, void*, int g, ImFontGlyph* o, float* adv) {
        auto d = (Src*)s->FontLoaderData; SelectObject(d->dc, d->get(emOf(b))); WORD gi = (WORD)g; SIZE sz{}; GetTextExtentPointI(d->dc, &gi, 1, &sz); if (adv) { *adv = (float)sz.cx; return true; } o->AdvanceX = (float)sz.cx;
        TEXTMETRICW t; GetTextMetricsW(d->dc, &t); const int P = 4 + t.tmHeight / 4; int W = sz.cx + P * 2, H = t.tmHeight + 4; d->canvas(W, H); RECT rc{0, 0, W, H}; ExtTextOutW(d->dc, P, 2, ETO_OPAQUE | ETO_GLYPH_INDEX, &rc, (LPCWSTR)&gi, 1, nullptr); GdiFlush();
        int x0 = W, x1 = -1, y0 = H, y1 = -1; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (d->bits[y * d->bw + x] & 0xffffff) { x0 = min(x0, x); x1 = max(x1, x); y0 = min(y0, y); y1 = max(y1, y); } if (x1 < 0) return true;
        int w = x1 - x0 + 1, h = y1 - y0 + 1; auto pid = ImFontAtlasPackAddRect(at, w, h); if (pid == ImFontAtlasRectId_Invalid) return false; auto r = ImFontAtlasPackGetRect(at, pid); vector<uint32_t> out(size_t(w) * h); for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { uint32_t p = d->bits[(y0 + y) * d->bw + x0 + x]; out[y * w + x] = IM_COL32((p >> 16) & 255, (p >> 8) & 255, p & 255, 255); }
        o->X0 = float(x0 - P); o->Y0 = b->Ascent - t.tmAscent + (y0 - 2); o->X1 = o->X0 + w; o->Y1 = o->Y0 + h; o->Visible = true; o->PackId = pid; ImFontAtlasBakedSetFontGlyphBitmap(at, b, s, o, r, (const unsigned char*)out.data(), ImTextureFormat_RGBA32, w * 4); return true;
    };
    return &l;
}
ImFont* winFontAdd(bool bold, ImFont* merge) { ImFontConfig c; c.FontLoader = loader(); c.FontLoaderFlags = bold ? 1 : 0; c.SizePixels = 15; c.MergeMode = merge != nullptr; c.DstFont = merge; c.PixelSnapH = true; strcpy(c.Name, bold ? "win-bold" : "win"); return ImGui::GetIO().Fonts->AddFont(&c); }
