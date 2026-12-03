#pragma once
#include <cstdint>
#include <limits>
#include <vector>
namespace studio
{
struct Session;
struct TempoEvent
{
    double beat = 0, bpm = 120;
    bool rampToNext = false;
    double incomingBpm = 0.; // Optional endpoint of the preceding ramp, before this event takes effect.
};
struct MeterEvent
{
    int bar = 0, numerator = 4, denominator = 4;
    double precedingBarBeats = 0;
};

constexpr int maxProjectBars = 65536;
constexpr double maxProjectQuarterNotes = maxProjectBars * 32. * 4.;
constexpr double minimumTempo = 4., maximumTempo = 999.;
bool validMeter(int numerator, int denominator) noexcept;
// Positions are quarter notes. Ramps are linear in BPM per quarter note. Immutable prefix
// times and meter positions support bounded lookups inside a realtime callback.
class ConductorMap
{
  public:
    ConductorMap() = default;
    explicit ConductorMap(const Session &);
    explicit ConductorMap(double constantTempo);
    ConductorMap(double bpm, int numerator, int denominator, const std::vector<TempoEvent> &,
                 const std::vector<MeterEvent> &);
    double beatToSeconds(double beat) const noexcept;
    double secondsToBeat(double seconds) const noexcept;
    std::int64_t beatToFrame(double beat, double sampleRate) const noexcept;
    double frameToBeat(std::int64_t frame, double sampleRate) const noexcept;
    double secondsBetween(double startBeat, double endBeat) const noexcept;
    double beatAfterSeconds(double startBeat, double seconds) const noexcept;
    double tempoAt(double beat) const noexcept;
    double tempoBefore(double beat) const noexcept;
    bool isRampingAt(double beat) const noexcept;
    bool isConstantTempo() const noexcept
    {
        return constant;
    }
    double nextTempoBeat(double beat) const noexcept;
    double nextMeterBeat(double beat) const noexcept;
    MeterEvent meterAt(double beat) const noexcept;
    double barStart(int zeroBasedBar) const noexcept;
    int barAt(double beat) const noexcept;
    double barLengthAt(double beat) const noexcept;
    int barsForEnd(double exclusiveEndBeat) const noexcept;

  private:
    struct TempoSpan
    {
        double beat, seconds, bpm, slope, incoming;
    };
    struct MeterSpan
    {
        MeterEvent meter;
        double beat, length;
    };
    std::vector<TempoSpan> tempoSpans;
    std::vector<MeterSpan> meterSpans;
    double initialTempo = 120;
    MeterEvent firstMeter{};
    bool constant = true;
    const TempoSpan *tempoSpan(double beat) const noexcept;
    const MeterSpan *meterSpan(double beat) const noexcept;
};
} // namespace studio
