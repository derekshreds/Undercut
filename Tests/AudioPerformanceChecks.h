#pragma once

#include "../Source/Engine/AudioPerformance.h"
#include <stdexcept>
#include <thread>

namespace studio::testing
{
inline void checkAudioPerformanceTiming()
{
    audioPerformance::Capture capture;
    const auto expect = [](bool condition, const char *message) {
        if (!condition) throw std::runtime_error(message);
    };
    const auto near = [](double a, double b) { return std::abs(a - b) < 1.e-9; };
    capture.record(capture.configuration(), 128, 48000., .75);
    expect(!capture.read().active && capture.read().callbacks == 0, "Closed capture recorded a callback");
    capture.start();
    auto ticket = capture.configuration();
    for (int i = 0; i < 95; ++i) capture.record(ticket, 120, 48000., 1.0525);
    for (int i = 0; i < 4; ++i) capture.record(ticket, 120, 48000., 3.125);
    capture.record(ticket, 64, 96000., 2.);
    auto timing = capture.read();
    expect(timing.active && timing.callbacks == 100 && timing.lateCallbacks == 5 &&
           timing.latestFrames == 64 && near(timing.latestDeadlineMs, 2. / 3.) &&
           near(timing.latestMs, 2.) && near(timing.peakLoad, 3.) &&
           near(timing.averageLoad, (95 * .421 + 4 * 1.25 + 3.) / 100.) &&
           near(timing.percentile95Boundary, .43) && !timing.percentile95AboveBoundary,
           "Callback duration, variable deadline, late count or P95 differs");
    capture.pause();
    capture.record(ticket, 128, 48000., 100.);
    expect(!capture.read().active && capture.read().callbacks == 100, "Pause lost or added a callback");
    capture.start();
    expect(capture.read().active && capture.read().callbacks == 0, "A new capture exposed old readings");
    capture.record(ticket, 64, 48000., 100.);
    expect(capture.read().callbacks == 0, "A callback from the previous capture survived reset");
    ticket = capture.configuration();
    capture.record(ticket, 64, 48000., 8.);
    timing = capture.read();
    expect(timing.callbacks == 1 && timing.lateCallbacks == 1 && timing.percentile95AboveBoundary &&
           near(timing.percentile95Boundary, 2.) && near(timing.peakLoad, 6.),
           "A high-load sample changed the percentile or the measured peak");
    capture.reset();
    ticket = capture.configuration();
    capture.record(ticket, 48, 48000., 1.);
    expect(capture.read().callbacks == 1 && capture.read().lateCallbacks == 0,
           "An exactly on-time callback was reported as late");

    capture.reset();
    ticket = capture.configuration();
    std::atomic<bool> finished{false};
    std::thread writer([&] {
        for (int i = 0; i < 20000; ++i) capture.record(ticket, 48, 48000., i % 2 ? 1.2 : .5);
        finished.store(true, std::memory_order_release);
    });
    bool consistent = true;
    while (!finished.load(std::memory_order_acquire))
    {
        const auto live = capture.read();
        if (live.callbacks > 0)
            consistent = consistent && live.lateCallbacks == live.callbacks / 2 &&
                live.peakLoad >= live.averageLoad && live.percentile95Boundary >= .5 &&
                live.latestFrames == 48;
    }
    writer.join();
    expect(consistent && capture.read().callbacks == 20000 && capture.read().lateCallbacks == 10000,
           "Reading during a callback exposed inconsistent timing data");
}
} // namespace studio::testing
