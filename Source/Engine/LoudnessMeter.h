#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>

namespace studio
{
// Stereo programme loudness. prepare and push have one serial audio/setup
// owner; requestReset and read may be called independently on the UI thread.
class LoudnessMeter final
{
public:
    static constexpr float unavailable = -std::numeric_limits<float>::infinity();
    struct Reading
    {
        float momentary = unavailable;     // 400 ms
        float shortTerm = unavailable;     // 3 s
        float integrated = unavailable;    // absolute and relative gated
        float relativeGate = unavailable;  // effective gate, including the absolute floor
        double seconds = 0;
        float maximumMomentary = unavailable;
        float maximumShortTerm = unavailable;
        float loudnessRange = unavailable; // LU: gated short-term 95th minus 10th percentile
        float rangeLow = unavailable, rangeHigh = unavailable; // LUFS
    };

    enum class Channel { left, right, centre, lfe, leftSurround, rightSurround, leftRear, rightRear };
    static constexpr int maxChannels = 8;
    static const char* channelName(Channel) noexcept;
    static double energyWeight(Channel) noexcept;

    LoudnessMeter() noexcept;
    void prepare(double sampleRate) noexcept;
    // The supplied speaker identities correspond to the order of the decoded
    // PCM planes. Reject ambiguous orders in the file reader before calling.
    bool prepareChannels(double sampleRate, const Channel* order, int channels) noexcept;
    void pushChannels(const float* const* planes, int channels, int samples) noexcept;
    void requestReset() noexcept;
    void push(const float* left, const float* right, int samples) noexcept;
    Reading read() const noexcept;
    // Owner-thread, after the file is complete. Returns the 3342 padded range
    // without changing the actual programme time, integrated gate, or live state.
    Reading fileReading() const noexcept;
    // Offline analysis owner only, while push/prepare are idle. Re-evaluate
    // both integrated gates after applying attenuation (0 < linear <= 1).
    float integratedAtGain(float linear) const noexcept;

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1[maxChannels] {}, z2[maxChannels] {};
        double sample(double input, int ch) noexcept;
    };
    struct Energy
    {
        double sum = 0;
        std::uint64_t count = 0;
        void add(double x, std::uint64_t n) noexcept { sum += x; count += n; }
        void remove(const Energy& other) noexcept { sum -= other.sum; count -= other.count; }
    };
    struct RangeDistribution
    {
        static constexpr int binCount = 1421; // 0.1-LU bins: -70 .. +72 LUFS
        std::array<Energy, binCount> bins {};
        Energy accepted;
        int first = binCount, last = -1;
        void clear() noexcept;
        void add(double mean) noexcept;
        std::array<float,2> percentiles() const noexcept;
    };
    RangeDistribution rangeHistory;
    std::array<float,2> rangeBounds {unavailable, unavailable};
    std::atomic<float> low {unavailable}, high {unavailable};
    // A reverse Fenwick tree gives O(log bins) inclusion of all blocks above
    // the current gate. Sums store original energies; only the gate boundary
    // is quantised (0.01 LU). Generation tags provide constant-time reset.
    struct Node { Energy energy; std::uint64_t generation = 0; };
    static constexpr int bins = 14201; // -70 .. +72 LUFS; over-range in the last bin
    std::array<Node, bins + 1> history {};
    std::uint64_t histogramGeneration = 0;
    Energy absolute;
    Biquad shelf, highpass;
    int channelCount = 2;
    std::array<double,maxChannels> weights {1.,1.};
    double rate = 0, hopEnergy = 0;
    std::uint64_t frames = 0, hops = 0, hopStart = 0, hopEnd = 0;
    // 10 ms slices resolve shifted 400 ms maxima. Only every tenth
    // slice contributes a block to the 75%-overlapped integration gate.
    static constexpr int slicesPerGateHop = 10, momentarySlices = 40, shortTermSlices = 300;
    std::array<Energy, shortTermSlices> recent {};

    std::atomic<std::uint64_t> requested {1}, sequence {0}, published {0}, publishedHops {0};
    std::atomic<float> m {unavailable}, s {unavailable}, i {unavailable}, gate {unavailable};
    std::uint64_t generation = 0;
    float integrated = unavailable, effectiveGate = unavailable;
    float largestMomentary = unavailable, largestShortTerm = unavailable;
    std::atomic<float> maxM {unavailable}, maxS {unavailable};

    template<class Accumulate> void consume(int n, bool valid, Accumulate accumulate) noexcept;
    void clearHistory(std::uint64_t) noexcept;
    void finishHop() noexcept;
    void include(double energy) noexcept;
    Energy above(int index) const noexcept;
    Energy gatedEnergy(double threshold) const noexcept;
    static int bin(double lufs) noexcept;
    void publish(float momentary, float shortTerm) noexcept;
};
}
