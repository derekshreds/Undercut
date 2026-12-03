#include "RhythmGuide.h"
#include "../Model/BeatMapping.h"
#include "../Model/ClipGain.h"
#include "../Model/Comp.h"
#include "../Model/Groove.h"
#include "../Model/Timeline.h"
#include <juce_cryptography/juce_cryptography.h>
#include <set>

namespace studio::lyria
{
using namespace juce;
namespace
{
constexpr double step = .25;

Range<double> span(const Clip &clip) { return {clip.beat, clip.beat + clip.length}; }

String draftText(const RhythmMeasurement &measurement)
{
    auto text = String("Use the following measured percussion feel as a creative reference. ") +
                "Positions are quarter-note counts starting at 1 in each bar.";
    if (measurement.groove.accents)
        text += " Accents are relative to this passage.";
    size_t index = 0;
    for (size_t bar = 0; bar < measurement.groove.bars.size(); ++bar)
    {
        const auto &shape = measurement.groove.bars[bar];
        StringArray hits;
        for (int cell = 0; cell * step < shape.beats - 1.e-9 && index < measurement.groove.slots.size(); ++cell, ++index)
        {
            const auto &hit = measurement.groove.slots[index];
            if (!hit.active) continue;
            auto label = String(1. + cell * step, 2).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
            if (measurement.groove.accents)
                label += hit.velocity >= .8f ? " strong" : hit.velocity >= .5f ? " medium" : " light";
            const auto delay = std::lround(measurement.timingMs[index]);
            if (std::abs(delay) >= 4)
                label += " (" + String(int(std::abs(delay))) + " ms " + (delay < 0 ? "early" : "late") + ")";
            hits.add(label);
        }
        text += "\nBar " + String(int(bar + 1)) + " (" + String(shape.numerator) + "/" +
                String(shape.denominator) + ") " +
                (hits.isEmpty() ? String("has no detected attacks in the analyzed range.") : hits.joinIntoString(", ") + ".");
    }
    return text.substring(0, maxRhythmCharacters);
}

bool numeric(const var &v) { return v.isDouble() || v.isInt() || v.isInt64(); }
bool identifier(const String &s) { return s.isNotEmpty() && s.length() <= 128 && !s.containsAnyOf("\r\n\t"); }
} // namespace

Result captureRhythmGuide(const Session &session, const AudioClipSelection &selection, bool useLoop, int bars,
                          RhythmGuide &output, const std::function<bool()> &cancel)
{
    if (bars != 1 && bars != 2) return Result::fail("Choose one or two bars for the rhythm guide.");
    if (auto r = validateConductor(session); r.failed()) return r;
    if (cancel && cancel()) return Result::fail("Rhythm analysis canceled.");
    const ConductorMap clock(session);
    const auto loopRange = timeline::bounds(session, true, clock);
    std::set<std::pair<int, int>> sources;
    Range<double> available = useLoop ? loopRange : Range<double>{};
    for (int t = 0; t < int(session.tracks.size()); ++t)
    {
        const auto &track = session.tracks[size_t(t)];
        if (track.type != "audio" || track.freeze || (useLoop && track.mute)) continue;
        for (int c = 0; c < int(track.clips.size()); ++c)
        {
            const auto range = span(track.clips[size_t(c)]);
            if (useLoop ? !range.intersects(loopRange) :
                std::find(selection.begin(), selection.end(), std::pair<int, int>{t, c}) == selection.end())
                continue;
            sources.emplace(t, c);
            if (!useLoop) available = available.isEmpty() ? range : available.getUnionWith(range);
        }
    }
    if (sources.empty())
        return Result::fail(useLoop ? "No unfrozen, unmuted audio clips overlap the loop."
                                    : "Select at least one unfrozen audio clip for the rhythm guide.");
    RhythmMeasurement measurement;
    measurement.firstBar = clock.barAt(available.getStart());
    if (available.getEnd() <= clock.barStart(measurement.firstBar + bars - 1))
        return Result::fail("This passage is inside one bar. Choose a one-bar guide or extend the range.");
    measurement.loop = useLoop;
    measurement.beats = available.getIntersectionWith({clock.barStart(measurement.firstBar),
                                                       clock.barStart(measurement.firstBar + bars)});
    Session dry;
    dry.folder = session.folder;
    dry.bpm = session.bpm;
    dry.bars = session.bars;
    dry.tempos = session.tempos;
    dry.meters = session.meters;
    dry.initialNumerator = session.initialNumerator;
    dry.initialDenominator = session.initialDenominator;
    dry.master = 1.f;
    int previous = -1;
    for (const auto &[t, c] : sources)
    {
        if (cancel && cancel()) return Result::fail("Rhythm analysis canceled.");
        const auto &track = session.tracks[size_t(t)];
        const auto &clip = track.clips[size_t(c)];
        if (!span(clip).intersects(measurement.beats)) continue;
        if (auto r = comp::validate(clip); r.failed()) return r;
        if (t != previous)
        {
            auto channel = makeTrack("audio", "Rhythm source", int(dry.tracks.size()));
            channel.gain = 1.f;
            dry.tracks.push_back(std::move(channel));
            previous = t;
        }
        dry.tracks.back().clips.push_back(clip);
        String identity;
        if (auto r = beatmap::portableFingerprint(session, t, c, identity, cancel); r.failed()) return r;
        const auto version = identity + JSON::toString(clipGain::encode(clip.gain), true, 17);
        measurement.sources.push_back({track.id, clip.id,
                                       SHA256(version.toRawUTF8(), version.getNumBytesAsUTF8()).toHexString()});
    }
    std::vector<beatmap::Candidate> attacks;
    if (auto r = beatmap::analyseAudioAttacks(dry, measurement.beats, attacks, cancel); r.failed()) return r;
    if (attacks.empty()) return Result::fail("No clear attacks were found in this passage.");

    std::vector<double> grid;
    for (int bar = measurement.firstBar; bar < measurement.firstBar + bars; ++bar)
    {
        const auto downbeat = clock.barStart(bar), end = clock.barStart(bar + 1);
        for (int cell = 0; downbeat + cell * step < end - 1.e-9; ++cell)
            grid.push_back(downbeat + cell * step);
    }
    std::vector<groove::AudioPulse> pulses;
    const auto origin = clock.beatToSeconds(measurement.beats.getStart());
    for (auto attack : attacks)
    {
        const auto actual = clock.secondsToBeat(origin + attack.seconds);
        const auto right = std::lower_bound(grid.begin(), grid.end(), actual);
        auto cell = right == grid.end() ? std::prev(right) : right;
        if (cell != grid.begin() && actual - *std::prev(cell) < *cell - actual) --cell;
        if (std::abs(actual - *cell) <= step * .5 + 1.e-8)
            pulses.push_back({actual, *cell, attack.strength});
    }
    if (auto r = groove::captureAudio(session, pulses, step, measurement.firstBar, bars, "Measured rhythm",
                                     measurement.groove); r.failed()) return r;
    const auto preview = groove::preview(session, clock.barStart(measurement.firstBar), measurement.groove);
    for (const auto &cell : preview.cells) measurement.timingMs.push_back(cell.shiftMs);
    if (measurement.timingMs.size() != measurement.groove.slots.size())
        return Result::fail("Could not read the measured rhythm in the captured meter.");
    output = {draftText(measurement), std::move(measurement)};
    return Result::ok();
}

String rhythmReviewContext(const RhythmGuide &guide)
{
    if (!guide.measurement) return "Producer rhythm direction";
    const auto &capture = *guide.measurement;
    return String(capture.loop ? "Loop" : "Selected audio") + "   /   Project beats " +
           String(capture.beats.getStart(), 2) + juce::String::fromUTF8(u8"–") + String(capture.beats.getEnd(), 2) + "   /   " +
           String(int(capture.sources.size())) + (capture.sources.size() == 1 ? " clip" : " clips");
}

var encodeRhythmGuide(const RhythmGuide &guide)
{
    auto data = std::make_unique<DynamicObject>();
    data->setProperty("text", guide.text);
    if (guide.measurement)
    {
        const auto &measurement = *guide.measurement;
        data->setProperty("version", 1);
        data->setProperty("startBeat", measurement.beats.getStart());
        data->setProperty("endBeat", measurement.beats.getEnd());
        data->setProperty("firstBar", measurement.firstBar);
        data->setProperty("loop", measurement.loop);
        data->setProperty("groove", groove::encode(measurement.groove));
        Array<var> offsets, sources;
        for (double ms : measurement.timingMs) offsets.add(ms);
        for (const auto &source : measurement.sources)
        {
            auto row = std::make_unique<DynamicObject>();
            row->setProperty("trackId", source.trackId);
            row->setProperty("clipId", source.clipId);
            row->setProperty("fingerprint", source.fingerprint);
            sources.add(var(row.release()));
        }
        data->setProperty("timingMs", offsets);
        data->setProperty("sources", sources);
    }
    return var(data.release());
}

RhythmGuide decodeRhythmGuide(const var &data)
{
    RhythmGuide guide;
    if (!data.isObject() || !data["text"].isString()) return guide;
    guide.text = data["text"].toString().substring(0, maxRhythmCharacters);
    const auto from = double(data["startBeat"]), to = double(data["endBeat"]);
    const auto *offsets = data["timingMs"].getArray(), *sources = data["sources"].getArray();
    RhythmMeasurement measurement;
    measurement.firstBar = int(data["firstBar"]);
    if (int(data["version"]) != 1 || !numeric(data["startBeat"]) || !numeric(data["endBeat"]) ||
        !std::isfinite(from) || !std::isfinite(to) || from < 0. || to <= from || to > maxProjectQuarterNotes ||
        !data["firstBar"].isInt() || measurement.firstBar < 0 || measurement.firstBar >= maxProjectBars ||
        !data["loop"].isBool() || !offsets || !sources || sources->isEmpty() ||
        groove::decode(data["groove"], measurement.groove).failed() || measurement.groove.bars.empty() ||
        offsets->size() != int(measurement.groove.slots.size()))
        return guide;
    measurement.beats = {from, to};
    measurement.loop = bool(data["loop"]);
    for (const auto &value : *offsets)
    {
        if (!numeric(value) || !std::isfinite(double(value))) return guide;
        measurement.timingMs.push_back(double(value));
    }
    for (const auto &row : *sources)
    {
        RhythmSource source{row["trackId"].toString(), row["clipId"].toString(), row["fingerprint"].toString()};
        if (!identifier(source.trackId) || !identifier(source.clipId) || source.fingerprint.length() != 64 ||
            !source.fingerprint.containsOnly("0123456789abcdef")) return guide;
        measurement.sources.push_back(std::move(source));
    }
    guide.measurement = std::move(measurement);
    return guide;
}
} // namespace studio::lyria
