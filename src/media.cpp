#include "media.h"
#include "log.h"
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <d3d11.h>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
using namespace std;

string u8(const wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s;
}
wstring wide(const string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w;
}
double nowSec() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c); return double(c.QuadPart) / f.QuadPart;
}

// ---------------------------------------------------------------- 유사도
SimResult similarity(const uint8_t* a, const uint8_t* b, int w, int h, int stride, int bs) {
    const double C1 = 6.5025, C2 = 58.5225;
    double sum = 0, diff = 0; int n = 0, bad = 0; long long px = 0;
    for (int y = 0; y + bs <= h; y += bs)
        for (int x = 0; x + bs <= w; x += bs) {
            int sa = 0, sb = 0, d = 0; long long aa = 0, bb = 0, ab = 0;
            for (int j = 0; j < bs; j++) {
                const uint8_t *p = a + (y + j) * stride + x, *q = b + (y + j) * stride + x;
                for (int i = 0; i < bs; i++) { int u = p[i], v = q[i]; sa += u; sb += v; aa += u * u; bb += v * v; ab += u * v; d += abs(u - v); }
            }
            double N = bs * bs, ma = sa / N, mb = sb / N, va = aa / N - ma * ma, vb = bb / N - mb * mb, c = ab / N - ma * mb;
            double s = ((2 * ma * mb + C1) * (2 * c + C2)) / ((ma * ma + mb * mb + C1) * (va + vb + C2));
            sum += max(0.0, s); n++; diff += d; px += bs * bs; if (s < 0.5) bad++;
        }
    if (!n) return {};
    double md = diff / px / 255.0;
    SimResult r; r.pct = float(100 * (0.75 * sum / n + 0.25 * max(0.0, 1 - 5 * md))); r.badBlocks = float(bad) / n;
    return r;
}

// ---------------------------------------------------------------- 이미지
ImageDecoder::~ImageDecoder() {
    for (auto& c : ctx_) avcodec_free_context(&c.second);
    av_frame_free(&frame_); sws_freeContext(sws_); sws_freeContext(swsT_); sws_freeContext(swsG_);
}
AVCodecContext* ImageDecoder::ctx(int id, bool strict) {
    auto& c = ctx_[{id, strict}];
    if (!c) {
        const AVCodec* codec = avcodec_find_decoder((AVCodecID)id);
        if (!codec) return nullptr;
        c = avcodec_alloc_context3(codec);
        c->thread_count = 1; c->err_recognition = strict ? AV_EF_CRCCHECK | AV_EF_BITSTREAM | AV_EF_BUFFER | AV_EF_EXPLODE : 0;
        if (avcodec_open2(c, codec, nullptr) < 0) avcodec_free_context(&c);
    }
    return c;
}
const char* ImageDecoder::decode(const wstring& path, bool strict, AVFrame*& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "파일을 열 수 없음";
    LARGE_INTEGER sz{}; GetFileSizeEx(h, &sz);
    if (sz.QuadPart < 16 || sz.QuadPart > (1ll << 30)) { CloseHandle(h); return sz.QuadPart ? "파일이 너무 작거나 큼" : "빈 파일(0KB)"; }
    size_t n = (size_t)sz.QuadPart; buf_.resize(n + AV_INPUT_BUFFER_PADDING_SIZE);
    size_t got = 0; DWORD r = 0;
    while (got < n && ReadFile(h, buf_.data() + got, (DWORD)min<size_t>(n - got, 1 << 24), &r, nullptr) && r) got += r;
    CloseHandle(h);
    if (got < n) return "파일을 다 읽지 못함";
    memset(buf_.data() + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    const uint8_t* b = buf_.data(); int id;
    if (!memcmp(b, "\x89PNG", 4)) {
        id = AV_CODEC_ID_PNG;
        bool end = false; for (size_t i = n >= 64 ? n - 64 : 0; i + 4 <= n; i++) if (!memcmp(b + i, "IEND", 4)) end = true;
        if (!end) return "파일이 중간에 끊김";
    } else if (b[0] == 0xFF && b[1] == 0xD8) {
        id = AV_CODEC_ID_MJPEG;
        bool end = false; for (size_t i = n >= 4096 ? n - 4096 : 0; i + 2 <= n; i++) if (b[i] == 0xFF && b[i + 1] == 0xD9) end = true;
        if (!end) return "파일이 중간에 끊김";
    } else if (!memcmp(b, "II*\0", 4) || !memcmp(b, "MM\0*", 4)) id = AV_CODEC_ID_TIFF;
    else if (b[0] == 'B' && b[1] == 'M') id = AV_CODEC_ID_BMP;
    else if (!memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4)) id = AV_CODEC_ID_WEBP;
    else if (path.size() > 4 && !_wcsicmp(path.c_str() + path.size() - 4, L".tga")) id = AV_CODEC_ID_TARGA;
    else return "이미지 형식이 아님";
    AVCodecContext* c = ctx(id, strict);
    if (!c) return "지원하지 않는 형식";
    if (!frame_) frame_ = av_frame_alloc();
    AVPacket* p = av_packet_alloc(); p->data = buf_.data(); p->size = (int)n; p->flags = AV_PKT_FLAG_KEY;
    avcodec_flush_buffers(c);
    int e = avcodec_send_packet(c, p);
    if (e >= 0) { e = avcodec_receive_frame(c, frame_); if (e == AVERROR(EAGAIN)) { avcodec_send_packet(c, nullptr); e = avcodec_receive_frame(c, frame_); avcodec_flush_buffers(c); } }
    p->data = nullptr; p->size = 0; av_packet_free(&p);
    if (e < 0) return "이미지가 깨짐";
    if (strict && (frame_->decode_error_flags || (frame_->flags & AV_FRAME_FLAG_CORRUPT))) return "이미지가 깨짐";
    out = frame_; return nullptr;
}
static int srcCs(const AVFrame* f) {
    if (f->colorspace == AVCOL_SPC_BT709) return SWS_CS_ITU709;
    if (f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL) return SWS_CS_BT2020;
    if (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720 && f->color_range != AVCOL_RANGE_JPEG) return SWS_CS_ITU709;
    return SWS_CS_ITU601;
}
static AVPixelFormat normFmt(int f, bool& full) {
    switch (f) {
    case AV_PIX_FMT_YUVJ420P: full = true; return AV_PIX_FMT_YUV420P;
    case AV_PIX_FMT_YUVJ422P: full = true; return AV_PIX_FMT_YUV422P;
    case AV_PIX_FMT_YUVJ444P: full = true; return AV_PIX_FMT_YUV444P;
    case AV_PIX_FMT_YUVJ440P: full = true; return AV_PIX_FMT_YUV440P;
    default: return (AVPixelFormat)f;
    }
}
ImageP ImageDecoder::toImage(const AVFrame* f, bool half) {
    auto im = make_shared<Image>();
    im->fw = f->width; im->fh = f->height; im->half = half && f->width > 480;
    im->w = im->half ? (f->width + 1) / 2 : f->width; im->h = im->half ? (f->height + 1) / 2 : f->height;
    auto d = av_pix_fmt_desc_get((AVPixelFormat)f->format);
    im->alpha = d && ((d->flags & AV_PIX_FMT_FLAG_ALPHA) || f->format == AV_PIX_FMT_PAL8);
    bool full = f->color_range == AVCOL_RANGE_JPEG;
    AVPixelFormat sf = normFmt(f->format, full);
    sws_ = sws_getCachedContext(sws_, f->width, f->height, sf, im->w, im->h, AV_PIX_FMT_BGRA, im->half ? SWS_AREA : SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws_) return nullptr;
    if (d && !(d->flags & AV_PIX_FMT_FLAG_RGB)) sws_setColorspaceDetails(sws_, sws_getCoefficients(srcCs(f)), full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    im->px.resize(size_t(im->w) * im->h * 4 + 64);
    uint8_t* dst[4] = {im->px.data()}; int ls[4] = {im->w * 4};
    sws_scale(sws_, f->data, f->linesize, 0, f->height, dst, ls);
    if (im->alpha) { bool any = false; for (size_t i = 3, e = size_t(im->w) * im->h * 4; i < e; i += 4) if (im->px[i] != 255) { any = true; break; } im->alpha = any; }
    return im;
}
ImageP ImageDecoder::toYuv(const AVFrame* f) {
    bool nv = f->format == AV_PIX_FMT_NV12, i420 = f->format == AV_PIX_FMT_YUV420P || f->format == AV_PIX_FMT_YUVJ420P; if (!nv && !i420) return nullptr; int cs = srcCs(f); if (cs == SWS_CS_BT2020) return nullptr;
    auto im = make_shared<Image>(); im->yuv = true; im->w = im->fw = f->width; im->h = im->fh = f->height; im->full = f->format == AV_PIX_FMT_YUVJ420P || f->color_range == AVCOL_RANGE_JPEG; im->bt709 = cs == SWS_CS_ITU709;
    int w = im->w, h = im->h, cw = (w + 1) / 2, ch = (h + 1) / 2; im->px.resize(size_t(w) * h + size_t(cw) * 2 * ch); uint8_t* o = im->px.data();
    for (int y = 0; y < h; y++) memcpy(o + size_t(y) * w, f->data[0] + (ptrdiff_t)y * f->linesize[0], w); o += size_t(w) * h;
    for (int y = 0; y < ch; y++, o += cw * 2) if (nv) memcpy(o, f->data[1] + (ptrdiff_t)y * f->linesize[1], cw * 2); else { auto u = f->data[1] + (ptrdiff_t)y * f->linesize[1], v = f->data[2] + (ptrdiff_t)y * f->linesize[2]; for (int x = 0; x < cw; x++) { o[x * 2] = u[x]; o[x * 2 + 1] = v[x]; } }
    return im;
}
ImageP ImageDecoder::scaled(const Image& im, int w, int h) {
    auto t = make_shared<Image>(); t->w = w; t->h = h; t->fw = im.fw; t->fh = im.fh; t->px.resize(size_t(w) * h * 4 + 64);
    swsT_ = sws_getCachedContext(swsT_, im.w, im.h, AV_PIX_FMT_BGRA, w, h, AV_PIX_FMT_BGRA, SWS_AREA, nullptr, nullptr, nullptr);
    const uint8_t* s[4] = {im.px.data()}; int sl[4] = {im.w * 4}; uint8_t* d[4] = {t->px.data()}; int dl[4] = {w * 4};
    if (swsT_) sws_scale(swsT_, s, sl, 0, im.h, d, dl);
    for (size_t i = 3; i < size_t(w) * h * 4; i += 4) t->px[i] = 255;
    return t;
}
Sig ImageDecoder::gray(const Image& im, int w, int h) {
    Sig g(size_t(w) * h + 64);
    swsG_ = sws_getCachedContext(swsG_, im.w, im.h, AV_PIX_FMT_BGR0, w, h, AV_PIX_FMT_GRAY8, SWS_AREA, nullptr, nullptr, nullptr);
    const uint8_t* s[4] = {im.px.data()}; int sl[4] = {im.w * 4}; uint8_t* d[4] = {g.data()}; int dl[4] = {w};
    if (swsG_) sws_scale(swsG_, s, sl, 0, im.h, d, dl);
    g.resize(size_t(w) * h); return g;
}
static ImageP yuvThumb(const Image& im) {
    auto t = make_shared<Image>(); int W = THUMBW, H = max(2, int(THUMBW * (double)im.fh / im.fw + .5)), cw = (im.w + 1) / 2; t->w = W; t->h = H; t->fw = im.fw; t->fh = im.fh; t->px.resize(size_t(W) * H * 4); const uint8_t *Y = im.px.data(), *C = Y + size_t(im.w) * im.h; int sx = max(1, im.w / W), sy = max(1, im.h / H);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        int px = int((long long)x * im.w / W), py = int((long long)y * im.h / H), qx = min(im.w - 1, px + sx / 2), qy = min(im.h - 1, py + sy / 2); int l = (Y[size_t(py) * im.w + px] + Y[size_t(py) * im.w + qx] + Y[size_t(qy) * im.w + px] + Y[size_t(qy) * im.w + qx] + 2) / 4; auto c = C + size_t(qy / 2) * cw * 2 + qx / 2 * 2;
        float yy = im.full ? l : (l - 16) * 1.164f, u = c[0] - 128.f, v = c[1] - 128.f; if (!im.full) { u *= 1.138f; v *= 1.138f; } float R = im.bt709 ? yy + 1.5748f * v : yy + 1.402f * v, G = im.bt709 ? yy - .1873f * u - .4681f * v : yy - .3441f * u - .7141f * v, B = im.bt709 ? yy + 1.8556f * u : yy + 1.772f * u; auto o = &t->px[(size_t(y) * W + x) * 4]; auto cl = [](float f) { return (uint8_t)clamp(f, 0.f, 255.f); }; o[0] = cl(B); o[1] = cl(G); o[2] = cl(R); o[3] = 255;
    }
    return t;
}
ImageP yuvToBgra(const Image& im) {
    auto o = make_shared<Image>(); o->w = o->fw = im.w; o->h = o->fh = im.h; o->px.resize(size_t(im.w) * im.h * 4 + 64); const uint8_t *Y = im.px.data(), *C = Y + size_t(im.w) * im.h; int cw = (im.w + 1) / 2;
    SwsContext* c = sws_getContext(im.w, im.h, AV_PIX_FMT_NV12, im.w, im.h, AV_PIX_FMT_BGRA, SWS_BILINEAR, nullptr, nullptr, nullptr); if (!c) return nullptr; sws_setColorspaceDetails(c, sws_getCoefficients(im.bt709 ? SWS_CS_ITU709 : SWS_CS_ITU601), im.full, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    const uint8_t* s[4] = {Y, C}; int sl[4] = {im.w, cw * 2}; uint8_t* d[4] = {o->px.data()}; int dl[4] = {im.w * 4}; sws_scale(c, s, sl, 0, im.h, d, dl); sws_freeContext(c); return o;
}
static Sig yuvSig(const Image& im) {
    Sig g(SIGW * SIGH); for (int y = 0; y < SIGH; y++) for (int x = 0; x < SIGW; x++) { int s = 0; for (int j = 0; j < 8; j++) for (int i = 0; i < 8; i++) s += im.px[size_t((y * 8 + j) * (long long)im.h / (SIGH * 8)) * im.w + (x * 8 + i) * (long long)im.w / (SIGW * 8)]; g[y * SIGW + x] = uint8_t(s / 64); } return g;
}
static ImageP makeThumb(ImageDecoder& d, const Image& im) { return d.scaled(im, THUMBW, max(2, int(THUMBW * (double)im.fh / im.fw + .5))); }

// ---------------------------------------------------------------- 프레임 보관함
void Loader::start(int n, function<void()> wake) { wake_ = wake; for (int i = 0; i < n; i++) th_.emplace_back([this] { run(); }); }
void Loader::stop() { { lock_guard l(m_); stop_ = true; } cv_.notify_all(); for (auto& t : th_) t.join(); th_.clear(); }
void Loader::setWants(vector<Job>&& j) {
    { lock_guard l(m_); wants_ = std::move(j); scan_ = 0; gen_++; rank_.clear(); int r = 0; for (auto& w : wants_) if (!w.thumbOnly) rank_.try_emplace(w.key, r++); }
    cv_.notify_all();
}
void Loader::setPolicy(size_t limit, int active, bool idle) {
    { lock_guard l(m_); limit_ = limit; active_ = active; idle_ = idle; while (total_ > limit_ && cache_.size() > 2) put(0, nullptr); }
    cv_.notify_all();
}
ImageP Loader::get(uint64_t k) { lock_guard l(m_); auto i = cache_.find(k); if (i == cache_.end()) return nullptr; i->second.use = ++use_; return i->second.im; }
bool Loader::has(uint64_t k, bool full) { lock_guard l(m_); auto i = cache_.find(k); return i != cache_.end() && (!full || !i->second.im->half); }
ImageP Loader::thumb(uint64_t k) { lock_guard l(m_); auto i = thumbs_.find(k); if (i == thumbs_.end()) return nullptr; i->second.use = ++use_; return i->second.im; }
size_t Loader::count() { lock_guard l(m_); return cache_.size(); }
// m_ 잠근 상태에서 호출. im이 비어 있으면 하나 비우기만 함
void Loader::put(uint64_t k, ImageP im) {
    if (im) {
        auto& e = cache_[k]; if (e.im) total_ -= e.im->px.size();
        e.im = im; e.use = ++use_; total_ += im->px.size();
    }
    while ((!im || total_ > limit_) && cache_.size() > 2) {
        auto victim = cache_.end(); int best = -1; uint64_t old = ~0ull; bool un = false;
        for (auto i = cache_.begin(); i != cache_.end(); ++i) {
            if (im && i->first == k) continue;
            auto r = rank_.find(i->first);
            if (r == rank_.end()) { if (!un || i->second.use < old) { un = true; old = i->second.use; victim = i; } }
            else if (!un && r->second > best && r->second > 0) { best = r->second; victim = i; }
        }
        if (victim == cache_.end()) break;
        total_ -= victim->second.im->px.size(); cache_.erase(victim);
        if (!im) break;
    }
}
static void trimThumbs(auto& t) {
    if (t.size() <= 420) return;
    vector<pair<uint64_t, uint64_t>> v; for (auto& e : t) v.push_back({e.second.use, e.first});
    nth_element(v.begin(), v.begin() + 60, v.end()); for (int i = 0; i < 60; i++) t.erase(v[i].second);
}
void Loader::insert(uint64_t k, ImageP im, Sig sig, ImageP th) {
    { lock_guard l(m_); int w = im->fw, h = im->fh; bool a = im->alpha; put(k, im); if (th) { thumbs_[k] = {th, ++use_}; trimThumbs(thumbs_); } results_.push_back({k, nullptr, w, h, a, std::move(sig)}); }
}
void Loader::invalidate(uint64_t k) {
    lock_guard l(m_); auto i = cache_.find(k); if (i != cache_.end()) { total_ -= i->second.im->px.size(); cache_.erase(i); }
    thumbs_.erase(k); failed_.erase(k);
}
void Loader::dropItem(uint32_t uid) {
    lock_guard l(m_);
    for (auto i = cache_.begin(); i != cache_.end();) if (i->first >> 32 == uid) { total_ -= i->second.im->px.size(); i = cache_.erase(i); } else ++i;
    erase_if(thumbs_, [&](auto& e) { return e.first >> 32 == uid; }); erase_if(failed_, [&](auto k) { return k >> 32 == uid; });
}
void Loader::clear() { lock_guard l(m_); cache_.clear(); thumbs_.clear(); failed_.clear(); wants_.clear(); rank_.clear(); total_ = 0; }
vector<LoadResult> Loader::drain() { lock_guard l(m_); return std::move(results_); }
void Loader::run() {
    ImageDecoder dec; bool idle = false;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    unique_lock l(m_);
    while (!stop_) {
        Job job; bool found = false;
        if (running_ < active_)
            for (; scan_ < wants_.size(); scan_++) {
                auto& w = wants_[scan_];
                if (w.path.empty() || inflight_.count(w.key) || failed_.count(w.key)) continue;
                if (w.thumbOnly) { if (thumbs_.count(w.key)) continue; }
                else { auto c = cache_.find(w.key); if (c != cache_.end() && (w.half || !c->second.im->half)) continue; }
                job = w; found = true; scan_++; break;
            }
        if (!found) { cv_.wait(l); continue; }
        inflight_.insert(job.key); running_++;
        l.unlock();
        if (idle != idle_) { idle = idle_; SetThreadPriority(GetCurrentThread(), idle ? THREAD_PRIORITY_IDLE : THREAD_PRIORITY_BELOW_NORMAL); }
        AVFrame* f = nullptr; const char* err = dec.decode(job.path, false, f);
        ImageP im, th; Sig sig;
        if (!err) { im = dec.toImage(f, job.half || job.thumbOnly); av_frame_unref(f); if (!im) err = "이미지를 변환할 수 없음"; }
        if (im) { th = makeThumb(dec, *im); sig = dec.gray(*im, SIGW, SIGH); }
        l.lock();
        running_--; inflight_.erase(job.key);
        if (im) {
            if (!job.thumbOnly) { auto c = cache_.find(job.key); if (c == cache_.end() || c->second.im->half || !im->half) put(job.key, im); }
            thumbs_[job.key] = {th, ++use_}; trimThumbs(thumbs_);
            results_.push_back({job.key, nullptr, im->fw, im->fh, im->alpha, std::move(sig)});
        } else { failed_.insert(job.key); results_.push_back({job.key, err, 0, 0, false, {}}); }
        cv_.notify_one();
        l.unlock(); wake_(); l.lock();
    }
}

// ---------------------------------------------------------------- 검수·분석
void Scan::cancel() { stop_ = true; for (auto& t : th_) t.join(); th_.clear(); stop_ = false; alive_ = 0; }
vector<ScanResult> Scan::drain() { lock_guard l(m_); return std::move(res_); }
void Scan::start(vector<ScanFrame> f, bool strict, bool sim, bool precise, int threads, function<void()> wake) {
    cancel(); f_ = std::move(f); total = (int)f_.size(); done = 0; block_ = 0; isSim = sim; isInspect = strict; { lock_guard l(m_); res_.clear(); }
    alive_ = threads;
    for (int t = 0; t < threads; t++) th_.emplace_back([=, this] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        ImageDecoder dec; const int B = 32; int b; double last = 0;
        while (!stop_ && (b = block_++) * B < total) {
            Sig prev; int pw = 0, ph = 0;
            for (int i = b * B - (b && sim && !f_[b * B].first); i < min(total, (b + 1) * B) && !stop_; i++) {
                auto& s = f_[i]; ScanResult r{s.uid, s.num}; AVFrame* fr = nullptr;
                r.err = dec.decode(s.path, strict, fr);
                if (!r.err) {
                    r.w = fr->width; r.h = fr->height;
                    if (sim) {
                        ImageP im = dec.toImage(fr, !precise);
                        if (im) {
                            int w = precise ? im->w : SIGW, h = precise ? im->h : SIGH;
                            Sig g = dec.gray(*im, w, h);
                            if (!s.first && !prev.empty() && pw == w && ph == h) { r.sim = similarity(prev.data(), g.data(), w, h, w, precise ? 8 : 6); r.hasSim = true; }
                            if (!precise) r.sig = g;
                            prev = std::move(g); pw = w; ph = h;
                        }
                    }
                    av_frame_unref(fr);
                } else prev.clear();
                if (i >= b * B) { { lock_guard l(m_); res_.push_back(std::move(r)); } done++; }
                if (nowSec() - last > 0.1) { last = nowSec(); wake(); }
            }
        }
        alive_--; wake();
    });
}

// ---------------------------------------------------------------- 동영상
static bool openFmt(const wstring& p, AVFormatContext*& f) {
    if (avformat_open_input(&f, u8(p).c_str(), nullptr, nullptr) < 0) return false;
    if (avformat_find_stream_info(f, nullptr) < 0) { avformat_close_input(&f); return false; }
    return true;
}
VideoInfo probeVideo(const wstring& p) {
    VideoInfo v; AVFormatContext* f = nullptr; if (!openFmt(p, f)) return v;
    const AVCodec* c = nullptr; int s = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, &c, 0);
    if (s >= 0 && c) {
        auto st = f->streams[s]; v.w = st->codecpar->width; v.h = st->codecpar->height;
        AVRational r = st->avg_frame_rate.num ? st->avg_frame_rate : st->r_frame_rate; v.fps = r.num && r.den ? av_q2d(r) : 30; if (v.fps < 1 || v.fps > 480) v.fps = 30;
        v.dur = st->duration > 0 ? st->duration * av_q2d(st->time_base) : f->duration > 0 ? f->duration / 1e6 : 0;
        v.frames = st->nb_frames > 0 ? (int)st->nb_frames : max(1, (int)llround(v.dur * v.fps));
        const AVCodec* ac = nullptr; v.audio = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, s, &ac, 0) >= 0 && ac;
        v.ok = v.w > 0 && v.h > 0;
    }
    avformat_close_input(&f); return v;
}
static AVPixelFormat pickHw(AVCodecContext* c, const AVPixelFormat* f) {
    for (auto p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == AV_PIX_FMT_D3D11 && c->hw_device_ctx) return *p;
    for (auto p = f; *p != AV_PIX_FMT_NONE; p++) if (!(av_pix_fmt_desc_get(*p)->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    return AV_PIX_FMT_NONE;
}
void* videoDevice = nullptr;
Video::Video(const wstring& p, uint32_t u, const VideoInfo& i, Loader& l, bool hw, function<void()> w) : frames(i.frames), uid(u), path_(p), info_(i), loader_(l), hw_(hw), wake_(w) { th_ = thread([this] { run(); }); }
Video::~Video() { { lock_guard l(m_); stop_ = true; } cv_.notify_all(); th_.join(); close(); }
void Video::close() { avcodec_free_context(&dec_); avformat_close_input(&fmt_); av_buffer_unref(&hwdev_); }
bool Video::open(bool hw) {
    close(); if (!openFmt(path_, fmt_)) return false;
    const AVCodec* c = nullptr; vs_ = av_find_best_stream(fmt_, AVMEDIA_TYPE_VIDEO, -1, -1, &c, 0); if (vs_ < 0 || !c) return false;
    auto st = fmt_->streams[vs_]; tb_ = av_q2d(st->time_base); start_ = st->start_time != AV_NOPTS_VALUE ? st->start_time * tb_ : 0;
    for (unsigned i = 0; i < fmt_->nb_streams; i++) if ((int)i != vs_) fmt_->streams[i]->discard = AVDISCARD_ALL;
    dec_ = avcodec_alloc_context3(c); avcodec_parameters_to_context(dec_, st->codecpar); dec_->pkt_timebase = st->time_base;
    dec_->thread_count = min(4, max(1, (int)thread::hardware_concurrency() / 2)); dec_->get_format = pickHw;
    if (hw && videoDevice && (hwdev_ = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA))) {
        auto h = (AVD3D11VADeviceContext*)((AVHWDeviceContext*)hwdev_->data)->hwctx; h->device = (ID3D11Device*)videoDevice; h->device->AddRef(); if (av_hwdevice_ctx_init(hwdev_) < 0) av_buffer_unref(&hwdev_);
    }
    if (hwdev_) { dec_->thread_count = 1; dec_->hw_device_ctx = av_buffer_ref(hwdev_); dec_->extra_hw_frames = 4; }
    int e = avcodec_open2(dec_, c, nullptr); logLine(e >= 0 ? LogInfo : LogError, string("동영상 디코더 ") + c->name + (hwdev_ ? ", 그래픽카드 가속 시도" : ", CPU") + (e >= 0 ? "" : " 열기 실패")); return e >= 0;
}
void Video::target(int idx, bool playing, int dir, int ahead) {
    { lock_guard l(m_); if (idx == tgt_ && playing == playing_ && dir == dir_ && ahead == ahead_) return; tgt_ = idx; playing_ = playing; dir_ = dir; ahead_ = ahead; dirty_ = true; } cv_.notify_all();
}
bool Video::seek(int idx) {
    int64_t ts = llround((idx / info_.fps + start_) / tb_);
    int e = av_seek_frame(fmt_, vs_, ts, AVSEEK_FLAG_BACKWARD);
    if (e < 0) e = av_seek_frame(fmt_, vs_, 0, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
    avcodec_flush_buffers(dec_); return e >= 0;
}
void Video::run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (!open(hw_) && !open(false)) { failed = true; wake_(); return; }
    ImageDecoder conv; AVPacket* pk = av_packet_alloc(); AVFrame *fr = av_frame_alloc(), *sw = av_frame_alloc();
    int pos = -1, sought = -1, keep = 0, firstAfterSeek = 0, errs = 0; bool eof = false, seeked = true; ImageP prev;
    while (true) {
        int tgt, dir, ahead; bool playing;
        {
            unique_lock l(m_);
            while (!stop_) {
                bool need = !loader_.has(makeKey(uid, tgt_)), more = !eof && (playing_ || (pos >= tgt_ && sought < 0)) && pos < tgt_ + ahead_ && pos < frames - 1;
                if (dirty_ || need || more) { if (!need && !more) { dirty_ = false; cv_.wait(l); continue; } break; }
                cv_.wait_for(l, chrono::milliseconds(500));
            }
            if (stop_) break;
            dirty_ = false; tgt = tgt_; dir = dir_; ahead = ahead_; playing = playing_;
        }
        (void)ahead;
        if (!loader_.has(makeKey(uid, tgt)) && !(sought >= 0 && !eof && pos < tgt && tgt >= sought && tgt < sought + 48) && (eof || pos < 0 || tgt <= pos || tgt > pos + 48)) {
            int from = dir < 0 ? max(0, tgt - 12) : tgt; if (eof && tgt > frames - 1) { tgt = frames - 1; from = min(from, tgt); lock_guard l(m_); tgt_ = tgt; }
            if (!(pos < 0 && seeked && from < 2 && !eof)) seek(from);
            pos = -1; sought = tgt; keep = from; eof = false; seeked = true; firstAfterSeek = from; prev = nullptr; errs = 0;
        } else if (tgt > pos) keep = min(keep, tgt) > pos ? keep : playing ? tgt : min(tgt, pos + 1);
        // 한 프레임 디코딩
        int e = avcodec_receive_frame(dec_, fr);
        if (e == AVERROR(EAGAIN)) {
            int r = av_read_frame(fmt_, pk);
            if (r < 0) avcodec_send_packet(dec_, nullptr);
            else { if (pk->stream_index == vs_ && avcodec_send_packet(dec_, pk) < 0 && ++errs > 200) { failed = true; wake_(); break; } av_packet_unref(pk); }
            continue;
        }
        if (e < 0) {
            if (e != AVERROR_EOF && hwdev_) { logLine(LogWarn, "그래픽카드 가속 오류 → CPU로 바꿉니다."); if (!open(false)) { failed = true; wake_(); break; } pos = -1; seeked = true; seek(tgt); keep = tgt; continue; }
            eof = true;
            if (pos >= 0 && pos < frames - 1) { frames = pos + 1; }
            if (pos < 0 && firstAfterSeek > 0) { // 끝을 지나 찾은 경우
                int back = max(0, firstAfterSeek - 60); frames = max(1, min<int>(frames, firstAfterSeek)); avcodec_flush_buffers(dec_); seek(back); firstAfterSeek = back; keep = back; eof = false; lock_guard l(m_); tgt_ = min(tgt_, frames - 1); continue;
            }
            { lock_guard l(m_); if (tgt_ > frames - 1) tgt_ = frames - 1; }
            if (pos < 0) { failed = true; wake_(); break; }
            wake_(); continue;
        }
        int64_t pts = fr->best_effort_timestamp; int idx = pts == AV_NOPTS_VALUE ? pos + 1 : (int)llround((pts * tb_ - start_) * info_.fps);
        if (idx < 0) idx = 0; if (pos >= 0 && idx <= pos) idx = pos + 1;
        if (pos < 0 && idx > firstAfterSeek && firstAfterSeek > 0) { // 목표보다 뒤에서 시작 → 더 앞에서 다시
            int back = max(0, firstAfterSeek - 120); if (back < firstAfterSeek) { av_frame_unref(fr); seek(back); firstAfterSeek = back; continue; }
        }
        if (idx >= keep || idx >= tgt) {
            AVFrame* src = fr;
            if (fr->format == AV_PIX_FMT_D3D11) {
                hwUsed = true;
                if (av_hwframe_transfer_data(sw, fr, 0) < 0) { av_frame_unref(fr); logLine(LogWarn, "그래픽카드 가속 오류 → CPU로 바꿉니다."); if (!open(false)) { failed = true; wake_(); break; } hwUsed = false; pos = -1; seek(tgt); continue; }
                sw->colorspace = fr->colorspace; sw->color_range = fr->color_range; src = sw;
            }
            ImageP im = conv.toYuv(src); if (!im) im = conv.toImage(src, false);
            if (im) {
                if (dec_->codec_id == AV_CODEC_ID_H264 || dec_->codec_id == AV_CODEC_ID_HEVC) im->alpha = false;
                Sig sig; if (sigs) sig = im->yuv ? yuvSig(*im) : conv.gray(*im, SIGW, SIGH); ImageP th = im->yuv ? yuvThumb(*im) : makeThumb(conv, *im);
                for (int g = max(pos + 1, idx - 4); pos >= 0 && g < idx; g++) if (prev && g >= keep) loader_.insert(makeKey(uid, g), prev, {}, nullptr);
                if (idx > tgt && !loader_.has(makeKey(uid, tgt)) && (pos < tgt)) loader_.insert(makeKey(uid, tgt), prev ? prev : im, {}, nullptr);
                loader_.insert(makeKey(uid, idx), im, std::move(sig), th); prev = im; errs = 0;
            }
            av_frame_unref(sw); wake_();
        }
        pos = idx; if (pos >= sought) sought = -1; seeked = false; av_frame_unref(fr);
    }
    av_packet_free(&pk); av_frame_free(&fr); av_frame_free(&sw);
}

// ---------------------------------------------------------------- 소리
void Audio::start(const wstring& p, double t) { stop(); stop_ = false; state_ = 0; written_ = 0; t0_ = t; th_ = thread([this, p, t] { run(p, t); }); }
void Audio::stop() { stop_ = true; if (th_.joinable()) th_.join(); state_ = 0; }
double Audio::clock() {
    if (state_ == 2) return -2; if (state_ == 0) return -1;
    lock_guard l(m_); if (!wo_) return -2;
    MMTIME mt{}; mt.wType = TIME_SAMPLES; if (waveOutGetPosition(wo_, &mt, sizeof mt)) return -2;
    double s = mt.wType == TIME_BYTES ? mt.u.cb / 4.0 : mt.wType == TIME_MS ? mt.u.ms * 48.0 : mt.u.sample;
    if (state_ == 3 && s >= written_ - 480) return -2;
    return t0_ + s / 48000.0;
}
void Audio::run(wstring path, double t) {
    AVFormatContext* f = nullptr; AVCodecContext* d = nullptr; SwrContext* sw = nullptr; const AVCodec* c = nullptr; int as = -1;
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); const int NB = 12, BS = 960 * 4; vector<vector<char>> bufs(NB, vector<char>(BS)); vector<WAVEHDR> hd(NB);
    WAVEFORMATEX wf{WAVE_FORMAT_PCM, 2, 48000, 48000 * 4, 4, 16, 0}; HWAVEOUT wo = nullptr;
    bool ok = openFmt(path, f) && (as = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, &c, 0)) >= 0 && c;
    if (ok) {
        for (unsigned i = 0; i < f->nb_streams; i++) if ((int)i != as) f->streams[i]->discard = AVDISCARD_ALL;
        d = avcodec_alloc_context3(c); avcodec_parameters_to_context(d, f->streams[as]->codecpar); d->pkt_timebase = f->streams[as]->time_base;
        ok = avcodec_open2(d, c, nullptr) >= 0;
    }
    if (ok) ok = waveOutOpen(&wo, WAVE_MAPPER, &wf, (DWORD_PTR)ev, 0, CALLBACK_EVENT) == MMSYSERR_NOERROR;
    if (!ok) { state_ = 2; logLine(LogWarn, "소리를 열지 못함"); }
    else {
        double tb = av_q2d(f->streams[as]->time_base), st = f->streams[as]->start_time != AV_NOPTS_VALUE ? f->streams[as]->start_time * tb : 0;
        av_seek_frame(f, as, (int64_t)((t + st) / tb), AVSEEK_FLAG_BACKWARD);
        for (int i = 0; i < NB; i++) { hd[i].lpData = bufs[i].data(); hd[i].dwBufferLength = BS; waveOutPrepareHeader(wo, &hd[i], sizeof(WAVEHDR)); hd[i].dwFlags |= WHDR_DONE; }
        waveOutPause(wo); { lock_guard l(m_); wo_ = wo; }
        AVPacket* p = av_packet_alloc(); AVFrame* fr = av_frame_alloc(); deque<int16_t> q; bool eof = false, started = false; int out = 0; double first = -1;
        while (!stop_) {
            while (!eof && q.size() < 960 * 2 && !stop_) {
                int e = avcodec_receive_frame(d, fr);
                if (e == AVERROR(EAGAIN)) { int r = av_read_frame(f, p); if (r < 0) avcodec_send_packet(d, nullptr); else { if (p->stream_index == as) avcodec_send_packet(d, p); av_packet_unref(p); } continue; }
                if (e < 0) { eof = true; break; }
                if (!sw) { AVChannelLayout o = AV_CHANNEL_LAYOUT_STEREO; if (fr->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&fr->ch_layout, fr->ch_layout.nb_channels); swr_alloc_set_opts2(&sw, &o, AV_SAMPLE_FMT_S16, 48000, &fr->ch_layout, (AVSampleFormat)fr->format, fr->sample_rate, 0, nullptr); if (!sw || swr_init(sw) < 0) { eof = true; break; } }
                vector<int16_t> tmp((size_t)(swr_get_out_samples(sw, fr->nb_samples) + 64) * 2); uint8_t* o[1] = {(uint8_t*)tmp.data()};
                int n = swr_convert(sw, o, (int)tmp.size() / 2, (const uint8_t**)fr->extended_data, fr->nb_samples);
                double ft = fr->best_effort_timestamp == AV_NOPTS_VALUE ? -1 : fr->best_effort_timestamp * tb - st; int skip = 0;
                if (first < 0) { if (ft >= 0 && ft < t) { skip = min(n, (int)((t - ft) * 48000)); } if (skip < n) { first = ft; if (ft > t) for (int z = 0; z < min(48000 * 5, (int)((ft - t) * 48000)); z++) { q.push_back(0); q.push_back(0); } } }
                for (int i = skip * 2; i < n * 2; i++) q.push_back(tmp[i]);
                av_frame_unref(fr);
            }
            if (q.empty() && eof) { if (!started) { waveOutRestart(wo); } state_ = 3; bool busy = false; for (auto& h : hd) if (!(h.dwFlags & WHDR_DONE)) busy = true; if (!busy) break; WaitForSingleObject(ev, 50); continue; }
            WAVEHDR* h = nullptr; for (auto& x : hd) if (x.dwFlags & WHDR_DONE) { h = &x; break; }
            if (!h) { if (!started) { waveOutRestart(wo); started = true; state_ = 1; } WaitForSingleObject(ev, 20); continue; }
            float v = volume; v *= v; auto o = (int16_t*)h->lpData; int n = min<int>(960 * 2, (int)q.size());
            for (int i = 0; i < 960 * 2; i++) o[i] = i < n ? (int16_t)(q[i] * v) : 0;
            q.erase(q.begin(), q.begin() + n); h->dwFlags &= ~WHDR_DONE; waveOutWrite(wo, h, sizeof(WAVEHDR)); written_ += 960;
            if (!started && ++out >= 4) { waveOutRestart(wo); started = true; state_ = 1; }
        }
        { lock_guard l(m_); wo_ = nullptr; }
        waveOutReset(wo); for (auto& h : hd) waveOutUnprepareHeader(wo, &h, sizeof(WAVEHDR)); waveOutClose(wo);
        av_packet_free(&p); av_frame_free(&fr); if (state_ != 3) state_ = 0; else state_ = 2;
    }
    swr_free(&sw); avcodec_free_context(&d); avformat_close_input(&f); CloseHandle(ev);
}
