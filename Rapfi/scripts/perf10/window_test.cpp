// Linux PMU integration test. Build with -UNDEBUG and pin both threads to one CPU.
#include "window.h"
#include <cassert>
#include <thread>
#include <future>

#ifdef NDEBUG
#error Assertions must be enabled
#endif

using namespace Perf10;

void snapshot_idleWorker_noWorkerWork()
{
    std::promise<int> ready;
    std::promise<void> stop;
    std::thread worker([&] {
        ready.set_value(gettid());
        stop.get_future().wait();
    });
    Group group(ready.get_future().get(), false);
    auto a = group.read();
    auto b = group.read();
    stop.set_value();
    worker.join();
    assert(delta(a, b).cycles == 0);
}

void snapshot_activeWorker_includesWorkerOnly()
{
    std::promise<int> ready;
    std::promise<void> run, done, stop;
    std::thread worker([&] {
        ready.set_value(gettid());
        run.get_future().wait();
        for (int i = 0; i < 1000000; ++i)
            asm volatile("nop");
        done.set_value();
        stop.get_future().wait();
    });
    Group group(ready.get_future().get(), false);
    auto a = group.read();
    run.set_value();
    done.get_future().wait();
    auto b = group.read();
    stop.set_value();
    worker.join();
    assert(delta(a, b).second >= 1000000);
}

void snapshot_multiplexed_rejectsReading()
{
    Reading b{};
    b.enabled = 10;
    b.running = 5;
    bool rejected = false;
    try { delta({}, b); }
    catch (const std::runtime_error &) { rejected = true; }
    assert(rejected);
}

int main()
{
    snapshot_idleWorker_noWorkerWork();
    snapshot_activeWorker_includesWorkerOnly();
    snapshot_multiplexed_rejectsReading();
}
