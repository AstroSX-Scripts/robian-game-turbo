// The threads of the CPU motion search: Crew shares a job between helper
// threads, MotionThread runs the search beside the presenter.
#include "cpu_motion.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <pthread.h>
#include <sys/resource.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace framegen {

Crew::Crew(int helpers) {
    for (int i = 0; i < helpers; ++i) threads_.emplace_back(&Crew::help, this);
}

Crew::~Crew() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        gathered_ = false;
    }
    wake_.notify_all();
    for (std::thread& thread : threads_) thread.join();
}

void Crew::share(const std::function<void(int)>& work, int count) {
    for (int i; (i = next_.fetch_add(1)) < count;) work(i);
}

void Crew::help() {
    uint64_t seen = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        while (!stopping_ && !(work_ && job_ != seen)) {
            if (!gathered_) {
                wake_.wait(lock);
                continue;
            }
            lock.unlock();
            while (gathered_ && job_ == seen) {
#if defined(__aarch64__)
                asm volatile("yield");
#endif
            }
            lock.lock();
            // Too late for that job: the next one is not far.
            if (!work_) seen = job_;
        }
        if (stopping_) return;
        seen = job_;
        ++helping_;
        const auto& work = *work_;
        const int count = count_;
        lock.unlock();
        share(work, count);
        lock.lock();
        if (--helping_ == 0) done_.notify_one();
    }
}

void Crew::run(int count, const std::function<void(int)>& work) {
    if (threads_.empty() || count <= 1) {
        for (int i = 0; i < count; ++i) work(i);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        work_ = &work;
        count_ = count;
        next_ = 0;
        ++job_;
    }
    wake_.notify_all();
    share(work, count);
    // A helper that has not woken up yet is not waited for.
    std::unique_lock<std::mutex> lock(mutex_);
    work_ = nullptr;
    done_.wait(lock, [&] { return helping_ == 0; });
}

MotionThread::MotionThread(std::function<void()> finished)
    : finished_(std::move(finished)), thread_(&MotionThread::run, this) {}

MotionThread::~MotionThread() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    thread_.join();
}

void MotionThread::start(const Job& job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job_ = job;
        busy_.store(true, std::memory_order_release);
    }
    changed_.notify_all();
}

void MotionThread::wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait(lock, [&] { return !busy_; });
}

void MotionThread::run() {
    pthread_setname_np(pthread_self(), "FrameGenMotion");
    setpriority(PRIO_PROCESS, 0, -4);  // as the presenter's; the helper takes it over
    Crew crew(1);
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        changed_.wait(lock, [&] { return busy_ || stopping_; });
        if (!busy_) return;
        const Job job = job_;
        lock.unlock();
        const auto start = std::chrono::steady_clock::now();
        crew.begin();
        const int index[2] = {job.before, job.after};
        for (int i = 0; i < 2; ++i)
            if (job.luma[i]) motion_.take(index[i], job.luma[i], job.stride, crew);
        result_ = &motion_.analyze(job.before, job.after, job.follows, crew);
        crew.end();
        milliseconds_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        lock.lock();
        busy_.store(false, std::memory_order_release);
        changed_.notify_all();
        lock.unlock();
        if (finished_) finished_();
        lock.lock();
    }
}

}  // namespace framegen
