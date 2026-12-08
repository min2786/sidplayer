#include "winfont.h"
#include "imgui.h"
#include "imgui_internal.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>
using namespace std;
static const wchar_t* FACES[] = {L"Malgun Gothic", L"NanumGothic"};
static const wchar_t* face() {
    static const wchar_t* f = [] { HDC dc = GetDC(nullptr); const wchar_t* r = nullptr; for (auto n : FACES) { LOGFONTW l{}; l.lfCharSet = DEFAULT_CHARSET; wcscpy(l.lfFaceName, n); bool ok = false; EnumFontFamiliesExW(dc, &l, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *(bool*)p = true; return 0; }, (LPARAM)&ok, 0); if (ok && !r) r = n; } ReleaseDC(nullptr, dc); return r; }();
    return f;
}
bool winFontReady() { return face(); }
struct Src { HDC dc; bool bold; map<int, HFONT> fonts; HFONT get(int em) { auto& f = fonts[em]; if (!f) f = CreateFontW(-em, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, 0, ANTIALIASED_QUALITY, 0, face()); return f; } };
static int emOf(const ImFontBaked* b) { return max(12, int(lround(b->Size - 2))); }
static const ImFontLoader* loader() {
    static ImFontLoader l; if (l.Name) return &l; l.Name = "windows";
    l.FontSrcInit = [](ImFontAtlas*, ImFontConfig* s) { auto d = new Src{CreateCompatibleDC(nullptr), s->FontLoaderFlags == 1, {}}; SelectObject(d->dc, d->get(13)); s->FontLoaderData = d; return true; };
    l.FontSrcDestroy = [](ImFontAtlas*, ImFontConfig* s) { if (auto d = (Src*)s->FontLoaderData) { SelectObject(d->dc, GetStockObject(SYSTEM_FONT)); for (auto& f : d->fonts) DeleteObject(f.second); DeleteDC(d->dc); delete d; s->FontLoaderData = nullptr; } };
    l.FontSrcGetGlyphIndexFromCodepoint = [](ImFontAtlas*, ImFontConfig* s, ImWchar c) { wchar_t w = (wchar_t)c; WORD g = 0xffff; GetGlyphIndicesW(((Src*)s->FontLoaderData)->dc, &w, 1, &g, GGI_MARK_NONEXISTING_GLYPHS); return g == 0xffff ? 0 : (int)g; };
    l.FontSrcContainsGlyph = [](ImFontAtlas*, ImFontConfig*, int g) { return g > 0; };
    l.FontBakedInit = [](ImFontAtlas*, ImFontConfig* s, ImFontBaked* b, void*) { if (s->MergeMode) return true; auto d = (Src*)s->FontLoaderData; SelectObject(d->dc, d->get(emOf(b))); TEXTMETRICW t; GetTextMetricsW(d->dc, &t); b->Ascent = floorf((b->Size - t.tmHeight) / 2 + t.tmAscent + .5f); b->Descent = b->Ascent - b->Size; return true; };
    l.FontBakedLoadGlyph = [](ImFontAtlas* at, ImFontConfig* s, ImFontBaked* b, void*, int g, ImFontGlyph* o, float* adv) {
        auto d = (Src*)s->FontLoaderData; SelectObject(d->dc, d->get(emOf(b))); GLYPHMETRICS m{}; MAT2 id{{0, 1}, {0, 0}, {0, 0}, {0, 1}}; DWORD n = GetGlyphOutlineW(d->dc, g, GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX, &m, 0, nullptr, &id); if (n == GDI_ERROR) return false;
        if (adv) { *adv = m.gmCellIncX; return true; } o->AdvanceX = m.gmCellIncX; if (!n) return true;
        vector<BYTE> px(n); GetGlyphOutlineW(d->dc, g, GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX, &m, n, px.data(), &id); int w = m.gmBlackBoxX, h = m.gmBlackBoxY, pitch = (w + 3) & ~3; if (int(n) < pitch * h) return true;
        auto pid = ImFontAtlasPackAddRect(at, w, h); if (pid == ImFontAtlasRectId_Invalid) return false; auto r = ImFontAtlasPackGetRect(at, pid); vector<unsigned char> out(size_t(w) * h); for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) out[y * w + x] = (unsigned char)min(255.f, 255 * powf(px[y * pitch + x] / 64.f, .8f));
        o->X0 = (float)m.gmptGlyphOrigin.x; o->Y0 = b->Ascent - m.gmptGlyphOrigin.y; o->X1 = o->X0 + w; o->Y1 = o->Y0 + h; o->Visible = true; o->PackId = pid; ImFontAtlasBakedSetFontGlyphBitmap(at, b, s, o, r, out.data(), ImTextureFormat_Alpha8, w); return true;
    };
    return &l;
}
ImFont* winFontAdd(bool bold, ImFont* merge) { ImFontConfig c; c.FontLoader = loader(); c.FontLoaderFlags = bold ? 1 : 0; c.SizePixels = 15; c.MergeMode = merge != nullptr; c.DstFont = merge; c.PixelSnapH = true; strcpy(c.Name, bold ? "win-bold" : "win"); return ImGui::GetIO().Fonts->AddFont(&c); }
