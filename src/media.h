// 이미지·동영상 읽기, 프레임 보관함(메모리 한도), 유사도 계산
#pragma once
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct AVFrame; struct AVCodecContext; struct AVPacket; struct SwsContext; struct AVFormatContext; struct AVBufferRef;

std::string u8(const std::wstring&);
std::wstring wide(const std::string&);
double nowSec();

struct Image { int w = 0, h = 0, fw = 0, fh = 0; bool half = false, alpha = false; bool yuv = false, full = false, bt709 = true; std::vector<uint8_t> px; };  // BGRA, 또는 yuv면 NV12(밝기 w×h 다음에 색 w/2×h/2)
using ImageP = std::shared_ptr<Image>;

constexpr int SIGW = 96, SIGH = 54, THUMBW = 192;
using Sig = std::vector<uint8_t>;                       // 96x54 흑백 축소본
struct SimResult { float pct = 100, badBlocks = 0; };   // 유사도 %, 크게 달라진 영역 비율
SimResult similarity(const uint8_t* a, const uint8_t* b, int w, int h, int stride, int block);

// 한 스레드가 하나씩 갖는 이미지 디코더
ImageP yuvToBgra(const Image& im);
class ImageDecoder {
public:
    ~ImageDecoder();
    // 성공하면 nullptr, 실패하면 이유(한글)
    const char* decode(const std::wstring& path, bool strict, AVFrame*& out);
    ImageP toImage(const AVFrame* f, bool half);
    ImageP toYuv(const AVFrame* f);   // 동영상용: 색 변환 없이 그대로(메모리 절반 이하). 안 되는 형식이면 nullptr
    ImageP scaled(const Image& im, int w, int h);
    Sig gray(const Image& im, int w, int h);
private:
    AVCodecContext* ctx(int codecId, bool strict);
    std::map<std::pair<int, bool>, AVCodecContext*> ctx_;
    AVFrame* frame_ = nullptr;
    SwsContext *sws_ = nullptr, *swsT_ = nullptr, *swsG_ = nullptr;
    std::vector<uint8_t> buf_;
};

inline uint64_t makeKey(uint32_t uid, int num) { return (uint64_t(uid) << 32) | uint32_t(num); }

struct Job { uint64_t key; std::wstring path; bool half = false, thumbOnly = false; };
struct LoadResult { uint64_t key; const char* err; int w, h; bool alpha; Sig sig; };

class Loader {
public:
    void start(int threads, std::function<void()> wake);
    void stop();
    void setWants(std::vector<Job>&& jobs);
    void setPolicy(size_t limit, int active, bool idle);
    ImageP get(uint64_t key);
    bool has(uint64_t key, bool needFull = false);
    ImageP thumb(uint64_t key);
    void insert(uint64_t key, ImageP im, Sig sig, ImageP thumb);
    void invalidate(uint64_t key);
    void dropItem(uint32_t uid);
    void clear();
    std::vector<LoadResult> drain();
    size_t bytes() { return total_; }
    size_t count();
private:
    struct Entry { ImageP im; uint64_t use; };
    void run();
    void put(uint64_t key, ImageP im);
    std::mutex m_; std::condition_variable cv_;
    std::vector<std::thread> th_;
    std::vector<Job> wants_; size_t scan_ = 0; uint64_t gen_ = 0;
    std::unordered_map<uint64_t, int> rank_;
    std::unordered_map<uint64_t, Entry> cache_;
    std::unordered_map<uint64_t, Entry> thumbs_;
    std::unordered_set<uint64_t> inflight_, failed_;
    std::vector<LoadResult> results_;
    std::atomic<size_t> total_{0}; size_t limit_ = 1u << 30; uint64_t use_ = 0;
    int active_ = 2, running_ = 0; std::atomic<bool> idle_{false}; bool stop_ = false;
    std::function<void()> wake_;
};

// 검수 / 유사성 전체 분석을 뒤에서 처리
struct ScanFrame { uint32_t uid; int num; std::wstring path; bool first; };
struct ScanResult { uint32_t uid; int num; const char* err = nullptr; int w = 0, h = 0; bool hasSim = false; SimResult sim; Sig sig; };
class Scan {
public:
    ~Scan() { cancel(); }
    void start(std::vector<ScanFrame> f, bool strict, bool sim, bool precise, int threads, std::function<void()> wake);
    void cancel();
    std::vector<ScanResult> drain();
    bool running() { return alive_ > 0; }
    std::atomic<int> done{0}; int total = 0; bool isSim = false, isInspect = false;
private:
    std::vector<ScanFrame> f_; std::vector<std::thread> th_; std::atomic<int> block_{0}, alive_{0}; std::atomic<bool> stop_{false};
    std::mutex m_; std::vector<ScanResult> res_;
};

struct VideoInfo { bool ok = false; int w = 0, h = 0, frames = 0; double fps = 0, dur = 0; bool audio = false; };
VideoInfo probeVideo(const std::wstring& path);

extern void* videoDevice;  // 화면에 쓰는 Direct3D 장치를 동영상 디코딩에도 같이 씀
class Video {
public:
    Video(const std::wstring& path, uint32_t uid, const VideoInfo& info, Loader& l, bool hw, std::function<void()> wake);
    ~Video();
    void target(int idx, bool playing, int dir, int ahead);
    std::atomic<int> frames; std::atomic<bool> failed{false}; std::atomic<bool> hwUsed{false}, sigs{false};
    const uint32_t uid;
private:
    void run(); bool open(bool hw); void close(); bool seek(int idx);
    std::wstring path_; VideoInfo info_; Loader& loader_; bool hw_; std::function<void()> wake_;
    std::thread th_; std::mutex m_; std::condition_variable cv_; bool stop_ = false, dirty_ = true;
    int tgt_ = 0, dir_ = 1, ahead_ = 6; bool playing_ = false;
    AVFormatContext* fmt_ = nullptr; AVCodecContext* dec_ = nullptr; AVBufferRef* hwdev_ = nullptr; int vs_ = -1; double tb_ = 0, start_ = 0;
};

class Audio {
public:
    ~Audio() { stop(); }
    void start(const std::wstring& path, double t);
    void stop();
    bool active() { return th_.joinable(); }
    // 지금 들리는 위치(초). 아직 준비 중이면 -1, 쓸 수 없으면 -2
    double clock();
    std::atomic<float> volume{0.7f};
private:
    void run(std::wstring path, double t);
    std::thread th_; std::atomic<bool> stop_{false}; std::atomic<int> state_{0}; std::atomic<double> t0_{0}; std::mutex m_; HWAVEOUT wo_ = nullptr; std::atomic<long long> written_{0};
};
