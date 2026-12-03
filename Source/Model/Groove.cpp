#include "Groove.h"
#include "BeatMapping.h"
#include "Conductor.h"
#include "PublishFile.h"
#include <algorithm>
#include <array>
#include <limits>
#include <cmath>
#include <map>

namespace studio::groove
{
namespace
{
using namespace juce;
int cellsIn(double beats, double step)
{
    return std::max(1, int(std::ceil(beats / step - 1.e-9)));
}
int modulo(int index, int period)
{
    return (index % period + period) % period;
}
struct GridCell
{
    int bar = 0, slot = 0;
    double at = 0, before = 0, after = 0;
    double shifted(float offset) const noexcept { return at + offset * (offset < 0 ? before : after); }
};
class Grid
{
  public:
    Grid(const ConductorMap &c, double subdivision) : conductor(c), step(subdivision) {}
    GridCell cell(int bar, int index) const
    {
        double begin = conductor.barStart(bar), end = conductor.barStart(bar + 1);
        int count = cellsIn(end - begin, step);
        if (index < 0)
        {
            --bar;
            end = begin;
            begin = conductor.barStart(bar);
            count = cellsIn(end - begin, step);
            index = count - 1;
        }
        else if (index >= count)
        {
            ++bar;
            begin = end;
            end = conductor.barStart(bar + 1);
            count = cellsIn(end - begin, step);
            index = 0;
        }
        const double at = begin + index * step, previous = conductor.barStart(bar - 1);
        const double left = index ? step : begin - (previous + (cellsIn(begin - previous, step) - 1) * step);
        return {bar, index, at, left, index + 1 < count ? step : end - at};
    }
    GridCell nearest(double beat, const GrooveTemplate *pattern) const
    {
        const int bar = conductor.barAt(beat);
        const double start = conductor.barStart(bar);
        const int n = std::clamp(int(std::floor((beat - start) / step)), 0,
                                 cellsIn(conductor.barStart(bar + 1) - start, step) - 1);
        const std::array<GridCell, 3> nearby{cell(bar, n - 1), cell(bar, n), cell(bar, n + 1)};
        auto best = beat - nearby[1].at < nearby[2].at - beat ? nearby[1] : nearby[2];
        auto distance = [&](const GridCell &candidate) {
            double d = std::abs(beat - candidate.at);
            if (pattern)
            {
                const auto &p = pattern->slots[index(*pattern, candidate)];
                if (p.active)
                    d = std::min(d, std::abs(beat - candidate.shifted(p.offset)));
            }
            return d;
        };
        auto error = distance(best);
        for (const auto &candidate : nearby)
        {
            const auto d = distance(candidate);
            if (d + 1.e-12 < error)
            {
                best = candidate;
                error = d;
            }
        }
        return best;
    }
    size_t index(const GrooveTemplate &g, const GridCell &cell) const
    {
        if (g.bars.empty())
        {
            if ((g.accents || g.slots.size() != 2) && conductor.meterAt(0).numerator == 4 &&
                conductor.meterAt(0).denominator == 4 && !std::isfinite(conductor.nextMeterBeat(0.)) &&
                std::abs(4. / step - std::round(4. / step)) < 1.e-8)
                return size_t((int64_t(cell.bar) * cellsIn(4., step) + cell.slot) % int64_t(g.slots.size()) +
                              int64_t(g.slots.size())) %
                       g.slots.size();
            return size_t(cell.slot) % g.slots.size();
        }
        const int bar = modulo(cell.bar - g.barPhase, int(g.bars.size()));
        size_t first = 0;
        for (int i = 0; i < bar; ++i)
            first += size_t(cellsIn(g.bars[size_t(i)].beats, g.step));
        return first + size_t(cell.slot % cellsIn(g.bars[size_t(bar)].beats, g.step));
    }

  private:
    const ConductorMap &conductor;
    double step;
};
struct Pulse
{
    GridCell grid;
    double first = 0;
    float velocity = 0;
    std::vector<int> notes;
};
using Pulses = std::map<std::pair<int, int>, Pulse>;
Pulses pulseGroups(const Clip &clip, const std::set<int> &selection, const Grid &grid,
                   const GrooveTemplate *destination = nullptr)
{
    Pulses result;
    for (int index : selection)
    {
        if (!isPositiveAndBelow(index, int(clip.notes.size())))
            continue;
        const auto &n = clip.notes[size_t(index)];
        if (!std::isfinite(n.beat) || n.beat < 0 || n.beat >= clip.length || !std::isfinite(n.velocity) ||
            !(n.velocity > 0))
            continue;
        const auto absolute = clip.beat + n.beat;
        auto cell = grid.nearest(absolute, destination);
        auto &pulse = result[{cell.bar, cell.slot}];
        if (pulse.notes.empty())
        {
            pulse.first = absolute;
            pulse.grid = cell;
        }
        pulse.first = std::min(pulse.first, absolute);
        pulse.velocity = std::max(pulse.velocity, n.velocity);
        pulse.notes.push_back(index);
    }
    return result;
}

double median(std::vector<double> &values)
{
    std::sort(values.begin(), values.end());
    return .5 * (values[values.size() / 2] + values[(values.size() - 1) / 2]);
}
} // namespace
bool valid(const GrooveTemplate &g)
{
    if (!std::isfinite(g.step) || g.step < 1. / 960. || g.step > 8. || g.bars.size() > 2)
        return false;
    if (g.barPhase < 0 || g.barPhase >= std::max(1, int(g.bars.size())))
        return false;
    size_t expected = 0;
    for (const auto &b : g.bars)
    {
        if (!validMeter(b.numerator, b.denominator) || !std::isfinite(b.beats) || b.beats <= 0 ||
            b.beats > 4. * b.numerator / b.denominator + 1.e-8)
            return false;
        expected += size_t(cellsIn(b.beats, g.step));
    }
    if (!g.bars.empty() && expected != g.slots.size())
        return false;
    return g.id.isNotEmpty() && g.name.isNotEmpty() && !g.slots.empty() && g.slots.size() <= 4096 &&
           std::all_of(g.slots.begin(), g.slots.end(), [](const GrooveSlot &s) {
               return std::isfinite(s.offset) && s.offset >= -.5f && s.offset <= .5f &&
                      std::isfinite(s.velocity) && s.velocity >= 0 && s.velocity <= 1;
           });
}
GrooveTemplate swing(double step, float percent)
{
    GrooveTemplate g;
    g.name = "Swing " + juce::String(percent, 1) + "%";
    g.step = step;
    g.accents = false;
    g.slots = {{true, 0, 1}, {true, juce::jlimit(0.f, .5f, (percent - 50.f) * .02f), 1}};
    return g;
}
juce::Result capture(const Clip &clip, const std::set<int> &selected, double step, int bars,
                     const juce::String &name, GrooveTemplate &out)
{
    return capture(Session{}, clip, selected, step, bars, name, out);
}
juce::Result capture(const Session &session, const Clip &clip, const std::set<int> &selected, double step,
                     int bars, const juce::String &name, GrooveTemplate &out)
{
    if (!std::isfinite(step) || step < 1. / 960 || step > 8. || (bars != 1 && bars != 2))
        return juce::Result::fail("Choose a one- or two-bar pattern and a grid subdivision.");
    const ConductorMap map(session);
    const Grid grid(map, step);
    const auto pulses = pulseGroups(clip, selected, grid);
    if (pulses.empty())
        return juce::Result::fail("Select notes to capture the groove.");
    double earliest = clip.beat + clip.length;
    for (const auto &entry : pulses)
        earliest = std::min(earliest, entry.second.first);
    int start = map.barAt(earliest);
    // Preserve the absolute two-bar phase of legacy uniform 4/4 captures.
    if (session.initialNumerator == 4 && session.initialDenominator == 4 && session.meters.empty())
        start -= modulo(start, bars);
    GrooveTemplate result;
    result.name = name.trim().substring(0, 96);
    result.step = step;
    result.barPhase = modulo(start, bars);
    size_t count = 0;
    for (int i = 0; i < bars; ++i)
    {
        const double at = map.barStart(start + i), length = map.barStart(start + i + 1) - at;
        const auto meter = map.meterAt(at);
        result.bars.push_back({meter.numerator, meter.denominator, length});
        count += size_t(cellsIn(length, step));
    }
    if (count > 4096)
        return juce::Result::fail("Choose a coarser subdivision for these bars.");
    result.slots.resize(count);
    if (result.name.isEmpty())
        result.name = clip.name.isEmpty() ? "Captured groove" : clip.name + " groove";
    struct Samples
    {
        std::vector<double> time, velocity;
    };
    std::vector<Samples> samples(result.slots.size());
    for (const auto &group : pulses)
    {
        const auto &cell = group.second.grid;
        auto &sample = samples[grid.index(result, cell)];
        const double offset = group.second.first - cell.at;
        sample.time.push_back(std::clamp(offset / (offset < 0 ? cell.before : cell.after), -.5, .5));
        sample.velocity.push_back(group.second.velocity);
    }
    for (size_t i = 0; i < samples.size(); ++i)
        if (!samples[i].time.empty())
            result.slots[i] = {true, float(median(samples[i].time)), float(median(samples[i].velocity))};
    out = std::move(result);
    return juce::Result::ok();
}

juce::Result reviewedAudioPulses(const Session &session, const beatmap::Analysis &analysis,
                                 std::vector<AudioPulse> &out)
{
    if (!analysis.audioReference || !analysis.projectGrid || analysis.intervals != 0 ||
        !std::isfinite(analysis.step) || analysis.step < 1. / 960. || analysis.step > 8.)
        return juce::Result::fail("Review audio against the project grid before capturing its groove.");
    const Clip *source = nullptr;
    if (auto status = beatmap::validateReference(session, analysis, source); status.failed()) return status;
    const ConductorMap map(session);
    const auto start = map.beatToSeconds(analysis.sourceBeats.getStart());
    std::vector<AudioPulse> reviewed;
    std::set<int> used;
    for (const auto &marker : analysis.markers)
    {
        if (!marker.enabled || (marker.origin != beatmap::Origin::detected && marker.origin != beatmap::Origin::manual))
            continue;
        if (!std::isfinite(marker.seconds) || marker.seconds < 0. || marker.seconds >= analysis.duration)
            return juce::Result::fail("A reviewed attack falls outside its source audio.");
        float strength = -1.f;
        if (juce::isPositiveAndBelow(marker.candidate, int(analysis.candidates.size())))
        {
            used.insert(marker.candidate);
            strength = analysis.candidates[size_t(marker.candidate)].strength;
        }
        reviewed.push_back({map.secondsToBeat(start + marker.seconds), marker.beat, strength});
    }

    // The review's fixed leading boundary is a range marker. Treat it as an
    // onset only if the scanner found real audio close to a grid position there.
    const double begin = analysis.sourceBeats.getStart();
    const auto pulse = Grid(map, analysis.step).nearest(begin, nullptr);
    if (std::abs(pulse.at - begin) <= 1.e-8)
    {
        const auto shortDelay = std::min(.025, map.secondsBetween(begin, begin + analysis.step * .20));
        for (size_t i = 0; i < analysis.candidates.size() && analysis.candidates[i].seconds <= shortDelay; ++i)
            if (!used.count(int(i)))
            {
                const auto &hit = analysis.candidates[i];
                reviewed.push_back({map.secondsToBeat(start + hit.seconds), begin, hit.strength});
                break;
            }
    }
    if (reviewed.empty()) return juce::Result::fail("Enable the detected attacks or set a manual marker before saving a groove.");
    out = std::move(reviewed);
    return juce::Result::ok();
}

juce::Result captureAudio(const Session &session, const std::vector<AudioPulse> &pulses, double step,
                          int firstBar, int bars, const juce::String &name, GrooveTemplate &out)
{
    if (!std::isfinite(step) || step < 1. / 960. || step > 8. || (bars != 1 && bars != 2) ||
        firstBar < 0 || firstBar >= session.bars || bars > session.bars - firstBar)
        return juce::Result::fail("Choose one or two available project bars and a grid subdivision.");

    GrooveTemplate result;
    result.name = name.trim().substring(0, 96);
    if (result.name.isEmpty()) result.name = "Audio groove";
    result.step = step;
    result.barPhase = modulo(firstBar, bars);
    const ConductorMap map(session);
    const Grid grid(map, step);
    size_t count = 0;
    for (int bar = firstBar; bar < firstBar + bars; ++bar)
    {
        const auto start = map.barStart(bar);
        const auto meter = map.meterAt(start);
        const auto beats = map.barStart(bar + 1) - start;
        result.bars.push_back({meter.numerator, meter.denominator, beats});
        count += size_t(cellsIn(beats, step));
    }
    if (count > 4096) return juce::Result::fail("Choose a coarser subdivision for these bars.");

    struct Samples { std::vector<double> timing, accents; };
    std::vector<Samples> slots(count);
    std::vector<double> measured;
    const auto firstBeat = map.barStart(firstBar), endBeat = map.barStart(firstBar + bars);
    for (const auto &hit : pulses)
    {
        if (!std::isfinite(hit.gridBeat) || !std::isfinite(hit.actualBeat) || !std::isfinite(hit.strength) ||
            hit.gridBeat < 0. || hit.actualBeat < 0. || hit.actualBeat > maxProjectQuarterNotes ||
            hit.gridBeat >= endBeat || hit.gridBeat < firstBeat) continue;
        const auto cell = grid.nearest(hit.gridBeat, nullptr);
        if (cell.bar < firstBar || cell.bar >= firstBar + bars) continue;
        const auto difference = hit.actualBeat - cell.at;
        auto &sample = slots[grid.index(result, cell)];
        sample.timing.push_back(std::clamp(difference / (difference < 0 ? cell.before : cell.after), -.5, .5));
        if (hit.strength >= 0.f)
        {
            const auto level = std::clamp(double(hit.strength), .025, 1.);
            sample.accents.push_back(level);
            measured.push_back(level);
        }
    }
    if (std::none_of(slots.begin(), slots.end(), [](const auto &samples) { return !samples.timing.empty(); }))
        return juce::Result::fail("The requested bars have no reviewed audio attacks.");
    result.accents = !measured.empty();
    const auto neutral = result.accents ? median(measured) : 1.;
    result.slots.resize(count);
    for (size_t i = 0; i < slots.size(); ++i)
        if (auto &sample = slots[i]; !sample.timing.empty())
            result.slots[i] = {true, float(median(sample.timing)),
                               float(sample.accents.empty() ? neutral : median(sample.accents))};
    out = std::move(result);
    return juce::Result::ok();
}

std::vector<Change> changes(const Clip &clip, const std::set<int> &selected, const GrooveTemplate &g,
                            float timing, float dynamics)
{
    return changes(Session{}, clip, selected, g, timing, dynamics);
}
std::vector<Change> changes(const Session &session, const Clip &clip, const std::set<int> &selected,
                            const GrooveTemplate &g, float timing, float dynamics)
{
    std::vector<Change> result;
    if (!valid(g) || selected.empty() || !std::isfinite(timing) || !std::isfinite(dynamics))
        return result;
    if (!g.accents)
        dynamics = 0;
    if (timing <= 0.f && dynamics <= 0.f)
        return result;
    const ConductorMap conductor(session);
    const Grid grid(conductor, g.step);
    const auto groups = pulseGroups(clip, selected, grid, &g);
    double amplitudeScale = 1.;
    if (dynamics > 0)
    {
        std::vector<int> counts(g.slots.size(), 0);
        double targetSum = 0, grooveSum = 0, ceilingScale = 1.;
        for (const auto &item : groups)
            if (g.slots[grid.index(g, item.second.grid)].active)
            {
                const auto cell = grid.index(g, item.second.grid);
                ++counts[cell];
                targetSum += item.second.velocity;
                grooveSum += g.slots[cell].velocity;
                if (g.slots[cell].velocity > 0)
                    ceilingScale = std::max(ceilingScale, 1. / g.slots[cell].velocity);
            }
        if (grooveSum > 0)
        {
            amplitudeScale = targetSum / grooveSum;
            auto sumAt = [&](double gain) {
                double sum = 0.;
                for (size_t i = 0; i < counts.size(); ++i)
                    sum += counts[i] * juce::jlimit(1. / 127., 1., g.slots[i].velocity * gain);
                return sum;
            };
            // Preserve mean pulse velocity even when a strongly accented hit reaches MIDI 127.
            if (std::abs(sumAt(amplitudeScale) - targetSum) > 1.e-7)
            {
                double lo = 0, hi = ceilingScale;
                for (int i = 0; i < 32; ++i)
                {
                    const auto mid = .5 * (lo + hi);
                    if (sumAt(mid) < targetSum)
                        lo = mid;
                    else
                        hi = mid;
                }
                amplitudeScale = .5 * (lo + hi);
            }
        }
        else
            dynamics = 0.f;
    }
    timing = juce::jlimit(0.f, 1.f, timing);
    dynamics = juce::jlimit(0.f, 1.f, dynamics);
    for (const auto &item : groups)
    {
        const auto &feel = g.slots[grid.index(g, item.second.grid)];
        if (!feel.active)
            continue;
        const auto &pulse = item.second;
        double shift = (pulse.grid.shifted(feel.offset) - pulse.first) * timing;
        // Apply one timing displacement to the whole chord, including naturally strummed voices.
        double lo = -clip.length, hi = clip.length;
        for (int index : pulse.notes)
        {
            const auto &n = clip.notes[size_t(index)];
            lo = std::max(lo, -n.beat);
            hi = std::min(hi, std::max(0., clip.length - .001) - n.beat);
        }
        shift = juce::jlimit(lo, hi, shift);
        const auto targetVelocity = juce::jlimit(1. / 127., 1., feel.velocity * amplitudeScale);
        const double ratio = 1. + dynamics * (targetVelocity / pulse.velocity - 1.);
        for (int index : pulse.notes)
        {
            const auto &n = clip.notes[size_t(index)];
            const double start = n.beat + shift;
            const double length = shift != 0. ? std::min(n.length, clip.length - start) : n.length;
            const float v =
                dynamics > 0.f ? juce::jlimit(1.f / 127.f, 1.f, float(n.velocity * ratio)) : n.velocity;
            if (std::abs(start - n.beat) > 1.e-9 || std::abs(length - n.length) > 1.e-9 ||
                std::abs(n.velocity - v) > 1.e-7)
                result.push_back({index, start, length, v});
        }
    }
    return result;
}
std::vector<std::optional<double>> timingTargets(const ConductorMap& map,const GrooveTemplate& g,const std::vector<double>& beats)
{
    std::vector<std::optional<double>> targets(beats.size());
    if(!valid(g))return targets;
    const Grid grid(map,g.step);
    for(size_t i=0;i<beats.size();++i)
    {
        const auto c=grid.nearest(beats[i],&g);
        const auto& feel=g.slots[grid.index(g,c)];
        if(feel.active)targets[i]=c.shifted(feel.offset);
    }
    return targets;
}
Preview preview(const Session &session, double beat, const GrooveTemplate &g)
{
    Preview result;
    if (!valid(g))
        return result;
    const ConductorMap map(session);
    const Grid grid(map, g.step);
    const int start = map.barAt(beat), bars = std::max(1, int(g.bars.size()));
    const double origin = map.barStart(start);
    for (int j = 0; j < bars; ++j)
    {
        const double at = map.barStart(start + j), end = map.barStart(start + j + 1);
        const auto meter = map.meterAt(at);
        juce::String name = juce::String(meter.numerator) + "/" + juce::String(meter.denominator);
        if (end - at < 4. * meter.numerator / meter.denominator - 1.e-8)
            name += " (" + juce::String(end - at, 2) + " beats)";
        if (j)
            result.meter += " + ";
        result.meter += name;
        for (int k = 0; k < cellsIn(end - at, g.step); ++k)
        {
            const auto c = grid.cell(start + j, k);
            const auto &hit = g.slots[grid.index(g, c)];
            const auto displaced = c.shifted(hit.offset);
            result.cells.push_back({c.at - origin, displaced - c.at,
                                    1000. * (map.beatToSeconds(displaced) - map.beatToSeconds(c.at)),
                                    hit.velocity, hit.active, k == 0});
        }
    }
    result.beats = map.barStart(start + bars) - origin;
    return result;
}
juce::var encode(const GrooveTemplate &g)
{
    auto entry = std::make_unique<juce::DynamicObject>();
    entry->setProperty("id", g.id);
    entry->setProperty("name", g.name);
    entry->setProperty("step", g.step);
    entry->setProperty("accents", g.accents);
    if (!g.bars.empty())
    {
        juce::Array<juce::var> bars;
        for (const auto &b : g.bars)
        {
            auto item = std::make_unique<juce::DynamicObject>();
            item->setProperty("numerator", b.numerator);
            item->setProperty("denominator", b.denominator);
            item->setProperty("beats", b.beats);
            bars.add(juce::var(item.release()));
        }
        entry->setProperty("bars", bars);
        entry->setProperty("barPhase", g.barPhase);
    }
    else
        entry->setProperty("unbarred", true);
    juce::Array<juce::var> pulses;
    for (const auto &p : g.slots)
    {
        auto item = std::make_unique<juce::DynamicObject>();
        item->setProperty("active", p.active);
        if (p.active)
        {
            item->setProperty("offset", p.offset);
            item->setProperty("velocity", p.velocity);
        }
        pulses.add(juce::var(item.release()));
    }
    entry->setProperty("slots", pulses);
    return juce::var(entry.release());
}
juce::Result decode(const juce::var &data, GrooveTemplate &out)
{
    auto entries = data.getProperty("slots", {});
    auto *slots = entries.getArray();
    if (!data.isObject() || !slots || slots->isEmpty() || slots->size() > 4096)
        return juce::Result::fail("The groove has no valid step pattern.");
    GrooveTemplate g;
    g.id = data.getProperty("id", {}).toString();
    g.name = data.getProperty("name", {}).toString();
    g.step = double(data.getProperty("step", 0.));
    g.accents = bool(data.getProperty("accents", true));
    const auto shape = data.getProperty("bars", {});
    if (!shape.isVoid())
    {
        const auto *bars = shape.getArray();
        if (!bars || bars->isEmpty() || bars->size() > 2)
            return juce::Result::fail("The groove bar pattern is invalid.");
        const auto phase = data.getProperty("barPhase", 0);
        if (!phase.isInt() && !phase.isInt64())
            return juce::Result::fail("The groove bar phase is invalid.");
        g.barPhase = int(phase);
        for (const auto &b : *bars)
        {
            auto n = b.getProperty("numerator", {}), d = b.getProperty("denominator", {}),
                 length = b.getProperty("beats", {});
            if (!b.isObject() || !(n.isInt() || n.isInt64()) || !(d.isInt() || d.isInt64()) ||
                !(length.isDouble() || length.isInt() || length.isInt64()))
                return juce::Result::fail("The groove meter or bar length is invalid.");
            g.bars.push_back({int(n), int(d), double(length)});
        }
    }
    else if (!bool(data.getProperty("unbarred", false)))
    {
        // v1 stored the 4/4 cells only. Recover its period and song-downbeat phase;
        // short repeating patterns (including built-in swing) restart per target bar.
        const auto duration = slots->size() * g.step;
        if (std::isfinite(g.step) && g.step >= 1. / 960. && g.step <= 8. &&
            std::abs(4. / g.step - std::round(4. / g.step)) < 1.e-7)
        {
            if (std::abs(duration - 4.) < 1.e-7)
                g.bars.resize(1);
            else if (std::abs(duration - 8.) < 1.e-7)
                g.bars.resize(2);
        }
    }
    g.slots.reserve(size_t(slots->size()));
    for (const auto &pulse : *slots)
    {
        if (!pulse.isObject())
            return juce::Result::fail("A groove step is invalid.");
        g.slots.push_back({bool(pulse.getProperty("active", false)), float(pulse.getProperty("offset", 0.)),
                           float(pulse.getProperty("velocity", 0.))});
    }
    if (!valid(g) || g.id.length() > 128 || g.name.length() > 128)
        return juce::Result::fail("The groove name, subdivision or step values are invalid.");
    out = std::move(g);
    return juce::Result::ok();
}
juce::Result save(const GrooveTemplate &g, const juce::File &file)
{
    if (!valid(g) || file == juce::File{} || file.exists())
        return juce::Result::fail("Choose a new groove file.");
    if (auto made = file.getParentDirectory().createDirectory(); made.failed())
        return made;
    auto data = encode(g);
    data.getDynamicObject()->setProperty("format", "Undercut groove");
    data.getDynamicObject()->setProperty("version", 2);
    studio::StagingFile staging(file);
    if (!staging.getFile().replaceWithText(juce::JSON::toString(data, false) + "\n") ||
        !publishNewFile(staging.getFile(), file))
        return juce::Result::fail("Could not publish the new groove file.");
    return juce::Result::ok();
}
juce::Result load(const juce::File &file, GrooveTemplate &g)
{
    if (!file.existsAsFile() || file.getSize() > 2 * 1024 * 1024)
        return juce::Result::fail("Select an Undercut groove file.");
    auto body = juce::JSON::parse(file);
    const auto version = body.getProperty("version", 0);
    if (body.getProperty("format", {}).toString() != "Undercut groove" || !(version.isInt() || version.isInt64()) ||
        (juce::int64(version) != 1 && juce::int64(version) != 2))
        return juce::Result::fail("This is not a supported groove file.");
    return decode(body, g);
}
juce::String addToPool(Session &s, GrooveTemplate g)
{
    auto equivalent = [&](const GrooveTemplate &old) {
        auto equal = [](const GrooveSlot &a, const GrooveSlot &b) {
            return a.active == b.active && a.offset == b.offset && a.velocity == b.velocity;
        };
        auto sameBar = [](const GrooveBar &a, const GrooveBar &b) {
            return a.numerator == b.numerator && a.denominator == b.denominator && a.beats == b.beats;
        };
        return old.barPhase == g.barPhase && old.bars.size() == g.bars.size() &&
               std::equal(g.bars.begin(), g.bars.end(), old.bars.begin(), sameBar) && old.step == g.step &&
               old.accents == g.accents && old.slots.size() == g.slots.size() &&
               std::equal(g.slots.begin(), g.slots.end(), old.slots.begin(), equal);
    };
    auto findId = [&](const juce::String &id) {
        return std::find_if(s.grooves.begin(), s.grooves.end(), [&](const auto &x) { return x.id == id; });
    };
    if (auto original = findId(g.id); original != s.grooves.end())
    {
        if (original->name == g.name && equivalent(*original))
            return original->id;
        // A changed copy with the same source ID is a distinct reusable variation. Reimporting
        // that file finds the same variation, even if the UI has added a display-name suffix.
        g.id = "variant-" + juce::String::toHexString(juce::JSON::toString(encode(g), true).hashCode64());
        if (auto prior = findId(g.id); prior != s.grooves.end())
        {
            if (equivalent(*prior))
                return prior->id;
            g.id = juce::Uuid().toString();
        }
    }
    const auto base = g.name;
    int copy = 1;
    while (std::any_of(s.grooves.begin(), s.grooves.end(),
                       [&](const GrooveTemplate &old) { return old.name == g.name; }))
        g.name = base + " " + juce::String(++copy);
    const auto id = g.id;
    s.grooves.push_back(std::move(g));
    return id;
}

} // namespace studio::groove
