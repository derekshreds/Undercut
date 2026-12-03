#pragma once
#include "../Plugins/VectorSynth.h"
#include "../Plugins/VectorClock.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace studio::vectorTiming
{
using namespace juce;
constexpr double sr = 48000.;
inline void require(bool ok, const String &message)
{
    if (!ok)
        throw std::runtime_error(("Vector clock: " + message).toStdString());
}
struct Score
{
    static double seconds(double beat)
    {
        if (beat <= 4.)
            return beat * .5;
        if (beat <= 8.)
            return 2. + (beat - 4.) * 60. / 84.;
        if (beat <= 12.)
            return seconds(8.) + (60. / 27.) * std::log1p(27. * (beat - 8.) / 84.);
        return seconds(12.) + (beat - 12.) * 60. / 192.;
    }
    static int frame(double beat)
    {
        return int(std::llround(seconds(beat) * sr));
    }
    static double beat(int frame)
    {
        const double t = frame / sr;
        if (t <= 2.)
            return 2. * t;
        if (t <= seconds(8.))
            return 4. + (t - 2.) * 84. / 60.;
        if (t <= seconds(12.))
            return 8. + 84. / 27. * std::expm1((t - seconds(8.)) * 27. / 60.);
        return 12. + (t - seconds(12.)) * 192. / 60.;
    }
    static double tempo(int frame)
    {
        if (frame < Score::frame(4.))
            return 120.;
        if (frame < Score::frame(8.))
            return 84.;
        if (frame < Score::frame(12.))
            return 84. + 27. * (beat(frame) - 8.);
        return 192.;
    }
    static double bar(int frame)
    {
        if (frame < Score::frame(12.))
            return 4. * std::floor((beat(frame) + .000015) / 4.);
        return 12. + 3.5 * std::floor((beat(frame) - 12. + .00003) / 3.5);
    }
};
struct Host final : AudioPlayHead
{
    PositionInfo info;
    Optional<PositionInfo> getPosition() const override
    {
        return info;
    }
};
inline AudioProcessorParameter &get(AudioProcessor &p, const String &label)
{
    for (auto *v : p.getParameters())
        if (v->getName(128) == label)
            return *v;
    throw std::runtime_error(("missing " + label).toStdString());
}
inline void norm(AudioProcessor &p, const String &name, float v)
{
    get(p, name).setValueNotifyingHost(v);
}
inline void patch(AudioProcessor &p)
{
    p.setCurrentProgram(0);
    for (auto n : {"Osc A voices", "Osc B level", "Layer B level", "LFO pitch depth", "LFO filter depth",
                   "Delay mix", "Amplitude attack", "Amplitude release", "Osc A additional unison voices"})
        norm(p, n, 0);
    for (auto n : {"Osc A wave", "Osc A level", "Layer A filter bypass", "Amplitude sustain"})
        norm(p, n, 1);
    norm(p, "Output gain", .5f);
    norm(p, "Arpeggiator division", 1.f / 6);
    norm(p, "Arpeggiator gate", (.55f - .05f) / .95f);
    norm(p, "Arpeggiator swing", .5f);
}
struct NoteTime
{
    int on, off, key;
};
inline std::vector<NoteTime> pattern()
{
    std::vector<NoteTime> result;
    const int keys[]{60, 64, 67};
    auto ticks = [&](double begin, double end, double barLength, int offset) {
        int step = 0;
        for (double bar = begin; bar < end; bar += barLength)
        {
            for (int i = 0;; ++i)
            {
                auto at = [&](int j) { return bar + (j + (j % 2 ? .25 : 0.)) * .5; };
                const double beat = at(i), limit = std::min({at(i + 1), bar + barLength, end});
                if (beat >= bar + barLength || beat >= end)
                    break;
                result.push_back({offset + Score::frame(beat), offset + Score::frame(beat + .55 * (limit - beat)),
                                  keys[step++ % 3]});
            }
        }
    };
    ticks(0, 12, 12, 0);
    ticks(12, 19, 3.5, 0);
    ticks(12, 15.5, 3.5, Score::frame(19) - Score::frame(12));
    return result;
}
inline int fullLength()
{
    return Score::frame(19) + Score::frame(15.5) - Score::frame(12);
}
inline AudioBuffer<float> render(AudioProcessor &p, int maxBlock, bool boundedRamps, const MidiBuffer &events,
                                 bool loop = true, bool irregular = false)
{
    Host head;
    p.setPlayHead(&head);
    p.releaseResources();
    p.setRateAndBufferSizeDetails(sr, maxBlock);
    p.prepareToPlay(sr, maxBlock);
    p.reset();
    const int cut = Score::frame(19), end = loop ? fullLength() : cut;
    AudioBuffer<float> output(2, end + 4096);
    output.clear();
    MidiBuffer midi;
    midi.ensureSize(4096);
    int pass = 0;
    constexpr int irregularBlocks[]{257, 7, 96, 511, 33, 100, 1, 777, 63};
    for (int at = 0; at < output.getNumSamples();)
    {
        int position = loop && at >= cut ? Score::frame(12) + at - cut : at;
        int n = std::min(maxBlock, output.getNumSamples() - at);
        if (irregular)
            n = std::min(n, irregularBlocks[pass++ % int(std::size(irregularBlocks))]);
        if (at < end)
            n = std::min(n, end - at);
        if (loop && at < cut)
            n = std::min(n, cut - at);
        for (double marker : {4., 8., 12., 15.5, 19.})
            if (Score::frame(marker) > position)
                n = std::min(n, Score::frame(marker) - position);
        if (boundedRamps && position >= Score::frame(8.) && position < Score::frame(12.))
            n = std::min(n, 32 - position % 32);
        head.info.setTimeInSamples(irregular ? at : position);
        head.info.setTimeInSeconds(position / sr);
        head.info.setPpqPosition(Score::beat(position));
        head.info.setBpm(Score::tempo(position));
        head.info.setTimeSignature(position >= Score::frame(12.) ? AudioPlayHead::TimeSignature{7, 8}
                                                                 : AudioPlayHead::TimeSignature{4, 4});
        head.info.setPpqPositionOfLastBarStart(Score::bar(position));
        head.info.setIsPlaying(at < end);
        head.info.setIsLooping(loop && at >= Score::frame(12.) && at < end);
        head.info.setLoopPoints(AudioPlayHead::LoopPoints{12., 19.});
        AudioBuffer<float> slice(output.getArrayOfWritePointers(), 2, at, n);
        midi.clear();
        midi.addEvents(events, at, n, -at);
        p.processBlock(slice, midi);
        at += n;
    }
    p.setPlayHead(nullptr);
    return output;
}
inline std::vector<std::pair<int, int>> gates(const AudioBuffer<float> &audio)
{
    std::vector<std::pair<int, int>> result;
    int begin = -1, last = -1;
    const auto *x = audio.getReadPointer(0);
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        if (std::abs(x[i]) > 1.e-8f)
        {
            if (begin < 0)
                begin = i;
            last = i;
        }
        else if (begin >= 0 && i - last >= 96)
        {
            result.emplace_back(begin, last);
            begin = -1;
        }
    }
    if (begin >= 0)
        result.emplace_back(begin, last);
    return result;
}
struct Timing
{
    int attacks = 0, reference = 0, maxAttack = 0, maxRelease = 0;
    float worstSample = 0;
};
inline Timing measureArp(AudioProcessor &p, int block, bool cap, bool irregular = false)
{
    patch(p);
    const auto notes = pattern();
    MidiBuffer chord, authored;
    for (int key : {60, 64, 67})
    {
        chord.addEvent(MidiMessage::noteOn(1, key, .8f), 0);
        chord.addEvent(MidiMessage::noteOff(1, key), fullLength());
    }
    for (auto n : notes)
    {
        authored.addEvent(MidiMessage::noteOn(1, n.key, .8f), n.on);
        authored.addEvent(MidiMessage::noteOff(1, n.key), n.off);
    }
    norm(p, "Arpeggiator order", 0);
    const auto reference = render(p, block, cap, authored, true, irregular);
    norm(p, "Arpeggiator order", .2f);
    const auto active = render(p, block, cap, chord, true, irregular);
    const auto want = gates(reference), got = gates(active);
    require(want.size() == notes.size(), "reference detection failed");
    Timing t;
    t.reference = int(want.size());
    t.attacks = int(got.size());
    for (size_t i = 0; i < std::min(want.size(), got.size()); ++i)
    {
        t.maxAttack = std::max(t.maxAttack, std::abs(got[i].first - want[i].first));
        t.maxRelease = std::max(t.maxRelease, std::abs(got[i].second - want[i].second));
    }
    for (int i = 0; i < active.getNumSamples(); ++i)
        t.worstSample = std::max(t.worstSample, std::abs(active.getSample(0, i) - reference.getSample(0, i)));
    return t;
}
struct LfoResult
{
    double rms, max;
};
inline LfoResult measureLfo(AudioProcessor &p, int block, bool perVoice, bool cap)
{
    patch(p);
    norm(p, "Arpeggiator order", 0);
    norm(p, "Route 1 source", (perVoice ? 13.f : 12.f) / 14);
    norm(p, "Route 1 destination", 4.f / 13);
    norm(p, "Route 1 depth", 1);
    norm(p, "LFO 1 clock division", perVoice ? 0.f : 1.f);
    norm(p, "Voice LFO 2 clock division", perVoice ? 5.f / 11 : 0.f);
    const int start = Score::frame(.37);
    MidiBuffer input;
    input.addEvent(MidiMessage::noteOn(1, 69, .8f), start);
    const auto a = render(p, block, cap, input, false);
    const auto *left = a.getReadPointer(0);
    const auto *right = a.getReadPointer(1);
    const double smooth = 1. - std::exp(-1. / (.006 * sr));
    double value = 0, max = 0, sum = 0;
    int measured = 0;
    for (int t = start; t < Score::frame(19); ++t)
    {
        const auto beat = Score::beat(t);
        const auto cycles = perVoice ? (beat - Score::beat(start)) / .5
                                     : (beat - Score::bar(t)) / (t >= Score::frame(12) ? 3.5 : 4.);
        const auto target = std::sin(MathConstants<double>::twoPi * cycles);
        value = t == start ? target : value + smooth * (target - value);
        const auto l = double(left[t]) * left[t], r = double(right[t]) * right[t];
        if (l + r < 1.e-8)
            continue;
        const auto error = (r - l) / (r + l) - value;
        max = std::max(max, std::abs(error));
        sum += error * error;
        ++measured;
    }
    require(measured > 200000, "silent LFO fixture");
    return {std::sqrt(sum / measured), max};
}
inline int midGateSeek(AudioProcessor &p)
{
    patch(p);
    norm(p, "Arpeggiator order", .2f);
    Host head;
    p.setPlayHead(&head);
    p.releaseResources();
    p.setRateAndBufferSizeDetails(sr, 128);
    p.prepareToPlay(sr, 128);
    p.reset();
    const int seek = 9600, due = 15000;
    AudioBuffer<float> audio(2, due - seek + 512);
    audio.clear();
    auto process = [&](int first, int n, AudioBuffer<float> &dst, bool note) {
        head.info.setTimeInSamples(first);
        head.info.setPpqPosition(first / 24000.);
        head.info.setIsPlaying(true);
        head.info.setBpm(120.);
        head.info.setTimeSignature(AudioPlayHead::TimeSignature{4, 4});
        head.info.setPpqPositionOfLastBarStart(0.);
        MidiBuffer m;
        if (note)
            m.addEvent(MidiMessage::noteOn(1, 69, .8f), 0);
        p.processBlock(dst, m);
    };
    for (int at = 0; at < 2048; at += 128)
    {
        AudioBuffer<float> tmp(2, 128);
        tmp.clear();
        process(at, 128, tmp, at == 0);
    }
    for (int at = 0; at < audio.getNumSamples(); at += 128)
    {
        int n = std::min(128, audio.getNumSamples() - at);
        AudioBuffer<float> part(audio.getArrayOfWritePointers(), 2, at, n);
        process(seek + at, n, part, false);
    }
    p.setPlayHead(nullptr);
    require(audio.getMagnitude(0, 500, due - seek - 500) < 1.e-7f, "off-grid attack after seek into a rest");
    int onset = due - seek;
    while (onset < audio.getNumSamples() && std::abs(audio.getSample(0, onset)) < 1.e-8f)
        ++onset;
    require(onset < due - seek + 3, "next clock attack after seek was lost");
    return onset - (due - seek);
}
inline void transportCoordinates()
{
    vectorClock::Clock c;
    AudioPlayHead::PositionInfo p;
    p.setIsPlaying(true);
    p.setBpm(120.);
    p.setPpqPosition(0.);
    p.setTimeInSamples(0);
    c.update(p, 128, sr);
    p.setPpqPosition(128. / 24000);
    p.setTimeInSamples(8192);
    p.setBpm(60.);
    c.update(p, 128, sr);
    require(!c.discontinuity, "continuous PPQ was restarted on a project sample rebase");
    p.setPpqPosition(4.);
    p.setTimeInSamples(8192 + 128);
    c.update(p, 128, sr);
    require(c.discontinuity, "discontinuous PPQ with a monotonic sample counter was ignored");
    vectorClock::Clock samples;
    AudioPlayHead::PositionInfo only;
    only.setIsPlaying(true);
    only.setBpm(120.);
    only.setTimeInSamples(2000);
    samples.update(only, 128, sr);
    only.setTimeInSamples(2128);
    samples.update(only, 128, sr);
    require(!samples.discontinuity, "sample-only transport falsely restarted");
    only.setTimeInSamples(8000);
    samples.update(only, 128, sr);
    require(samples.discontinuity, "sample-only seek was ignored");
}
inline void check()
{
    transportCoordinates();
    VectorSynth p;
    p.setNonRealtime(true);
    for (int block : {37, 511, 1024})
    {
        auto t = measureArp(p, block, true);
        require(t.attacks == t.reference && t.maxAttack <= 1 && t.maxRelease <= 1,
                "arp timing at " + String(block) + " frames (" + String(t.attacks) + "/" + String(t.reference) +
                    ", " + String(t.maxAttack) + "," + String(t.maxRelease) + ")");
    }
    auto variable = measureArp(p, 777, true, true);
    require(variable.attacks == variable.reference && variable.maxAttack <= 1 && variable.maxRelease <= 1 &&
                variable.worstSample < 1.e-6f,
            "variable blocks or monotonic-sample loop");
    midGateSeek(p);
    for (bool voice : {false, true})
    {
        auto result = measureLfo(p, 511, voice, true);
        require(result.rms < .009 && result.max < .045,
                "synchronized stereo modulation disagrees with beat phase");
    }
    p.setCurrentProgram(21);
    MemoryBlock bytes;
    p.getStateInformation(bytes);
    VectorSynth restored;
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(restored.getCurrentProgram() == 21 && restored.state.getRawParameterValue("lfoSync")->load() == 11 &&
                restored.state.getRawParameterValue("voiceLfoSync")->load() == 6,
            "clock patch state");
    auto xml = AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize()));
    auto legacy = ValueTree::fromXml(*xml);
    for (auto id : {"lfoSync", "voiceLfoSync"})
        legacy.removeChild(legacy.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), bytes);
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(get(restored, "LFO 1 clock division").getValue() == 0 &&
                get(restored, "Voice LFO 2 clock division").getValue() == 0,
            "old state over edited clock");
    p.setCurrentProgram(0);
    require(get(p, "LFO 1 clock division").getValue() == 0 &&
                get(p, "Voice LFO 2 clock division").getValue() == 0,
            "factory free-Hz recall");
}
} // namespace studio::vectorTiming
