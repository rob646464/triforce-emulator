// Minimal persistent thread pool with a blocking parallel_for over [0, n).
#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace video {

class ThreadPool {
public:
    static ThreadPool& get() { static ThreadPool p; return p; }

    // Runs fn(0..n-1) on the calling thread plus up to threads-1 workers.
    // Returns as soon as all items are done; workers that have not woken up by
    // then are not waited for.
    void parallelFor(int n, int threads, const std::function<void(int)>& fn) {
        if (n <= 0) return;
        const int help = std::min({threads - 1, n - 1, int(workers_.size())});
        if (help <= 0) { for (int i = 0; i < n; i++) fn(i); return; }
        {
            std::lock_guard<std::mutex> lk(m_);
            job_ = &fn; n_ = n; next_ = 0; slots_ = help;
        }
        for (int i = 0; i < help; i++) cv_.notify_one();
        run(fn, n);
        std::unique_lock<std::mutex> lk(m_);
        slots_ = 0;
        done_.wait(lk, [&] { return active_ == 0; });
        job_ = nullptr;
    }

    ~ThreadPool() {
        { std::lock_guard<std::mutex> lk(m_); quit_ = true; }
        cv_.notify_all();
        for (auto& t : workers_) t.join();
    }

private:
    ThreadPool() {
        unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        unsigned n = std::min(hw > 2 ? hw - 2 : 1u, 7u); // leave room for the emulator + audio
        for (unsigned i = 0; i < n; i++) workers_.emplace_back([this] { loop(); });
    }
    void run(const std::function<void(int)>& fn, int n) {
        for (int i; (i = next_.fetch_add(1)) < n;) fn(i);
    }
    void loop() {
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            cv_.wait(lk, [&] { return quit_ || slots_ > 0; });
            if (quit_) return;
            slots_--; active_++;
            const auto* job = job_; const int n = n_;
            lk.unlock();
            run(*job, n);
            lk.lock();
            if (--active_ == 0) done_.notify_one();
        }
    }
    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_, done_;
    const std::function<void(int)>* job_ = nullptr;
    std::atomic<int> next_{0};
    int n_ = 0, slots_ = 0, active_ = 0;
    bool quit_ = false;
};

} // namespace video
