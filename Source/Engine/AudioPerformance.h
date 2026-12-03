#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace studio::audioPerformance
{
struct Timing
{
    std::uint64_t callbacks = 0, lateCallbacks = 0;
    double latestMs = 0., latestDeadlineMs = 0., averageLoad = 0., peakLoad = 0.;
    double percentile95Boundary = 0.;
    int latestFrames = 0;
    bool active = false, percentile95AboveBoundary = false;
};

// One audio callback thread publishes. Device changes and the UI only
// request a new capture, so a reset never touches the audio writer's state.
class Capture
{
  public:
    using Ticket = std::uint64_t;

    Ticket configuration() const noexcept { return wanted.load(std::memory_order_acquire); }
    static bool isActive(Ticket ticket) noexcept { return (ticket & 1) != 0; }

    void start() noexcept
    {
        reset();
        wanted.fetch_or(1, std::memory_order_release);
    }
    void pause() noexcept { wanted.fetch_and(~Ticket{1}, std::memory_order_acq_rel); }
    void reset() noexcept { wanted.fetch_add(2, std::memory_order_acq_rel); }

    void record(Ticket ticket, int frames, double rate, double elapsedMs) noexcept
    {
        if (!isActive(ticket) || ticket != configuration() || frames <= 0 || rate <= 0. ||
            !std::isfinite(rate) || elapsedMs < 0. || !std::isfinite(elapsedMs))
            return;
        const auto budgetMs = 1000. * frames / rate;
        const auto load = elapsedMs / budgetMs;
        if (!std::isfinite(load)) return;
        const auto bin = static_cast<size_t>(std::min(load / bucketWidth, double(bucketCount - 1)));
        sequence.fetch_add(1, std::memory_order_acq_rel);
        if (ticket != written)
        {
            for (auto &bucket : histogram) bucket.store(0, std::memory_order_relaxed);
            callbacks.store(0, std::memory_order_relaxed);
            lateCallbacks.store(0, std::memory_order_relaxed);
            totalLoad.store(0., std::memory_order_relaxed);
            peakLoad.store(0., std::memory_order_relaxed);
            written = ticket;
            recordedTicket.store(ticket, std::memory_order_relaxed);
        }
        histogram[bin].store(histogram[bin].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        callbacks.store(callbacks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        if (load > 1.) lateCallbacks.store(lateCallbacks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        totalLoad.store(totalLoad.load(std::memory_order_relaxed) + load, std::memory_order_relaxed);
        peakLoad.store(std::max(peakLoad.load(std::memory_order_relaxed), load), std::memory_order_relaxed);
        latestMs.store(elapsedMs, std::memory_order_relaxed);
        latestDeadlineMs.store(budgetMs, std::memory_order_relaxed);
        latestFrames.store(frames, std::memory_order_relaxed);
        sequence.fetch_add(1, std::memory_order_release);
    }

    Timing read() const noexcept
    {
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            const auto ticket = configuration();
            const auto before = sequence.load(std::memory_order_acquire);
            if (before & 1) continue;
            Timing result;
            result.active = isActive(ticket);
            if ((recordedTicket.load(std::memory_order_relaxed) & ~Ticket{1}) != (ticket & ~Ticket{1}))
                return result;
            result.callbacks = callbacks.load(std::memory_order_relaxed);
            result.lateCallbacks = lateCallbacks.load(std::memory_order_relaxed);
            result.latestMs = latestMs.load(std::memory_order_relaxed);
            result.latestDeadlineMs = latestDeadlineMs.load(std::memory_order_relaxed);
            result.latestFrames = latestFrames.load(std::memory_order_relaxed);
            result.peakLoad = peakLoad.load(std::memory_order_relaxed);
            if (result.callbacks != 0)
            {
                result.averageLoad = totalLoad.load(std::memory_order_relaxed) / double(result.callbacks);
                const auto rank = result.callbacks - result.callbacks / 20;
                std::uint64_t seen = 0;
                for (size_t i = 0; i < histogram.size(); ++i)
                {
                    seen += histogram[i].load(std::memory_order_relaxed);
                    if (seen < rank) continue;
                    result.percentile95AboveBoundary = i + 1 == histogram.size();
                    const auto edge = bucketWidth * double(result.percentile95AboveBoundary ? i : i + 1);
                    result.percentile95Boundary = std::min(edge, result.peakLoad);
                    break;
                }
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (before == sequence.load(std::memory_order_relaxed) && ticket == configuration())
                return result;
        }
        Timing pending;
        pending.active = isActive(configuration());
        return pending;
    }

  private:
    static constexpr size_t bucketCount = 201;
    static constexpr double bucketWidth = .01;
    static_assert(std::atomic<Ticket>::is_always_lock_free && std::atomic<double>::is_always_lock_free,
                  "Audio callback diagnostics require lock-free atomics");
    Ticket written = 0;
    std::atomic<Ticket> wanted{0}, recordedTicket{0}, sequence{0};
    std::array<std::atomic<std::uint64_t>, bucketCount> histogram{};
    std::atomic<std::uint64_t> callbacks{0}, lateCallbacks{0};
    std::atomic<double> totalLoad{0.}, peakLoad{0.}, latestMs{0.}, latestDeadlineMs{0.};
    std::atomic<int> latestFrames{0};
};
} // namespace studio::audioPerformance
