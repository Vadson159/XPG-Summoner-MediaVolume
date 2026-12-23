#include "OnDemandThread.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <vector>

static void Require(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}

template <class F> static bool WaitFor(F&& done) {
    for (int i = 0; i < 500 && !done(); ++i) Sleep(10);
    return done();
}

// Whether the thread with this id has ended.
static bool Gone(DWORD id) {
    HANDLE h = OpenThread(SYNCHRONIZE, FALSE, id);
    if (!h) return true;
    const bool ended = WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
    CloseHandle(h);
    return ended;
}

int main() {
    OnDemandThread worker;

    // Post() returns while the job is still running, and jobs posted meanwhile
    // wait for it: never two at once, in order, on the same thread.
    HANDLE gate = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> active{0}, finished{0};
    std::atomic<bool> overlapped{false}, mta{false};
    std::atomic<DWORD> firstThread{0};
    std::vector<int> order; // jobs only, until all of them have finished
    auto job = [&](int n) {
        return [&, n] {
            if (active.fetch_add(1) != 0) overlapped = true;
            if (n == 0) {
                firstThread = GetCurrentThreadId();
                APTTYPE type;
                APTTYPEQUALIFIER qualifier;
                mta = SUCCEEDED(CoGetApartmentType(&type, &qualifier)) && type == APTTYPE_MTA &&
                      qualifier == APTTYPEQUALIFIER_NONE;
                WaitForSingleObject(gate, 5000);
            }
            order.push_back(n);
            active.fetch_sub(1);
            finished.fetch_add(1);
        };
    };
    for (int n = 0; n < 4; ++n) worker.Post(job(n));
    Require(finished == 0, "Post does not wait for the job");
    SetEvent(gate);
    Require(WaitFor([&] { return finished == 4; }), "every job runs");
    Require(!overlapped, "one job at a time");
    Require(order == std::vector<int>({0, 1, 2, 3}), "in the order they were posted");
    Require(firstThread != GetCurrentThreadId(), "not on the caller's thread");
    Require(mta, "in the multithreaded apartment");

    // No idle thread is left behind, and the next job gets a new one.
    Require(WaitFor([&] { return Gone(firstThread); }), "the thread ends when there is nothing left to do");
    std::atomic<bool> ranAgain{false};
    worker.Post([&] { ranAgain = true; });
    Require(WaitFor([&] { return ranAgain.load(); }), "works again after the thread has ended");

    // Posting just as the thread runs out of work must not lose a job.
    std::atomic<int> count{0};
    for (int i = 0; i < 3000; ++i) {
        worker.Post([&] { count.fetch_add(1); });
        if (i % 3 == 0) SwitchToThread();
    }
    Require(WaitFor([&] { return count == 3000; }), "no job is lost at the hand-over");

    // Stop() lets the running job finish and drops the rest.
    std::atomic<bool> started{false}, completed{false}, dropped{true};
    worker.Post([&] { started = true; Sleep(200); completed = true; });
    worker.Post([&] { dropped = false; });
    Require(WaitFor([&] { return started.load(); }), "the last job starts");
    worker.Stop();
    Require(completed, "Stop waits for the running job");
    Require(dropped, "Stop drops the ones behind it");

    CloseHandle(gate);
    std::puts("OnDemandThreadTests: all checks passed");
    return 0;
}
