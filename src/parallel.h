// f(from, to) over 0 .. n on several threads
#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

template <class F> void ParallelRanges(size_t n, F f) {
    size_t k = std::clamp((size_t)std::thread::hardware_concurrency() / 2, (size_t)1, (size_t)12);
    if (n < 20000) k = 1;
    std::vector<std::thread> t;
    for (size_t i = 1; i < k; i++) t.emplace_back([=, &f] { f(n * i / k, n * (i + 1) / k); });
    f((size_t)0, n / k);
    for (auto& x : t) x.join();
}

// Short jobs within a frame: threads that stay. Run(n, f) calls f(0) .. f(n - 1), each once, and returns when all are done.
class FramePool {
public:
    static FramePool& Get() { static FramePool p; return p; }
    void Run(size_t n, const std::function<void(size_t)>& f) {
        if (n < 2 || threads_.empty()) { for (size_t i = 0; i < n; i++) f(i); return; }
        { std::lock_guard<std::mutex> l(m_); f_ = &f; n_ = n; next_ = 0; left_ = (int)threads_.size(); round_++; }
        cv_.notify_all();
        for (size_t i; (i = next_++) < n;) f(i);
        std::unique_lock<std::mutex> l(m_);
        done_.wait(l, [&] { return left_ == 0; });
    }
private:
    FramePool() {
        size_t k = std::clamp((size_t)std::thread::hardware_concurrency() / 2, (size_t)1, (size_t)8);
        for (size_t i = 1; i < k; i++) threads_.emplace_back([this] {
            uint64_t seen = 0;
            for (;;) {
                const std::function<void(size_t)>* f; size_t n;
                { std::unique_lock<std::mutex> l(m_); cv_.wait(l, [&] { return quit_ || round_ != seen; }); if (quit_) return; seen = round_; f = f_; n = n_; }
                for (size_t i; (i = next_++) < n;) (*f)(i);
                { std::lock_guard<std::mutex> l(m_); if (--left_ == 0) done_.notify_one(); }
            }
        });
    }
    ~FramePool() { { std::lock_guard<std::mutex> l(m_); quit_ = true; } cv_.notify_all(); for (auto& t : threads_) t.join(); }
    std::vector<std::thread> threads_;
    std::mutex m_; std::condition_variable cv_, done_;
    const std::function<void(size_t)>* f_ = nullptr; size_t n_ = 0; std::atomic<size_t> next_{0}; int left_ = 0; uint64_t round_ = 0; bool quit_ = false;
};
