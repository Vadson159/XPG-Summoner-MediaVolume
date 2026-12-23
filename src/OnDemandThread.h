#pragma once
#include <windows.h>
#include <deque>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>

// Runs jobs one at a time, in the order they were posted, on an MTA thread that
// exists only while there is something to run: a slow job that is needed once in
// a while neither holds up whoever asked for it nor costs an idle thread.
//
// Post() and Stop() belong to the one thread that owns this object. A job has to
// contain its own faults (the SEH wrappers in InputHook.cpp).
class OnDemandThread {
public:
    OnDemandThread() = default;
    OnDemandThread(const OnDemandThread&) = delete;
    OnDemandThread& operator=(const OnDemandThread&) = delete;
    ~OnDemandThread() { Stop(); }

    void Post(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_jobs.push_back(std::move(job));
            if (m_running) return; // it looks at the queue again before it ends
            m_running = true;
        }
        // A previous thread has nothing left to do but exit.
        if (m_thread.joinable()) m_thread.join();
        try {
            m_thread = std::thread(&OnDemandThread::Run, this);
        } catch (const std::system_error&) {
            Run(); // no thread to be had: holding up the caller beats losing the job
        }
    }

    // Waits for the job that is running; those still behind it are dropped.
    void Stop() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_jobs.clear();
        }
        if (m_thread.joinable()) m_thread.join();
    }

private:
    void Run() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            std::function<void()> job;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_jobs.empty()) {
                    m_running = false;
                    break;
                }
                job = std::move(m_jobs.front());
                m_jobs.pop_front();
            }
            job();
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    std::mutex m_mutex;                     // guards the two below
    std::deque<std::function<void()>> m_jobs;
    bool m_running = false;                 // a thread will still look at m_jobs
    std::thread m_thread;                   // owner only
};
