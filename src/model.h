// 재생목록 항목(이미지 시퀀스 폴더 또는 동영상)
#pragma once
#include "media.h"
struct Fr { int num; std::wstring file; uint64_t mtime = 0, size = 0; bool bad = false; const char* why = ""; };
struct Item {
    uint32_t uid = 0; bool video = false, still = false; std::wstring path; std::string name; std::wstring prefix, ext; int step = 1;
    std::vector<Fr> fr; std::vector<int> play, miss; double fps = 30; int w = 0, h = 0; VideoInfo vi; bool alpha = false;
    std::unordered_map<int, Sig> sig; std::unordered_map<int, SimResult> sim; std::set<int> okay; bool simDirty = true; std::vector<int> suspects;
    bool acked = false; double grew = -1e9;
    int count() const { return video ? vi.frames : (int)play.size(); }
    int numAt(int k) const { return video ? k + 1 : fr[play[k]].num; }
    int indexOf(int num) const;        // 같은 번호, 없으면 가장 가까운 재생 위치
    std::wstring fileAt(int k) const { return video ? path : path + L"\\" + fr[play[k]].file; }
    uint64_t key(int k) const { return makeKey(uid, video ? k : fr[play[k]].num); }
    int bads() const { int n = 0; for (auto& f : fr) n += f.bad; return n; }
    void rebuild();
};
using ItemP = std::unique_ptr<Item>;
struct ListResult { std::vector<ItemP> items; int skippedElements = 0; };
ListResult openPath(const std::wstring& path, double seqFps);
bool isImage(const std::wstring& f); bool isVideo(const std::wstring& f);
// 폴더를 다시 읽어 이 항목에 해당하는 파일만
std::vector<Fr> listFrames(const std::wstring& dir, const std::wstring& prefix, const std::wstring& ext, bool still);
std::string rangeText(std::vector<int> v);
bool naturalLess(const std::wstring& a, const std::wstring& b);
