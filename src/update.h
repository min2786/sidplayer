#pragma once
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
// GitHub 릴리즈에서 새 버전을 조회하고 내려받습니다.
class Updater {
public:
    enum State { Idle, Checking, Latest, Available, Downloading, Ready, Failed };
    ~Updater() { stop_ = true; if (th_.joinable()) th_.join(); }
    void check(std::function<void()> wake);
    void download(std::function<void()> wake);
    bool launch();  // 설치 프로그램 실행. 성공하면 프로그램을 끝내야 함
    std::string version() { std::lock_guard l(m_); return ver_; }
    std::string notes() { std::lock_guard l(m_); return notes_; }
    std::string error() { std::lock_guard l(m_); return err_; }
    std::atomic<State> state{Idle}; std::atomic<float> progress{0};
private:
    void fail(const char* e) { { std::lock_guard l(m_); err_ = e; } state = Failed; }
    std::thread th_; std::mutex m_; std::string ver_, notes_, url_, sha_, err_; std::wstring file_; std::atomic<bool> stop_{false};
};
