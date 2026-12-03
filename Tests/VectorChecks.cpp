#include "../Plugins/VectorSynth.h"
#include "VectorClockChecks.h"
#include "VectorVoiceLfoChecks.h"
#include "VectorVoiceFadeChecks.h"
#include "VectorSourceShapeChecks.h"
#include "VectorLfoContourChecks.h"
#include "VectorMacroResponseChecks.h"
#include "VectorOscillatorRouteChecks.h"
#include "VectorSawBlendChecks.h"
#include "VectorLowRippleChecks.h"
#include "VectorLegatoChecks.h"
#include "VectorVelocityDriveChecks.h"
#include "VectorDeadNoteChecks.h"
#include "VectorFilterSlopeChecks.h"
#include "VectorSlopeMorphChecks.h"
#include "VectorStereoKeyTrackingChecks.h"
#include "VectorKeyTrackingChecks.h"
#include "VectorPitchDriftChecks.h"
#include "VectorPhaseScatterChecks.h"
#include "VectorFilterDriveChecks.h"
#include "VectorFilterEnvelopeVelocityChecks.h"
#include "VectorFilterDecayVelocityChecks.h"
#include "VectorSawSpacingChecks.h"
#include "VectorDetuneCurveChecks.h"
#include "../Plugins/VectorModulation.h"
#include "../Source/Engine/Render.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>
#include <vector>

namespace studio
{
namespace
{
using namespace juce;
constexpr double sampleRate = 48000.;
void requireVector(bool ok, const String &detail)
{
    if (!ok)
        throw std::runtime_error(("Vector Poly: " + detail).toStdString());
}
void parameter(VectorSynth &synth, const String &id, float physicalValue)
{
    auto *p = synth.state.getParameter(id);
    requireVector(p != nullptr, "missing parameter " + id);
    p->setValueNotifyingHost(p->convertTo0to1(physicalValue));
}
void sinePatch(VectorSynth &p)
{
    p.setCurrentProgram(0);
    for (auto edit : std::initializer_list<std::pair<const char *, float>>{{"oscAShape", 3},
                                                                           {"oscATune", 0},
                                                                           {"oscAUnison", 1},
                                                                           {"oscALevel", 100},
                                                                           {"oscBLevel", 0},
                                                                           {"envAmount", 0},
                                                                           {"lfoPitch", 0},
                                                                           {"lfoFilter", 0},
                                                                           {"cutoff", 18000},
                                                                           {"resonance", 0},
                                                                           {"ampAttack", 1},
                                                                           {"ampDecay", 20},
                                                                           {"ampSustain", 100},
                                                                           {"ampRelease", 40},
                                                                           {"delayMix", 0}})
        parameter(p, edit.first, edit.second);
    p.prepareToPlay(sampleRate, 256);
}
AudioBuffer<float> renderVector(VectorSynth &p, int frames, const MidiBuffer &events, int block = 128)
{
    AudioBuffer<float> result(2, frames);
    MidiBuffer midi;
    for (int at = 0; at < frames; at += block)
    {
        const int n = std::min(block, frames - at);
        AudioBuffer<float> view(result.getArrayOfWritePointers(), 2, at, n);
        midi.clear();
        midi.addEvents(events, at, n, -at);
        p.processBlock(view, midi);
        requireVector(midi.isEmpty(), "unexpected output MIDI");
    }
    for (int channel = 0; channel < result.getNumChannels(); ++channel)
        for (int i = 0; i < frames; ++i)
            if (!std::isfinite(result.getSample(channel, i)) || std::abs(result.getSample(channel, i)) > 1.00001f)
                requireVector(false, "unstable output");
    return result;
}
float frequency(const AudioBuffer<float> &audio, int start, int samples)
{
    const auto *x = audio.getReadPointer(0, start);
    int crossings = 0;
    for (int i = 1; i < samples; ++i)
        crossings += x[i - 1] <= 0 && x[i] > 0;
    return (float)(crossings * sampleRate / samples);
}
struct TempoHead final : AudioPlayHead
{
    PositionInfo position;
    Optional<PositionInfo> getPosition() const override { return position; }
};

void classicBassAnchorChecks()
{
    constexpr int block = 128, pivot = 2048, frames = 8192;
    VectorSynth synth;
    const auto* anchor = synth.state.getParameter("classicBassAnchor");
    requireVector(anchor && anchor->getParameterIndex() ==
                  synth.state.getParameter("layerAAccentCutoff")->getParameterIndex() + 1,
                  "Classic bass anchor moved an existing parameter");
    sinePatch(synth);
    parameter(synth, "oscAShape", 0.f);
    parameter(synth, "oscAUnison", 3.f);
    parameter(synth, "oscADetune", 14.f);
    parameter(synth, "oscAWidth", 75.f);

    const auto capture = [&](double rate, int note, float amount, bool sweep) {
        parameter(synth, "classicBassAnchor", amount);
        synth.prepareToPlay(rate, block);
        AudioBuffer<float> audio(2, frames);
        for (int at = 0; at < frames; at += block)
        {
            if (sweep && at == pivot) parameter(synth, "classicBassAnchor", 100.f);
            if (sweep && at == pivot + 2 * block) parameter(synth, "classicBassAnchor", 18.f);
            if (sweep && at == pivot + 3 * block) parameter(synth, "classicBassAnchor", 0.f);
            MidiBuffer midi;
            if (at == 0) midi.addEvent(MidiMessage::noteOn(1, note, uint8(110)), 0);
            AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, at, block);
            synth.processBlock(view, midi);
        }
        return audio;
    };
    const auto difference = [&](const auto& a, const auto& b, int from, int until) {
        auto peak = 0.f;
        for (int channel = 0; channel < 2; ++channel)
            for (int i = from; i < until; ++i)
                peak = std::max(peak, std::abs(a.getSample(channel, i) - b.getSample(channel, i)));
        return peak;
    };
    for (const auto rate : {44100., 48000., 96000.})
    {
        const auto off = capture(rate, 28, 0.f, false);
        const auto on = capture(rate, 28, 100.f, false);
        const auto automated = capture(rate, 28, 0.f, true);
        requireVector(difference(off, automated, 0, pivot + 1) == 0.f &&
                      difference(off, automated, pivot + 1, pivot + 2 * block) > .001f &&
                      difference(off, automated, 4096, frames) == 0.f,
                      "Classic bass anchor automation changed the outgoing sample or failed to return to Off");
        requireVector(difference(on, capture(rate, 28, 100.f, false), 0, frames) == 0.f &&
                      difference(off, on, 1024, frames) > .003f, "Classic bass anchor did not repeat its low-note output");
        requireVector(difference(capture(rate, 72, 0.f, false), capture(rate, 72, 100.f, false), 0, frames) == 0.f,
                      "Classic bass anchor changed an oscillator above the low band");
    }

    parameter(synth, "classicBassAnchor", 68.f);
    MemoryBlock stored;
    synth.getStateInformation(stored);
    parameter(synth, "classicBassAnchor", 0.f);
    synth.setStateInformation(stored.getData(), int(stored.getSize()));
    requireVector(synth.state.getRawParameterValue("classicBassAnchor")->load() == 68.f,
                  "Classic bass anchor did not survive preset recall");
    auto legacy = synth.state.copyState();
    const auto oldAnchor = legacy.getChildWithProperty("id", "classicBassAnchor");
    legacy.removeChild(oldAnchor, nullptr);
    VectorSynth::copyXmlToBinary(*legacy.createXml(), stored);
    synth.setStateInformation(stored.getData(), int(stored.getSize()));
    requireVector(synth.state.getRawParameterValue("classicBassAnchor")->load() == 0.f,
                  "An older preset inherited Classic bass anchor");
}

void lfoDivisionChecks()
{
    constexpr int block = 64, pivot = 27776;
    const auto bass = [=](int initial, std::optional<int> next, bool repeated = false) {
        VectorSynth synth;
        for (int i = 0; i < synth.getNumPrograms(); ++i)
            if (synth.getProgramName(i) == "Motion / Ripple Saw")
                synth.setCurrentProgram(i);
        requireVector(synth.getProgramName(synth.getCurrentProgram()) == "Motion / Ripple Saw",
                      "missing Ripple Saw source for clock edit");
        parameter(synth, "rippleSaw", 90.f);
        parameter(synth, "cutoff", 200.f);
        parameter(synth, "lfoFilter", 24.f);
        parameter(synth, "lfoRate", 2.4f);
        parameter(synth, "lfoSync", float(initial));
        TempoHead head;
        synth.setPlayHead(&head);
        synth.prepareToPlay(sampleRate, block);
        AudioBuffer<float> result(2, pivot + 4800);
        for (int at = 0; at < result.getNumSamples(); at += block)
        {
            head.position.setTimeInSamples(at);
            head.position.setPpqPosition(at * 2. / sampleRate);
            head.position.setPpqPositionOfLastBarStart(0.);
            head.position.setBpm(120.);
            head.position.setIsPlaying(true);
            if (next && at == pivot)
                parameter(synth, "lfoSync", float(*next));
            if (repeated && at == pivot + block)
                parameter(synth, "lfoSync", 0.f);
            MidiBuffer events;
            if (at == 0)
                events.addEvent(MidiMessage::noteOn(1, 33, uint8(105)), 0);
            AudioBuffer<float> part(result.getArrayOfWritePointers(), 2, at,
                                    std::min(block, result.getNumSamples() - at));
            synth.processBlock(part, events);
        }
        synth.setPlayHead(nullptr);
        return result;
    };
    const auto distance = [](const auto& a, const auto& b, int start, int end) {
        float peak = 0.f;
        for (int channel = 0; channel < 2; ++channel)
            for (int i = start; i < end; ++i)
                peak = std::max(peak, std::abs(a.getSample(channel, i) - b.getSample(channel, i)));
        return peak;
    };
    const auto unchanged = bass(5, {});
    const auto faster = bass(5, 3);
    const auto free = bass(5, 0);
    const auto startedFree = bass(0, {});
    const auto joined = bass(0, 3);
    const auto repeated = bass(5, 3, true);
    requireVector(distance(unchanged, faster, 0, pivot + 16) == 0.f &&
                    distance(unchanged, free, 0, pivot + 16) == 0.f &&
                    distance(startedFree, joined, 0, pivot + 16) == 0.f,
                  "clock automation changed the outgoing held-saw segment");
    requireVector(distance(faster, repeated, pivot + block, pivot + block + 16) == 0.f,
                  "rapid clock automation jumped away from the active blend");
    requireVector(distance(unchanged, faster, pivot + 1920, pivot + 4800) > .04f,
                  "the new division did not move the held saw");
}

void rippleAutomationContinuityChecks()
{
    constexpr int block = 128, pivot = 31232, end = pivot + 8192;
    const auto play = [=](const char* id, float initial, std::optional<float> target, bool retarget = false) {
        VectorSynth synth;
        synth.setCurrentProgram(36);
        parameter(synth, "lfoSync", 0.f);
        parameter(synth, "lfoRate", .35f);
        parameter(synth, "rippleSaw", 24.f);
        parameter(synth, id, initial);
        synth.prepareToPlay(sampleRate, block);
        AudioBuffer<float> result(2, end);
        for (int at = 0; at < end; at += block)
        {
            if (target && at == pivot)
                parameter(synth, id, *target);
            if (retarget && at == pivot + block)
                parameter(synth, id, initial);
            MidiBuffer events;
            if (at == 0)
                events.addEvent(MidiMessage::noteOn(1, 33, uint8(105)), 0);
            AudioBuffer<float> part(result.getArrayOfWritePointers(), 2, at, block);
            synth.processBlock(part, events);
        }
        requireVector(synth.keyDown(33) && synth.activeVoices() == 1, "the growl automation disturbed the held bass");
        return result;
    };
    const auto distance = [](const auto& first, const auto& second, int from, int to) {
        float peak = 0.f;
        for (int channel = 0; channel < 2; ++channel)
            for (int i = from; i < to; ++i)
                peak = std::max(peak, std::abs(first.getSample(channel, i) - second.getSample(channel, i)));
        return peak;
    };
    for (const auto& [id, low, high] : {std::tuple{"lfoFilter", 0.f, 32.f}, std::tuple{"rippleSaw", 14.f, 98.f}})
    {
        const auto heldLow = play(id, low, {});
        const auto heldHigh = play(id, high, {});
        const auto rise = play(id, low, high);
        const auto fall = play(id, high, low);
        const auto reverse = play(id, low, high, true);
        requireVector(distance(rise, heldLow, 0, pivot + 16) == 0.f &&
                        distance(fall, heldHigh, 0, pivot + 16) == 0.f,
                      String(id) + " changed the outgoing held-bass filter span");
        requireVector(distance(reverse, rise, 0, pivot + block + 16) == 0.f,
                      String(id) + " jumped when retargeted during the ramp");
        requireVector(distance(rise, heldLow, pivot + 2048, end) > .02f,
                      String(id) + " no longer opened the held bass");
    }
}

void performanceClockChecks()
{
    constexpr int tempoChange = 9107;
    auto beatAt = [=](int frame) {
        return (std::min(frame, tempoChange) * 137. + std::max(0, frame - tempoChange) * 91.) / (60. * sampleRate);
    };
    auto frameAt = [&](double beat) {
        const double change = beatAt(tempoChange);
        return (int)std::llround(beat <= change ? beat * 60. * sampleRate / 137.
                                                : tempoChange + (beat - change) * 60. * sampleRate / 91.);
    };
    struct Pattern
    {
        int mode;
        std::array<int, 8> notes;
    };
    const Pattern examples[]{{1, {60, 64, 69, 72, 76, 81, 60, 64}},
                             {2, {81, 76, 72, 69, 64, 60, 81, 76}},
                             {3, {60, 64, 69, 72, 76, 81, 76, 72}},
                             {4, {69, 60, 64, 81, 72, 76, 69, 60}},
                             {5, {81, 76, 72, 69, 64, 60, 64, 69}}};
    for (const auto &example : examples)
    {
        VectorSynth p;
        TempoHead head;
        sinePatch(p);
        parameter(p, "arpMode", (float)example.mode);
        parameter(p, "arpOctaves", 2);
        parameter(p, "arpGate", 50);
        parameter(p, "arpSwing", 60);
        parameter(p, "arpRate", 3);
        p.setPlayHead(&head);
        p.prepareToPlay(sampleRate, 191);
        MidiBuffer events;
        for (int key : {69, 60, 64})
            events.addEvent(MidiMessage::noteOn(1, key, .9f), 73);
        int cursor = 0;
        auto runTo = [&](int end) {
            while (cursor < end)
            {
                int n = std::min((cursor % 2 == 0 ? 127 : 191), end - cursor);
                if (cursor < tempoChange)
                    n = std::min(n, tempoChange - cursor);
                head.position.setTimeInSamples(cursor);
                head.position.setPpqPosition(beatAt(cursor));
                head.position.setBpm(cursor < tempoChange ? 137. : 91.);
                head.position.setIsPlaying(true);
                AudioBuffer<float> audio(2, n);
                MidiBuffer m;
                m.addEvents(events, cursor, n, -cursor);
                p.processBlock(audio, m);
                cursor += n;
            }
        };
        auto tick = [](int i) { return .25 * (i + (i % 2 ? .2 : 0.)); };
        for (int i = 0; i < 8; ++i)
        {
            const int onset = i == 0 ? 73 : frameAt(tick(i));
            runTo(onset);
            requireVector(!p.keyDown(example.notes[(size_t)i]), "arpeggio triggered before exact tick");
            runTo(onset + 1);
            requireVector(
                p.arpStep() == i && p.arpNote() == example.notes[(size_t)i] && p.keyDown(example.notes[(size_t)i]),
                "wrong arpeggio order or sample offset, mode " + String(example.mode) + " step " + String(i));
            const double start = i == 0 ? beatAt(73) : tick(i);
            const int gate = frameAt(.5 * (start + tick(i + 1)));
            runTo(gate);
            requireVector(p.keyDown(example.notes[(size_t)i]), "gate released too early");
            runTo(gate + 1);
            requireVector(!p.keyDown(example.notes[(size_t)i]), "gate release missed its sample");
        }
        requireVector(std::abs(p.arpTempo() - 91.) < .001, "host tempo change was ignored");
    }
    VectorSynth p;
    TempoHead head;
    sinePatch(p);
    parameter(p, "arpMode", 1);
    parameter(p, "arpRate", 5);
    parameter(p, "arpLatch", 1);
    p.setPlayHead(&head);
    p.prepareToPlay(sampleRate, 127);
    head.position.setIsPlaying(true);
    head.position.setBpm(120.);
    int frame = 0;
    auto block = [&](MidiBuffer events, int n = 127) {
        head.position.setPpqPosition(frame / 24000.);
        head.position.setTimeInSamples(frame);
        AudioBuffer<float> a(2, n);
        p.processBlock(a, events);
        frame += n;
    };
    MidiBuffer hit;
    hit.addEvent(MidiMessage::noteOn(1, 62, .8f), 12);
    hit.addEvent(MidiMessage::noteOff(1, 62), 96);
    block(hit);
    for (int i = 0; i < 48; ++i)
        block({});
    requireVector(p.arpStep() >= 1 && p.arpNote() == 62, "latched chord did not continue");
    hit.clear();
    hit.addEvent(MidiMessage::noteOn(1, 71, .8f), 23);
    block(hit);
    requireVector(p.arpNote() == 71 && p.arpStep() == 0, "new chord failed to replace latch");
    frame = 0;
    block({});
    requireVector(p.arpStep() == 0 && p.arpNote() == 71, "transport jump did not restart the pattern");
    head.position.setIsPlaying(false);
    block({});
    requireVector(p.arpStep() == -1, "latched sequence did not stop with transport");
    parameter(p, "arpLatch", 0);
    hit.clear();
    hit.addEvent(MidiMessage::noteOn(2, 64, .8f), 0);
    hit.addEvent(MidiMessage::controllerEvent(2, 64, 127), 3);
    hit.addEvent(MidiMessage::noteOff(2, 64), 5);
    block(hit);
    block({});
    requireVector(p.arpNote() == 64, "sustain pedal did not hold the arpeggio chord");
    hit.clear();
    hit.addEvent(MidiMessage::controllerEvent(2, 64, 0), 3);
    block(hit);
    requireVector(p.arpStep() == -1, "pedal release left an arpeggio running");
}

void arpStepDynamicsChecks()
{
    VectorSynth synth;
    sinePatch(synth);
    auto* toggle = synth.state.getParameter("arpStepPattern");
    auto* last = synth.state.getParameter("arpStep8Rest");
    requireVector(toggle && toggle->isDiscrete() && toggle->getParameterIndex() == 132 &&
                      last && last->isDiscrete() && last->getParameterIndex() == 156,
                  "arp step parameter registration changed");
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*, float>>{
             {"arpMode", 1}, {"arpGate", 80}, {"arpSwing", 60}, {"arpLatch", 1},
             {"arpStepPattern", 1}, {"arpStep1Gate", 125}, {"arpStep2Rest", 1},
             {"arpStep3Gate", 40}, {"arpStep8Rest", 1}})
        parameter(synth, id, value);
    TempoHead host;
    host.position.setBpm(120.);
    host.position.setIsPlaying(true);
    synth.setPlayHead(&host);
    synth.prepareToPlay(sampleRate, 256);
    int frame = 0;
    MidiBuffer score;
    for (const int note : {40, 43, 47})
    {
        score.addEvent(MidiMessage::noteOn(1, note, .65f), 0);
        score.addEvent(MidiMessage::noteOff(1, note), 211);
    }
    auto through = [&](int end)
    {
        while (frame < end)
        {
            host.position.setPpqPosition(frame / 24000.);
            host.position.setTimeInSamples(frame);
            const int n = std::min(frame % 2 == 0 ? 79 : 153, end - frame);
            MidiBuffer midi;
            midi.addEvents(score, frame, n, -frame);
            AudioBuffer<float> block(2, n);
            synth.processBlock(block, midi);
            frame += n;
        }
    };
    through(7200);
    requireVector(synth.arpStep() == 0 && synth.keyDown(40), "a full-length step missed the swung tick");
    through(7201);
    requireVector(synth.arpStep() == 1 && synth.arpNote() == -1 && !synth.keyDown(40) && !synth.keyDown(43),
                  "a rest did not break the held gate and suppress its note");
    through(12001);
    requireVector(synth.arpStep() == 2 && synth.arpNote() == 47 && synth.keyDown(47),
                  "a rest changed pitch order or stopped the latched pattern");
    parameter(synth, "arpStep3Gate", 150);
    through(14304);
    requireVector(synth.keyDown(47), "accent gate ended early");
    through(14305);
    requireVector(!synth.keyDown(47), "step gate was not latched at onset or rounded to its exact swung sample");
    through(43201);
    requireVector(synth.arpStep() == 7 && synth.arpNote() == -1, "step eight did not read its own rest");
    through(48001);
    requireVector(synth.arpStep() == 0 && synth.arpNote() == 47, "eight-step rhythm and three-note order did not wrap independently");
    frame = 3000;
    score.clear();
    through(7200);
    requireVector(synth.arpStep() == -1, "seek fired an off-grid pattern step");
    through(7201);
    requireVector(synth.arpStep() == 0 && synth.arpNote() == 40, "seek did not rejoin at step one on the swung grid");
    synth.reset();
    requireVector(synth.arpStep() == -1 && synth.arpNote() == -1 && !synth.keyDown(40), "reset left stale pattern state");
    synth.setPlayHead(nullptr);

    VectorSynth bass, restored;
    sinePatch(bass);
    parameter(bass, "arpMode", 1);
    parameter(bass, "arpStepPattern", 1);
    MidiBuffer note;
    note.addEvent(MidiMessage::noteOn(1, 40, .55f), 0);
    auto measure = [&](VectorSynth& voice)
    {
        voice.prepareToPlay(sampleRate, 128);
        return renderVector(voice, 3000, note).getMagnitude(1100, 1500);
    };
    const auto neutral = measure(bass);
    parameter(bass, "arpStep1Accent", 25);
    const auto quiet = measure(bass);
    parameter(bass, "arpStep1Accent", 150);
    const auto loud = measure(bass);
    requireVector(neutral > 3.f * quiet && loud > 1.6f * neutral, "step Accent did not multiply note velocity audibly");
    MemoryBlock state;
    bass.getStateInformation(state);
    restored.setStateInformation(state.getData(), int(state.getSize()));
    const auto recalled = measure(restored);
    requireVector(std::abs(recalled - loud) < .000001f && restored.state.getRawParameterValue("arpStep1Accent")->load() == 150.f,
                   "saved step dynamics did not recall, measured " + String(recalled, 9) + " vs " + String(loud, 9));
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (int i = legacy.getNumChildren(); --i >= 0;)
        if (legacy.getChild(i)["id"].toString().startsWith("arpStep")) legacy.removeChild(i, nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), state);
    restored.setStateInformation(state.getData(), int(state.getSize()));
    requireVector(restored.state.getRawParameterValue("arpStepPattern")->load() == 0.f &&
                      restored.state.getRawParameterValue("arpStep1Accent")->load() == 100.f &&
                      std::abs(measure(restored) - neutral) < .000001f,
                  "an older state inherited the active step pattern");
}

void arpPrintChecks()
{
    VectorSynth synth;
    sinePatch(synth);
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*, float>>{
             {"arpMode", 1}, {"arpRate", 3}, {"arpSwing", 60}, {"arpGate", 80},
             {"arpStepPattern", 1}, {"arpStep1Gate", 125}, {"arpStep2Rest", 1},
             {"arpStep3Gate", 40}, {"arpStep3Accent", 25}})
        parameter(synth, id, value);
    auto serialize = [&](Track& track)
    {
        MemoryBlock bytes;
        synth.getStateInformation(bytes);
        track.instrumentPlugin.state = bytes.toBase64Encoding();
    };
    auto source = makeTrack("midi", "Chord input", 0);
    source.instrument = source.instrumentPlugin.identifier = "vector";
    serialize(source);
    Clip clip;
    clip.name = "Return chord";
    clip.beat = 4.;
    clip.length = 2.;
    clip.notes = {{40, 0., 1.97, .61f, 2}, {43, 0., 1.97, .73f, 3}, {47, 0., 1.97, .64f, 4}};
    source.clips.push_back(clip);
    const auto lane = [&](const char* id, float initial, Point point)
    {
        const auto* p = synth.state.getParameter(id);
        ParameterLane curve;
        curve.instanceId = source.instrumentPlugin.instanceId;
        curve.parameterId = id;
        curve.parameterIndex = p->getParameterIndex();
        curve.parameterName = p->getName(128);
        curve.initialValue = p->convertTo0to1(initial);
        point.value = p->convertTo0to1(point.value);
        curve.points.push_back(point);
        return curve;
    };
    source.parameterLanes = {lane("arpStep3Accent", 25, {4.4, 140}), lane("cutoff", 900, {4.5, 1600})};
    Session session;
    session.bpm = 120.;
    session.tempos = {{4., 120., true}, {6., 154., false}};
    session.tracks.push_back(source);
    Track result;
    auto printed = printVectorArpeggio(session, source.id, clip.id, result);
    requireVector(printed.wasOk(), "could not print a native Vector arrangement: " + printed.getErrorMessage());
    requireVector(result.mute && result.id != source.id && result.instrument == "vector" &&
                      result.instrumentPlugin.instanceId != source.instrumentPlugin.instanceId &&
                      result.clips.size() == 1 && result.clips[0].id != clip.id &&
                      result.clips[0].beat == clip.beat && result.clips[0].length == clip.length &&
                      result.parameterLanes.size() == 1 && result.parameterLanes[0].parameterId == "cutoff" &&
                      result.parameterLanes[0].instanceId == result.instrumentPlugin.instanceId,
                  "the print did not create an independent, muted Vector clip with working tone automation");
    const auto& notes = result.clips[0].notes;
    StringArray timing;
    for (const auto& hit : notes)
        timing.add(String(hit.pitch) + "/" + String(hit.channel) + " " + String(hit.beat, 8) +
                   " +" + String(hit.length, 8) + " @" + String(hit.velocity, 6));
    requireVector(notes.size() == 7 && notes[0].pitch == 40 && notes[0].channel == 2 &&
                      notes[0].beat == 0. && std::abs(notes[0].length - .3) < .0002 &&
                      notes[1].pitch == 47 && notes[1].channel == 4 && std::abs(notes[1].beat - .5) < .0002 &&
                      std::abs(notes[1].length - .096) < .0002 && std::abs(notes[1].velocity - .64f * 1.4f) < .01f,
                  "the print missed the conductor, rest, channel, automated accent or exact gate: " + timing.joinIntoString(", "));
    MemoryBlock patch;
    requireVector(patch.fromBase64Encoding(result.instrumentPlugin.state), "printed Vector patch was unavailable");
    VectorSynth plain;
    plain.setStateInformation(patch.getData(), int(patch.getSize()));
    requireVector(plain.state.getRawParameterValue("arpMode")->load() == 0.f &&
                      synth.state.getRawParameterValue("arpMode")->load() == 1.f &&
                      session.tracks[0].clips[0].notes.size() == 3,
                  "the print changed the input clip or re-armed its own arpeggiator");

    parameter(synth, "arpLatch", 1);
    parameter(synth, "arpStepPattern", 0);
    serialize(session.tracks[0]);
    Clip seed;
    seed.beat = 0.;
    seed.length = .20;
    seed.notes = {{38, 0., .15, .7f, 2}};
    Clip window;
    window.beat = 1.051;
    window.length = .45;
    session.tracks[0].clips = {seed, window};
    printed = printVectorArpeggio(session, source.id, window.id, result);
    requireVector(printed.wasOk() && !result.clips[0].notes.empty() &&
                      result.clips[0].notes.front().beat == 0. && result.clips[0].notes.front().pitch == 38 &&
                      std::abs(result.clips[0].notes.front().length - .189) < .0002,
                  "a previously latched note was not chased and clipped at the start of the print");

    parameter(synth, "arpMode", 0);
    serialize(session.tracks[0]);
    const auto previous = result.id;
    requireVector(printVectorArpeggio(session, source.id, window.id, result).failed() && result.id == previous,
                  "printing an inactive arpeggiator replaced valid MIDI");
}

double crossingFrequency(const AudioBuffer<float> &audio, int centre, int width)
{
    double first = 0, last = 0;
    int count = 0;
    const auto *x = audio.getReadPointer(0);
    for (int i = centre - width / 2; i < centre + width / 2; ++i)
        if (x[i] <= 0 && x[i + 1] > 0)
        {
            const auto pos = i - x[i] / (x[i + 1] - x[i]);
            if (count++ == 0)
                first = pos;
            last = pos;
        }
    requireVector(count >= 2, "too few sine cycles in glide measurement");
    return (count - 1) * sampleRate / (last - first);
}
void monoChecks()
{
    VectorSynth p;
    sinePatch(p);
    parameter(p, "voiceMode", 2);
    parameter(p, "glideTime", 200);
    p.prepareToPlay(sampleRate, 127);
    MidiBuffer m;
    m.addEvent(MidiMessage::noteOn(1, 57, .9f), 0);
    m.addEvent(MidiMessage::noteOn(1, 69, .9f), 4800);
    auto audio = renderVector(p, 18800, m, 127);
    for (auto fraction : {.25, .5, .75, 1.15})
    {
        int centre = 4800 + (int)(fraction * 9600);
        double target = 220. * std::exp2(std::min(1., fraction));
        requireVector(std::abs(crossingFrequency(audio, centre, 1040) / target - 1.) < .014,
                      "portamento failed logarithmic pitch reference");
    }
    requireVector(p.activeVoices() == 1 && p.keyDown(69), "legato allocated an additional voice");
    m.clear();
    m.addEvent(MidiMessage::noteOff(1, 69), 8);
    renderVector(p, 128, m);
    requireVector(p.keyDown(57), "legato did not return to previous held key");
    m.clear();
    m.addEvent(MidiMessage::controllerEvent(1, 64, 127), 0);
    m.addEvent(MidiMessage::noteOn(1, 65, .8f), 3);
    m.addEvent(MidiMessage::noteOff(1, 65), 12);
    m.addEvent(MidiMessage::noteOff(1, 57), 23);
    renderVector(p, 128, m);
    requireVector(p.keyDown(57) && !p.keyDown(65), "sustained mono note jumped to a released key");
    m.clear();
    m.addEvent(MidiMessage::controllerEvent(1, 64, 0), 10);
    renderVector(p, 4000, m);
    requireVector(p.activeVoices() == 0, "sustained mono voice stuck after pedal up");
    for (int priority = 0; priority < 3; ++priority)
    {
        sinePatch(p);
        parameter(p, "voiceMode", 1);
        parameter(p, "notePriority", (float)priority);
        p.prepareToPlay(sampleRate, 128);
        m.clear();
        for (int note : {67, 60, 64})
            m.addEvent(MidiMessage::noteOn(1, note, .8f), 0);
        renderVector(p, 128, m);
        int expected = priority == 0 ? 64 : priority == 1 ? 60 : 67;
        requireVector(p.activeVoices() == 1 && p.keyDown(expected), "incorrect monophonic priority");
    }
    auto attackLevel = [&](int mode) {
        sinePatch(p);
        parameter(p, "voiceMode", (float)mode);
        parameter(p, "ampAttack", 100);
        p.prepareToPlay(sampleRate, 127);
        m.clear();
        m.addEvent(MidiMessage::noteOn(1, 57, .9f), 0);
        m.addEvent(MidiMessage::noteOn(1, 64, .9f), 6400);
        auto a = renderVector(p, 7200, m, 127);
        return a.getRMSLevel(0, 6800, 260);
    };
    requireVector(attackLevel(2) > 4.f * attackLevel(1), "legato and retrigger modes produced the same attack");
    sinePatch(p);
    p.setCurrentProgram(11);
    MemoryBlock saved;
    p.getStateInformation(saved);
    VectorSynth restored;
    restored.setStateInformation(saved.getData(), (int)saved.getSize());
    requireVector(restored.getCurrentProgram() == 11 &&
                      restored.state.getRawParameterValue("arpSwing")->load() == 65,
                  "performance preset did not restore");
    auto legacy = restored.state.copyState();
    for (int i = 31; i < p.getParameters().size(); ++i)
    {
        auto *param = dynamic_cast<HostedAudioProcessorParameter *>(p.getParameters()[i]);
        auto child = legacy.getChildWithProperty("id", param->getParameterID());
        if (child.isValid())
            legacy.removeChild(child, nullptr);
    }
    restored.setCurrentProgram(15);
    legacy.setProperty("program", 0, nullptr);
    auto xml = legacy.createXml();
    requireVector(xml != nullptr, "legacy XML fixture");
    AudioProcessor::copyXmlToBinary(*xml, saved);
    restored.setStateInformation(saved.getData(), (int)saved.getSize());
    requireVector(restored.state.getRawParameterValue("arpMode")->load() == 0 &&
                      restored.state.getRawParameterValue("voiceMode")->load() == 0 &&
                      restored.state.getRawParameterValue("wheelPitch")->load() == 35 &&
                      restored.state.getRawParameterValue("layerBLevel")->load() == 0 &&
                      restored.state.getRawParameterValue("oscAExtra")->load() == 0,
                  "legacy state retained previous performance settings");
}

// A sustained sine chord makes individual stereo-unison frequencies measurable without looking at
// implementation counters. Each oscillator sits in its own frequency band and contributes eight lines.
void switchStateChecks()
{
    VectorSynth p;
    for (const char *id : {"arpLatch", "layerAFilterBypass", "layerBFilterBypass"})
    {
        auto *param = p.state.getParameter(id);
        requireVector(param && param->isBoolean() && param->isDiscrete() && param->getNumSteps() == 2,
                      "switch contract changed");
        for (float saved : {0.f, 1.f})
        {
            param->setValueNotifyingHost(saved);
            MemoryBlock state;
            p.getStateInformation(state);
            param->setValueNotifyingHost(saved == 0.f ? .341265f : .658735f);
            p.setStateInformation(state.getData(), (int)state.getSize());
            requireVector(param->getValue() == saved && p.state.getRawParameterValue(id)->load() == saved,
                          String(id) + " retained a fractional host value on same-bin preset restore");
        }
    }
}
void pulseWidthChecks()
{
    VectorSynth synth;
    constexpr int length = 12000;
    auto partial = [](const AudioBuffer<float>& audio, double hz, int start, int count)
    {
        std::complex<double> energy{};
        for (int i = start; i < start + count; ++i)
        {
            const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * (i - start) / count);
            const auto phase = -MathConstants<double>::twoPi * hz * i / sampleRate;
            energy += window * audio.getSample(0, i) * std::polar(1., phase);
        }
        return energy / double(count);
    };
    auto patch = [&](int selected)
    {
        sinePatch(synth);
        parameter(synth, "layerALevel", selected < 2 ? 100.f : 0.f);
        parameter(synth, "layerBLevel", selected < 2 ? 0.f : 100.f);
        for (auto* id : {"layerAFilterBypass", "layerBFilterBypass", "layerBAmpAttack"})
            parameter(synth, id, 1.f);
        parameter(synth, "layerBAmpSustain", 100.f);
        for (int osc = 0; osc < 4; ++osc)
        {
            const auto id = "osc" + String::charToString(juce_wchar('A' + osc));
            parameter(synth, id + "Tune", 0.f);
            parameter(synth, id + "Shape", 1.f);
            parameter(synth, id + "Unison", 1.f);
            parameter(synth, id + "Level", osc == selected ? 100.f : 0.f);
        }
    };
    MidiBuffer note;
    note.addEvent(MidiMessage::noteOn(1, 69, .9f), 0);
    auto print = [&](int samples, const MidiBuffer& events, int block = 128)
    {
        synth.prepareToPlay(sampleRate, 256);
        return renderVector(synth, samples, events, block);
    };
    const auto hz = MidiMessage::getMidiNoteInHertz(69);
    for (int osc = 0; osc < 4; ++osc)
    {
        patch(osc);
        const auto id = "osc" + String::charToString(juce_wchar('A' + osc)) + "PulseWidth";
        requireVector(synth.state.getParameter(id)->getParameterIndex() == 116 + 2 * osc,
                      "PWM controls must follow the original host parameters");
        const auto square = print(2 * length, note);
        parameter(synth, id, 25.f);
        const auto pulse = print(2 * length, note);
        const auto second = [&](const AudioBuffer<float>& audio)
        {
            return std::abs(partial(audio, 2. * hz, length, length)) /
                   std::abs(partial(audio, hz, length, length));
        };
        requireVector(second(square) < .001 && std::abs(second(pulse) - std::sqrt(.5)) < .003,
                      "pulse width did not expose the expected second harmonic");
        requireVector(std::abs(partial(pulse, 0., length, length)) < .000002,
                      "asymmetric pulse added DC");
    }

    patch(0);
    parameter(synth, "oscAPwmDepth", 25.f);
    parameter(synth, "voiceLfoRate", 1.f);
    parameter(synth, "voiceLfoWave", 0.f);
    const auto moving = print(48000, note);
    const auto harmonic = [&](int at) { return partial(moving, 2. * hz, at - 2048, 4096); };
    const auto high = harmonic(12000), middle = harmonic(24000), low = harmonic(36000);
    requireVector(std::abs(high) > 3. * std::abs(middle) && std::abs(low) > 3. * std::abs(middle) &&
                  (high * std::conj(low)).real() < -.85 * std::abs(high) * std::abs(low),
                  "one-cycle voice LFO did not move the pulse above and below 50%");
    MidiBuffer late;
    late.addEvent(MidiMessage::noteOn(1, 69, .9f), 4096);
    const auto delayed = print(4096 + 48000, late, 256);
    float delta = 0.f;
    for (int i = 0; i < 48000; ++i)
        delta = std::max(delta, std::abs(moving.getSample(0, i) - delayed.getSample(0, i + 4096)));
    requireVector(delta < .000015f, "pulse LFO depended on note's project start or host block size");

    synth.selectComparisonSlot(1);
    parameter(synth, "oscAPulseWidth", 32.f);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    requireVector(restored.activeComparisonSlot() == 1 &&
                  std::abs(restored.state.getRawParameterValue("oscAPulseWidth")->load() - 32.f) < .01f,
                  "preset lost the active comparison width");
    restored.selectComparisonSlot(0);
    const auto parkedWidth = restored.state.getRawParameterValue("oscAPulseWidth")->load();
    const auto parkedDepth = restored.state.getRawParameterValue("oscAPwmDepth")->load();
    requireVector(std::abs(parkedWidth - 50.f) < .01f && std::abs(parkedDepth - 25.f) < .01f,
                  "preset lost the parked comparison PWM, got " + String(parkedWidth) + " / " + String(parkedDepth));

    patch(0);
    const auto square = print(2 * length, note);
    auto old = synth.state.copyState();
    for (int i = old.getNumChildren(); --i >= 0;)
    {
        const auto id = old.getChild(i)["id"].toString();
        if (id.endsWith("PulseWidth") || id.endsWith("PwmDepth")) old.removeChild(i, nullptr);
    }
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    parameter(synth, "oscAPulseWidth", 25.f);
    parameter(synth, "oscAPwmDepth", 35.f);
    synth.setStateInformation(state.getData(), int(state.getSize()));
    const auto recovered = print(2 * length, note);
    requireVector(std::equal(square.getReadPointer(0), square.getReadPointer(0) + 2 * length,
                             recovered.getReadPointer(0)), "an old square preset retained newer PWM settings");

    parameter(synth, "oscAPulseWidth", 30.f);
    parameter(synth, "oscillatorBandwidth", 1.f);
    MidiBuffer higher;
    higher.addEvent(MidiMessage::noteOn(1, 116, .9f), 0);
    const auto bright = print(2 * length, higher);
    const auto highHz = MidiMessage::getMidiNoteInHertz(116);
    requireVector(std::abs(partial(bright, sampleRate - 4. * highHz, length, length)) <
                  .003 * std::abs(partial(bright, highHz, length, length)),
                  "out-of-band pulse harmonic folded back into the treble");
}
void rippleSawChecks()
{
    VectorSynth synth;
    auto* macro = synth.state.getParameter("rippleSaw");
    requireVector(synth.getProgramName(36) == "Motion / Ripple Saw" && macro &&
                  macro->getParameterIndex() == 124 && macro->getName(40) == "Ripple Saw" &&
                  macro->isAutomatable(), "Ripple Saw host automation or factory program identity changed");
    synth.setCurrentProgram(36);
    requireVector(synth.state.getRawParameterValue("rippleSaw")->load() == 0.f,
                  "Ripple Saw must start at its bass position");

    constexpr int block = 128, frames = 192000;
    AudioBuffer<float> audio(2, frames);
    TempoHead head;
    head.position.setBpm(120.);
    head.position.setIsPlaying(true);
    synth.setPlayHead(&head);
    synth.prepareToPlay(sampleRate, block);
    for (int at = 0; at < frames; at += block)
    {
        head.position.setTimeInSamples(at);
        head.position.setPpqPosition(at / 24000.);
        parameter(synth, "rippleSaw", std::clamp((at - 48000) / 480.f, 0.f, 100.f));
        AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, at, block);
        MidiBuffer events;
        if (at == 0) events.addEvent(MidiMessage::noteOn(1, 45, .86f), 0);
        synth.processBlock(view, events);
    }
    requireVector(synth.activeVoices() == 1 && synth.keyDown(45), "macro automation restarted or removed the held note");

    constexpr int span = 3072;
    auto measure = [&](int centre, int first, int last, bool side)
    {
        double power = 0.;
        for (int harmonic = first; harmonic <= last; ++harmonic)
        {
            std::complex<double> partial{};
            for (int i = 0; i < span; ++i)
            {
                const int frame = centre - span / 2 + i;
                const float l = audio.getSample(0, frame), r = audio.getSample(1, frame);
                const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / span);
                const auto phase = MathConstants<double>::twoPi * 110. * harmonic * frame / sampleRate;
                partial += window * (side ? l - r : l + r) * std::polar(1., phase);
            }
            power += std::norm(partial);
        }
        return std::sqrt(power) / span;
    };
    const auto dry = measure(30000, 1, 1, false);
    const auto open = measure(111000, 5, 10, false);
    const auto closed = measure(117000, 5, 10, false);
    const auto side = measure(111000, 3, 9, true);
    requireVector(dry > .01 && measure(30000, 3, 9, true) < .00001 && side > .001,
                  "bass-to-saw transition did not widen the harmonics");
    const auto bassHarmonics = measure(30000, 5, 10, false);
    requireVector(open > 5. * bassHarmonics && open > 2. * closed,
                  "eighth-note ripple was too weak. Bass " + String(bassHarmonics, 6) +
                  ", open " + String(open, 6) + ", closed " + String(closed, 6));
    for (int at = 30000; at <= 167000; at += 3000)
        requireVector(measure(at, 1, 1, false) > .45 * dry, "Ripple Saw lost its playable fundamental");

    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    requireVector(restored.getCurrentProgram() == 36 && restored.state.getRawParameterValue("rippleSaw")->load() == 100.f,
                  "Ripple Saw automation value did not persist");
}

void rippleWheelChecks()
{
    constexpr int frames = 48000, openAt = 4793, closeAt = 32011;
    VectorSynth saw, wheel;
    saw.setCurrentProgram(36);
    wheel.setCurrentProgram(37);
    auto* depth = wheel.state.getParameter("rippleWheelDepth");
    requireVector(wheel.getProgramName(37) == "Motion / Ripple Wheel" && depth && depth->isAutomatable() &&
                      depth->getParameterIndex() == 125 && wheel.state.getRawParameterValue("rippleWheelDepth")->load() == 100.f,
                  "Ripple Wheel patch or host parameter identity changed");
    auto phrase = [&](int controllerChannel, bool mpe = false)
    {
        MidiBuffer events;
        if (mpe)
        {
            events.addEvent(MidiMessage::controllerEvent(1, 101, 0), 0);
            events.addEvent(MidiMessage::controllerEvent(1, 100, 6), 0);
            events.addEvent(MidiMessage::controllerEvent(1, 6, 2), 0);
        }
        events.addEvent(MidiMessage::noteOn(2, 45, .86f), 3);
        events.addEvent(MidiMessage::controllerEvent(controllerChannel, 1, 127), openAt);
        events.addEvent(MidiMessage::controllerEvent(controllerChannel, 121, 0), closeAt);
        return events;
    };
    auto render = [&](VectorSynth& synth, const MidiBuffer& events)
    {
        synth.prepareToPlay(sampleRate, 128);
        return renderVector(synth, frames, events);
    };
    auto equal = [](const AudioBuffer<float>& first, const AudioBuffer<float>& second, int count)
    {
        for (int channel = 0; channel < 2; ++channel)
            if (!std::equal(first.getReadPointer(channel), first.getReadPointer(channel) + count,
                            second.getReadPointer(channel))) return false;
        return true;
    };
    auto stereoDifference = [](const AudioBuffer<float>& audio, int at)
    {
        constexpr int count = 4096;
        float power = 0.f;
        for (int i = at; i < at + count; ++i)
        {
            const auto side = audio.getSample(0, i) - audio.getSample(1, i);
            power += side * side;
        }
        return std::sqrt(power / float(count));
    };

    const auto legacy = render(saw, phrase(2));
    const auto swept = render(wheel, phrase(2));
    requireVector(equal(swept, legacy, openAt), "a stationary wheel changed the bass before the exact CC1 position");
    requireVector(stereoDifference(swept, 22000) > .001f && stereoDifference(swept, 42000) < .00001f &&
                      wheel.keyDown(45) && wheel.activeVoices() == 1 && wheel.liveRippleOffset() == 0.f,
                  "CC1 failed to open the held saw or CC121 failed to return it to bass");
    requireVector(equal(render(wheel, phrase(4)), legacy, frames), "a different MIDI channel opened this voice");
    const auto member = render(wheel, phrase(2, true));
    requireVector(equal(render(wheel, phrase(1, true)), member, frames), "MPE master CC1 did not reach its member voice");

    constexpr int boundary = 30208, turn = boundary + 128, span = 16;
    auto wheelEdit = [&](int initial, bool open, bool close, int block)
    {
        MidiBuffer events;
        events.addEvent(MidiMessage::controllerEvent(2, 1, initial), 0);
        events.addEvent(MidiMessage::noteOn(2, 33, uint8(113)), 0);
        if (open)
            events.addEvent(MidiMessage::controllerEvent(2, 1, 127), boundary);
        if (close)
            events.addEvent(MidiMessage::controllerEvent(2, 121, 0), open ? turn : boundary);
        wheel.prepareToPlay(sampleRate, block);
        return renderVector(wheel, frames, events, block);
    };
    const auto closedBass = wheelEdit(0, false, false, 64);
    const auto openedSaw = wheelEdit(127, false, false, 64);
    const auto opening = wheelEdit(0, true, false, 64);
    const auto closing = wheelEdit(127, false, true, 64);
    const auto reversing = wheelEdit(0, true, true, 64);
    requireVector(equal(opening, closedBass, boundary + span) &&
                      equal(closing, openedSaw, boundary + span) &&
                      equal(reversing, opening, turn + span),
                  "CC1 or Reset Controllers changed the outgoing held-bass span");
    requireVector(equal(reversing, wheelEdit(0, true, true, 128), frames),
                  "CC1 reversal changed between 64 and 128-frame callbacks");

    parameter(wheel, "rippleSaw", 35.f);
    parameter(wheel, "rippleWheelDepth", 75.f);
    MemoryBlock bytes;
    wheel.getStateInformation(bytes);
    VectorSynth restored;
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    requireVector(restored.getCurrentProgram() == 37 &&
                      std::abs(restored.state.getRawParameterValue("rippleSaw")->load() - 35.f) < .001f &&
                      std::abs(restored.state.getRawParameterValue("rippleWheelDepth")->load() - 75.f) < .001f,
                  "Ripple Wheel recalled the wrong automation base or depth");

    MidiBuffer held;
    held.addEvent(MidiMessage::controllerEvent(2, 1, 127), 0);
    held.addEvent(MidiMessage::noteOn(2, 45, .86f), 3);
    render(restored, held);
    requireVector(std::abs(restored.liveRippleOffset() - .65f) < .001f &&
                      std::abs(restored.state.getRawParameterValue("rippleSaw")->load() - 35.f) < .001f &&
                      restored.getTailLengthSeconds() >= .17,
                  "CC1 exceeded the available headroom, wrote automation or omitted the octave layer's release");

    auto old = saw.state.copyState();
    old.removeChild(old.getChildWithProperty("id", "rippleWheelDepth"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    requireVector(restored.state.getRawParameterValue("rippleWheelDepth")->load() == 0.f &&
                      equal(render(restored, phrase(2)), legacy, frames),
                  "an earlier Ripple Saw preset inherited a live wheel assignment");
}

void hardSyncChecks()
{
    VectorSynth p;
    auto* mix = p.state.getParameter("oscBSyncMix");
    auto* pitch = p.state.getParameter("oscBSyncPitch");
    requireVector(p.getProgramName(39) == "Motion / Sync Arc" && mix && pitch &&
                  mix->getParameterIndex() == 128 && pitch->getParameterIndex() == 129 &&
                  mix->isAutomatable() && pitch->isAutomatable(), "hard-sync automation identity changed");
    sinePatch(p);
    parameter(p, "oscALevel", 0.f);
    parameter(p, "oscBLevel", 100.f);
    parameter(p, "oscBShape", 3.f);
    parameter(p, "oscBTune", 7.f);
    parameter(p, "oscBUnison", 1.f);
    parameter(p, "layerAFilterBypass", 1.f);
    parameter(p, "oscBSyncPitch", 12.f);
    constexpr int frames = 48000, pitchLane = 45, block = 128;
    auto hold = [&](VectorSynth& synth, int note)
    {
        synth.prepareToPlay(sampleRate, block);
        MidiBuffer events;
        events.addEvent(MidiMessage::noteOn(1, note, .88f), 0);
        return renderVector(synth, frames, events, block);
    };
    auto partial = [&](const AudioBuffer<float>& audio, double frequency, int first = 12000)
    {
        constexpr int count = 24000;
        std::complex<double> value{};
        for (int i = 0; i < count; ++i)
        {
            const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / count);
            const auto phase = MathConstants<double>::twoPi * frequency * i / sampleRate;
            value += window * double(audio.getSample(0, first + i)) * std::polar(1., phase);
        }
        return 4. * std::abs(value) / count;
    };

    const double natural = MidiMessage::getMidiNoteInHertz(pitchLane + 7);
    const auto ordinary = hold(p, pitchLane);
    parameter(p, "oscBSyncMix", 100.f);
    const auto octave = hold(p, pitchLane);
    requireVector(partial(ordinary, natural) > .05 && partial(octave, natural) < .00001 &&
                  partial(octave, 220.) > .05 && partial(octave, 110.) < .00001,
                  "the sync slave failed to follow the master period instead of Osc B tune");
    parameter(p, "oscATune", 12.f);
    requireVector(partial(hold(p, pitchLane), 440.) > .05, "Osc A's tuning did not move the sync master");
    parameter(p, "oscATune", 0.f);

    p.prepareToPlay(sampleRate, block);
    AudioBuffer<float> sweep(2, frames * 2);
    for (int at = 0; at < sweep.getNumSamples(); at += block)
    {
        const auto count = std::min(block, sweep.getNumSamples() - at);
        AudioBuffer<float> part(sweep.getArrayOfWritePointers(), 2, at, count);
        MidiBuffer input;
        if (at == 0) input.addEvent(MidiMessage::noteOn(1, pitchLane, .88f), 0);
        parameter(p, "oscBSyncPitch", 12.f + 6.f * std::clamp((at - 36000) / 12000.f, 0.f, 1.f));
        p.processBlock(part, input);
    }
    requireVector(p.keyDown(pitchLane) && p.activeVoices() == 1 &&
                  partial(sweep, 330., 12000) < .00001 && partial(sweep, 330., 60000) > .04,
                  "sync pitch automation failed to sweep harmonics on the same held note");

    constexpr int treble = 107;
    const auto highHz = MidiMessage::getMidiNoteInHertz(treble);
    parameter(p, "oscBSyncPitch", 32.f);
    const auto high = hold(p, treble);
    const double audible = partial(high, highHz) + partial(high, 2. * highHz) + partial(high, 3. * highHz);
    const auto alias = std::max(partial(high, sampleRate - 7. * highHz), partial(high, sampleRate - 8. * highHz));
    requireVector(audible > .01 && alias < .0009 * audible, "hard-reset harmonics reflected below Nyquist");

    p.setCurrentProgram(39);
    MemoryBlock state;
    p.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    const auto authored = hold(p, pitchLane);
    const auto recalled = hold(restored, pitchLane);
    requireVector(restored.getCurrentProgram() == 39 && std::equal(authored.getReadPointer(0),
                  authored.getReadPointer(0) + authored.getNumSamples(), recalled.getReadPointer(0)),
                  "the stored hard-sync preset changed its rendered sound");

    p.setCurrentProgram(37);
    const auto previous = hold(p, pitchLane);
    auto legacy = p.state.copyState();
    for (const char* id : {"oscBSyncMix", "oscBSyncPitch"})
        legacy.removeChild(legacy.getChildWithProperty("id", id), nullptr);
    state.reset();
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), state);
    restored.setStateInformation(state.getData(), int(state.getSize()));
    const auto fromOld = hold(restored, pitchLane);
    requireVector(restored.state.getRawParameterValue("oscBSyncMix")->load() == 0.f &&
                  std::equal(previous.getReadPointer(0), previous.getReadPointer(0) + previous.getNumSamples(),
                             fromOld.getReadPointer(0)), "archived patch inherited hard sync");
}
void dualLayerChecks()
{
    VectorSynth p;
    sinePatch(p);
    auto *oldUnison = p.state.getParameter("oscAUnison");
    requireVector(oldUnison->getNumSteps() == 4 && std::abs(oldUnison->convertFrom0to1(2.f / 3.f) - 3.f) < .001f,
                  "legacy unison automation range was remapped");
    parameter(p, "layerALevel", 100);
    parameter(p, "layerBLevel", 100);
    parameter(p, "output", -17);
    for (auto e : std::initializer_list<std::pair<const char *, float>>{{"layerBCutoff", 18000},
                                                                        {"layerBResonance", 0},
                                                                        {"layerBEnvAmount", 0},
                                                                        {"layerBAmpAttack", 1},
                                                                        {"layerBAmpDecay", 2},
                                                                        {"layerBAmpSustain", 100},
                                                                        {"layerBAmpRelease", 650}})
        parameter(p, e.first, e.second);
    const int tuning[]{0, 7, 12, 19};
    for (int o = 0; o < 4; ++o)
    {
        const auto id = "osc" + String::charToString((juce_wchar)('A' + o));
        parameter(p, id + "Shape", 3);
        parameter(p, id + "Tune", (float)tuning[o]);
        parameter(p, id + "Level", 100);
        parameter(p, id + "Unison", o < 2 ? 4 : 8);
        if (o < 2)
            parameter(p, id + "Extra", 4);
        parameter(p, id + "Detune", 38);
        parameter(p, id + "Width", 100);
    }
    p.prepareToPlay(sampleRate, 191);
    MidiBuffer m;
    m.addEvent(MidiMessage::noteOn(1, 69, .88f), 0);
    auto sound = renderVector(p, 86000, m, 191);
    auto magnitude = [&](double hz) {
        double power = 0.;
        constexpr int length = 65536;
        for (int ch = 0; ch < 2; ++ch)
        {
            double re = 0, im = 0;
            auto *src = sound.getReadPointer(ch, 16000);
            for (int i = 0; i < length; ++i)
            {
                double a = MathConstants<double>::twoPi * i / length;
                auto value = src[i] * (.5 - .5 * std::cos(a));
                a = MathConstants<double>::twoPi * i * hz / sampleRate;
                re += value * std::cos(a);
                im += value * std::sin(a);
            }
            power += re * re + im * im;
        }
        return std::sqrt(power) / length;
    };
    for (int o = 0; o < 4; ++o)
        for (int u = 0; u < 8; ++u)
        {
            const double spread = 2. * u / 7. - 1.;
            double f = 440. * std::exp2((tuning[o] + spread * .38) / 12.);
            requireVector(magnitude(f) > .002f, "missing spectral line of oscillator " + String(o + 1) +
                                                    " unison lane " + String(u + 1));
        }
    parameter(p, "layerAFilterBypass", 1);
    parameter(p, "layerBFilterBypass", 1);
    // Extreme note and maximal unison: seventh harmonic is above Nyquist and must not fold back.
    for (int o = 0; o < 4; ++o)
    {
        for (int j = 0; j < 4; ++j)
        {
            String id = "osc" + String::charToString((juce_wchar)('A' + j));
            parameter(p, id + "Level", j == o ? 100 : 0);
            parameter(p, id + "Shape", 0);
            parameter(p, id + "Tune", 0);
            parameter(p, id + "Detune", 0);
        }
        p.prepareToPlay(sampleRate, 127);
        m.clear();
        m.addEvent(MidiMessage::noteOn(1, 108, .8f), 0);
        sound = renderVector(p, 82000, m, 127);
        double hz = MidiMessage::getMidiNoteInHertz(108);
        requireVector(magnitude(sampleRate - 7. * hz) < .002 * magnitude(hz),
                      "folded harmonic in expanded oscillator/unison path");
    }
    // At C7, H9 is 18.84 kHz and is still legal at 48 kHz. Smooth preserves the legacy
    // voicing; Extended must restore that saw partial without creating its H23 fold at 139 Hz.
    parameter(p, "oscillatorBandwidth", 1);
    parameter(p, "oscDLevel", 100);
    parameter(p, "oscDUnison", 1);
    parameter(p, "oscDWidth", 0);
    p.prepareToPlay(sampleRate, 127);
    m.clear();
    m.addEvent(MidiMessage::noteOn(1, 96, .9f), 0);
    sound = renderVector(p, 82000, m, 127);
    const double fundamental = MidiMessage::getMidiNoteInHertz(96), base = magnitude(fundamental);
    requireVector(std::abs(magnitude(9 * fundamental) / base - 1. / 9.) < .003,
                  "Extended bandwidth omitted a legal upper partial");
    requireVector(magnitude(std::abs(sampleRate - 23 * fundamental)) / base < .0002,
                  "Extended bandwidth introduced a folded saw component");
    p.setCurrentProgram(16);
    parameter(p, "delayMix", 0);
    parameter(p, "output", -18);
    parameter(p, "ampRelease", 30);
    parameter(p, "layerBAmpRelease", 820);
    m.clear();
    m.addEvent(MidiMessage::noteOn(1, 62, .8f), 0);
    m.addEvent(MidiMessage::noteOff(1, 62), 6200);
    auto get = [&](float a, float b) {
        parameter(p, "layerALevel", a);
        parameter(p, "layerBLevel", b);
        p.prepareToPlay(sampleRate, 127);
        return renderVector(p, 23000, m, 127);
    };
    auto both = get(64, 67), a = get(64, 0), b = get(0, 67);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 23000; ++i)
            if (std::abs(both.getSample(ch, i) - a.getSample(ch, i) - b.getSample(ch, i)) > .000003f)
                requireVector(false, "layer mix is not independent before master FX");
    requireVector(a.getMagnitude(12000, 2400) < .00001f && b.getMagnitude(12000, 2400) > .00005f,
                  "layer B release did not outlive layer A");
    parameter(p, "layerBFilterMode", 2);
    parameter(p, "layerBCutoff", 9800);
    auto highpass = get(0, 67);
    requireVector(std::abs(b.getRMSLevel(0, 100, 3100) - highpass.getRMSLevel(0, 100, 3100)) > .0003f,
                  "independent layer B filter mode/cutoff had no effect");
    parameter(p, "layerBFilterBypass", 1);
    auto rawB = get(0, 67);
    auto unchangedA = get(64, 0);
    requireVector(
        std::equal(a.getReadPointer(0), a.getReadPointer(0) + a.getNumSamples(), unchangedA.getReadPointer(0)),
        "B bypass changed A");
    requireVector(std::abs(rawB.getRMSLevel(0, 100, 3100) - highpass.getRMSLevel(0, 100, 3100)) > .001f,
                  "B bypass did not remove its filter");
    parameter(p, "cutoff", 65.f);
    parameter(p, "envAmount", 0.f);
    auto closedA = get(64, 0);
    parameter(p, "layerAFilterBypass", 1);
    auto rawA = get(64, 0);
    auto unchangedB = get(0, 67);
    requireVector(std::equal(rawB.getReadPointer(0), rawB.getReadPointer(0) + rawB.getNumSamples(),
                             unchangedB.getReadPointer(0)),
                  "A bypass changed B");
    requireVector(std::abs(rawA.getRMSLevel(0, 100, 3100) - closedA.getRMSLevel(0, 100, 3100)) > .001f,
                  "A bypass did not remove its filter");
    p.setCurrentProgram(15);
    MemoryBlock bytes;
    p.getStateInformation(bytes);
    VectorSynth restored;
    restored.setStateInformation(bytes.getData(), (int)bytes.getSize());
    requireVector(restored.getCurrentProgram() == 15 &&
                      restored.state.getRawParameterValue("oscCUnison")->load() == 8 &&
                      restored.state.getRawParameterValue("layerBLevel")->load() == 62,
                  "dual-layer program did not restore");
    for (double sr : {44100., 48000., 96000., 192000.})
    {
        for (int o = 0; o < 4; ++o)
        {
            String id = "osc" + String::charToString((juce_wchar)('A' + o));
            parameter(p, id + "Unison", o < 2 ? 4 : 8);
            if (o < 2)
                parameter(p, id + "Extra", 4);
        }
        p.prepareToPlay(sr, 127);
        m.clear();
        for (int i = 0; i < 16; ++i)
            m.addEvent(MidiMessage::noteOn(1, 32 + 5 * i, .88f), i * 2);
        renderVector(p, 2048, m, 127);
        requireVector(p.activeVoices() == 16, "maximal 512-lane chord lost notes");
    }
}
void modulationMatrixChecks()
{
    using namespace vectorMod;
    VectorSynth p;
    requireVector(p.getNumPrograms() >= 41 && p.getParameters().size() >= 196 && p.supportsMPE(),
                  "matrix registration");
    auto patch = [&] {
        sinePatch(p);
        parameter(p, "wheelPitch", 0);
        parameter(p, "wheelFilter", 0);
        parameter(p, "layerAFilterBypass", 1);
        parameter(p, "output", -18);
    };
    auto route = [&](int slot, Source source, int layer, Target target, float amount) {
        parameter(p, id(slot, "Source"), float(source));
        parameter(p, id(slot, "Target"), float(layer * targetCount + target));
        parameter(p, id(slot, "Depth"), amount);
    };
    auto render = [&](const MidiBuffer &events, int count = 32768) {
        p.prepareToPlay(48000, 128);
        return renderVector(p, count, events);
    };
    auto maxDiff = [](const AudioBuffer<float> &a, const AudioBuffer<float> &b, int start, int n) {
        float diff = 0.f;
        for (int c = 0; c < 2; ++c)
            for (int i = start; i < start + n; ++i)
                diff = std::max(diff, std::abs(a.getSample(c, i) - b.getSample(c, i)));
        return diff;
    };
    patch();
    MidiBuffer m;
    m.addEvent(MidiMessage::noteOn(2, 69, .8f), 0);
    m.addEvent(MidiMessage::channelPressureChange(2, 127), 8192);
    p.showRouteActivity(true);
    for (float amount : {100.f, -100.f, 50.f})
    {
        route(0, pressure, 0, pitch, amount);
        auto result = render(m);
        requireVector(std::abs(frequency(result, 1024, 6900) - 440) < 9 &&
                          std::abs(frequency(result, 12288, 20000) - 440 * std::exp2(amount * .01f)) < 4,
                      "bipolar per-voice pitch mapping");
        requireVector(std::abs(p.routeActivity(0) - .01f * amount) < .0001f, "live route meter");
    }
    route(0, pressure, 0, pan, 100);
    m.clear();
    m.addEvent(MidiMessage::noteOn(2, 69, .8f), 0);
    m.addEvent(MidiMessage::channelPressureChange(3, 127), 4200);
    const auto other = render(m);
    MidiBuffer simple;
    simple.addEvent(MidiMessage::noteOn(2, 69, .8f), 0);
    const auto neutral = render(simple);
    requireVector(maxDiff(other, neutral, 0, 32768) == 0, "pressure crossed MIDI channels");
    m.addEvent(MidiMessage::channelPressureChange(2, 127), 8192);
    m.addEvent(MidiMessage::controllerEvent(2, 121, 0), 23040);
    const auto steered = render(m);
    requireVector(maxDiff(steered, neutral, 0, 8192) == 0 &&
                      steered.getRMSLevel(0, 19500, 2000) < .003f * steered.getRMSLevel(1, 19500, 2000) &&
                      std::abs(steered.getRMSLevel(0, 28700, 2000) - steered.getRMSLevel(1, 28700, 2000)) < .0001f,
                  "sample-timed pan, smoothing, or controller reset");
    requireVector(maxDiff(steered, neutral, 8192, 1) < .001f, "controller event stepped the output");
    route(0, polyPressure, 0, pan, 100);
    auto keyRun = [&](int key) {
        auto events = simple;
        events.addEvent(MidiMessage::aftertouchChange(2, key, 127), 8192);
        return render(events);
    };
    const auto wrongKey = keyRun(68), rightKey = keyRun(69);
    requireVector(maxDiff(wrongKey, neutral, 0, 32768) == 0 &&
                      rightKey.getRMSLevel(0, 19500, 2000) < .003f * rightKey.getRMSLevel(1, 19500, 2000),
                  "poly aftertouch did not stay with its channel and key");
    route(0, slide, 1, pan, 100);
    m = simple;
    m.addEvent(MidiMessage::controllerEvent(2, 74, 127), 8192);
    requireVector(maxDiff(render(m), neutral, 0, 32768) < 1.e-6f, "silent layer modulation leaked into A");
    patch();
    route(0, velocity, 0, pitch, 100);
    auto velocityAudio = render(simple);
    requireVector(std::abs(frequency(velocityAudio, 8000, 20000) - 440 * std::exp2(.8)) < 6, "raw velocity route");
    route(1, velocity, 0, pitch, -100);
    requireVector(std::abs(frequency(render(simple), 8000, 20000) - 440) < 4, "opposite routes did not cancel");
    patch();
    route(0, lfo2, 0, pan, 100);
    parameter(p, "voiceLfoRate", 4);
    parameter(p, "voiceLfoWave", 3);
    auto lfo = render(simple);
    requireVector(lfo.getRMSLevel(1, 2800, 1600) > 20 * lfo.getRMSLevel(0, 2800, 1600) &&
                      lfo.getRMSLevel(0, 9800, 1600) > 20 * lfo.getRMSLevel(1, 9800, 1600),
                  "voice LFO phase or rate");
    patch();
    route(0, filterB, 0, pan, 100);
    parameter(p, "layerBFilterAttack", 100);
    parameter(p, "layerBFilterSustain", 100);
    const auto crossEnvelope = render(simple);
    requireVector(crossEnvelope.getRMSLevel(0, 18000, 1000) < .003f * crossEnvelope.getRMSLevel(1, 18000, 1000),
                  "silent B filter envelope failed to modulate A");
    patch();
    route(0, keyPosition, 0, pitch, 100);
    auto keyed = render(simple);
    requireVector(std::abs(frequency(keyed, 8000, 20000) - 440 * std::exp2(9. / 48)) < 5,
                  "keyboard position scaling");
    patch();
    route(0, random, 0, finePitch, 100);
    const auto r1 = render(simple), r2 = render(simple);
    requireVector(maxDiff(r1, r2, 0, 32768) == 0 && maxDiff(r1, neutral, 0, 32768) > .005,
                  "per-note random recall");

    // Each destination has an audible physical scale. Isolate both layers
    // so an accidental hard-wiring of a destination to A cannot pass.
    for (int layer : {0, 1})
    {
        patch();
        parameter(p, "layerALevel", layer ? 0 : 100);
        parameter(p, "layerBLevel", layer ? 100 : 0);
        const String a = layer ? "oscC" : "oscA", b = layer ? "oscD" : "oscB";
        parameter(p, a + "Shape", 3);
        parameter(p, a + "Unison", 1);
        parameter(p, a + "Level", 100);
        parameter(p, a + "Tune", 0);
        parameter(p, b + "Level", 0);
        parameter(p, "layerBAmpAttack", 1);
        parameter(p, "layerBAmpSustain", 100);
        parameter(p, "layerBFilterBypass", 1);
        parameter(p, "layerBEnvAmount", 0);
        auto full = simple;
        full.addEvent(MidiMessage::channelPressureChange(2, 127), 0);
        const auto dry = render(full);
        route(0, pressure, layer, gain, -50);
        const auto trimmed = render(full);
        const auto ratio = trimmed.getRMSLevel(0, 12000, 12000) / dry.getRMSLevel(0, 12000, 12000);
        requireVector(std::abs(20 * std::log10(ratio) + 12) < .015, "per-layer gain depth");
        route(0, pressure, layer, finePitch, 100);
        requireVector(std::abs(frequency(render(full), 8000, 20000) - 466.164) < 4, "per-layer fine pitch");
        parameter(p, a + "Level", 0);
        parameter(p, b + "Level", 100);
        parameter(p, b + "Shape", 3);
        parameter(p, b + "Unison", 1);
        parameter(p, b + "Tune", 0);
        route(0, pressure, layer, oscillator2Pitch, 100);
        requireVector(std::abs(frequency(render(full), 8000, 20000) - 880) < 4, "independent oscillator 2 pitch");
        parameter(p, layer ? "layerBFilterBypass" : "layerAFilterBypass", 0);
        parameter(p, layer ? "layerBCutoff" : "cutoff", 440);
        parameter(p, layer ? "layerBResonance" : "resonance", 0);
        route(0, off, layer, cutoff, 0);
        const auto lowQ = render(full);
        route(0, pressure, layer, resonance, 80);
        const auto highQ = render(full);
        requireVector(highQ.getRMSLevel(0, 12000, 12000) > 3 * lowQ.getRMSLevel(0, 12000, 12000),
                      "matrix resonance");
        route(0, pressure, layer, cutoff, -100);
        const auto lowCutoff = render(full);
        requireVector(lowCutoff.getRMSLevel(0, 12000, 12000) < .05f * lowQ.getRMSLevel(0, 12000, 12000),
                      "four-octave cutoff");
    }
    // MPE configuration message, per-member bend sensitivity and manager pedal.
    patch();
    MidiBuffer mpe = MPEMessages::setLowerZone(3);
    mpe.addEvent(MidiMessage::noteOn(2, 57, .8f), 0);
    mpe.addEvent(MidiMessage::pitchWheel(2, 10240), 4100); // quarter of the default 48-semitone range
    mpe.addEvent(MidiMessage::controllerEvent(1, 64, 127), 12200);
    mpe.addEvent(MidiMessage::noteOff(2, 57), 12300);
    mpe.addEvent(MidiMessage::controllerEvent(1, 64, 0), 22000);
    const auto mpeOutput = render(mpe);
    requireVector(std::abs(frequency(mpeOutput, 6200, 14500) - 440) < 4 &&
                      mpeOutput.getRMSLevel(0, 17000, 1200) > .004f &&
                      mpeOutput.getMagnitude(28000, 2048) < .00001f,
                  "MPE member bend and manager sustain");

    auto upper = MPEMessages::setUpperZone(3, 24, 2);
    upper.addEvent(MidiMessage::noteOn(15, 57, .8f), 0);
    upper.addEvent(MidiMessage::pitchWheel(15, 10240), 4100); // +6 member semitones
    upper.addEvent(MidiMessage::pitchWheel(16, 12288), 4100); // +1 manager semitone
    requireVector(std::abs(frequency(render(upper), 8000, 20000) - 220 * std::exp2(7. / 12)) < 4,
                  "upper MPE zone and custom member/manager pitch ranges");
    p.setCurrentProgram(19);
    MemoryBlock saved;
    p.getStateInformation(saved);
    VectorSynth restored;
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    requireVector(restored.getCurrentProgram() == 19 && !restored.programIsEdited() &&
                      restored.state.getRawParameterValue("route2Depth")->load() == -70,
                  "matrix preset recall");
    auto xml = AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize()));
    auto old = ValueTree::fromXml(*xml);
    for (int i = old.getNumChildren(); --i >= 0;)
    {
        auto name = old.getChild(i).getProperty("id").toString();
        if (name.startsWith("route") || name.startsWith("voiceLfo"))
            old.removeChild(i, nullptr);
    }
    AudioProcessor::copyXmlToBinary(*old.createXml(), saved);
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    for (int i = 0; i < slots; ++i)
        requireVector(restored.state.getRawParameterValue(id(i, "Source"))->load() == 0 &&
                          std::abs(restored.state.getRawParameterValue(id(i, "Depth"))->load()) < .00001f,
                      "legacy state retained route " + String(i + 1) + " source " +
                          String(restored.state.getRawParameterValue(id(i, "Source"))->load()) + " depth " +
                          String(restored.state.getRawParameterValue(id(i, "Depth"))->load(), 8));

    patch();
    for (int slot = 0; slot < slots; ++slot)
    {
        auto* original = p.state.getParameter(id(slot, "Source"));
        auto* legacyChoice = dynamic_cast<AudioParameterChoice*>(original);
        auto* added = p.state.getParameter(id(slot, "MacroSource"));
        requireVector(original && original->getNumSteps() == 15 && original->getDefaultValue() == 0.f &&
                          legacyChoice && legacyChoice->choices == sources() && added && added->getNumSteps() == 5 &&
                          added->getParameterIndex() == 161 + slot && added->getDefaultValue() == 0.f,
                      "source choice compatibility or Macro override registration failed");
        for (int index = 0; index < 15; ++index)
        {
            original->setValueNotifyingHost(float(index) / 14.f);
            requireVector(legacyChoice->getIndex() == index, "an existing source's normalized automation value moved");
        }
        original->setValueNotifyingHost(0.f);
    }
    for (int i = 0; i < macros; ++i)
    {
        auto* knob = p.state.getParameter(macroId(i));
        requireVector(knob && knob->isAutomatable() && knob->getParameterIndex() == 157 + i &&
                          knob->getDefaultValue() == 0.f, "performance Macro parameter moved");
    }
    route(0, pressure, 0, pan, 100);
    route(1, off, 0, pitch, 100);
    auto pressureScore = simple;
    pressureScore.addEvent(MidiMessage::channelPressureChange(2, 127), 8192);
    const auto pressureOnly = render(pressureScore);
    parameter(p, "route1MacroSource", 1);
    parameter(p, "route2MacroSource", 1);
    parameter(p, "macro1", 50);
    const auto opened = render(simple);
    requireVector(std::abs(frequency(opened, 8000, 20000) - 440 * std::sqrt(2.f)) < 5 &&
                      opened.getRMSLevel(1, 18000, 3000) > 1.5f * opened.getRMSLevel(0, 18000, 3000) &&
                      std::abs(p.routeActivity(0) - .5f) < .0001f && std::abs(p.routeActivity(1) - .5f) < .0001f,
                  "Macro 1 did not drive pitch and pan together");
    requireVector(maxDiff(opened, render(pressureScore), 0, 32768) == 0.f &&
                      p.state.getRawParameterValue("route1Source")->load() == float(pressure),
                  "a Macro override combined with or overwrote the legacy source");
    p.getStateInformation(saved);
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    restored.prepareToPlay(48000, 128);
    requireVector(maxDiff(opened, renderVector(restored, 32768, simple), 0, 32768) < .000002f,
                  "Macro values or route assignments failed to recall");
    parameter(p, "route1MacroSource", 0);
    parameter(p, "route2MacroSource", 0);
    requireVector(maxDiff(pressureOnly, render(pressureScore), 0, 32768) == 0.f,
                  "disabling Macro override did not restore the original source");

    const auto priorXml = AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize()));
    auto prior = ValueTree::fromXml(*priorXml);
    for (int i = prior.getNumChildren(); --i >= 0;)
    {
        const auto parameterId = prior.getChild(i)["id"].toString();
        if (parameterId.startsWith("macro") || parameterId.endsWith("MacroSource"))
            prior.removeChild(i, nullptr);
    }
    AudioProcessor::copyXmlToBinary(*prior.createXml(), saved);
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    requireVector(restored.state.getRawParameterValue("macro1")->load() == 0.f &&
                      restored.state.getRawParameterValue("route1MacroSource")->load() == 0.f &&
                      restored.state.getRawParameterValue("route1Source")->load() == float(pressure),
                  "an earlier preset inherited performance Macro settings");
}

} // namespace

void checkVectorSynth()
{
    VectorSynth p;
    requireVector(p.getNumPrograms() >= 18 && p.getParameters().size() >= 74 && p.acceptsMidi(),
                  "incomplete instrument registration");
    vectorTiming::check();
    vectorVoiceLfoChecks::check();
    vectorMacroResponseChecks::check();
    vectorOscillatorRouteChecks::check();
    vectorSawBlendChecks::check();
    vectorLowRippleChecks::check();
    vectorLegatoChecks::check();
    vectorVelocityDriveChecks::check();
    vectorDeadNoteChecks::check();
    vectorFilterSlopeChecks::check();
    vectorSlopeMorphChecks::check();
    vectorStereoKeyTrackingChecks::check();
    classicBassAnchorChecks();
    vectorKeyTrackingChecks::check();
    vectorPitchDriftChecks::check();
    vectorPhaseScatterChecks::check();
    vectorFilterDriveChecks::check();
    vectorFilterEnvelopeVelocityChecks::check();
    vectorFilterDecayVelocityChecks::check();
    vectorSawSpacingChecks::check();
    vectorDetuneCurveChecks::check();
    modulationMatrixChecks();
    switchStateChecks();
    pulseWidthChecks();
    rippleSawChecks();
    vectorLfoContourChecks::check();
    lfoDivisionChecks();
    rippleAutomationContinuityChecks();
    vectorVoiceFadeChecks::check();
    vectorSourceShapeChecks::check();
    rippleWheelChecks();
    hardSyncChecks();
    dualLayerChecks();
    performanceClockChecks();
    arpStepDynamicsChecks();
    arpPrintChecks();
    monoChecks();
    sinePatch(p);
    MidiBuffer events;
    events.addEvent(MidiMessage::noteOn(1, 69, .8f), 73);
    events.addEvent(MidiMessage::pitchWheel(1, 16383), 24576);
    events.addEvent(MidiMessage::controllerEvent(1, 64, 127), 49150);
    events.addEvent(MidiMessage::noteOff(1, 69), 49152);
    auto held = renderVector(p, 55000, events, 192);
    requireVector(held.getMagnitude(0, 73) == 0.f && held.getMagnitude(73, 160) > .02f,
                  "MIDI note onset is misaligned");
    requireVector(std::abs(frequency(held, 1024, 23000) - 440.f) < 3.f &&
                      std::abs(frequency(held, 25000, 23000) - 493.88f) < 3.f,
                  "pitch-wheel response differs from two semitones");
    requireVector(p.activeVoices() == 1 && held.getRMSLevel(0, 51000, 2000) > .035f,
                  "sustain pedal released the note early");
    events.clear();
    events.addEvent(MidiMessage::controllerEvent(1, 64, 0), 0);
    auto released = renderVector(p, 4000, events);
    requireVector(p.activeVoices() == 0 && released.getMagnitude(3000, 1000) < .0001f,
                  "amplitude release did not stop");

    p.reset();
    events.clear();
    events.addEvent(MidiMessage::noteOn(1, 60, .2f), 0);
    auto quiet = renderVector(p, 1024, events);
    p.reset();
    events.clear();
    events.addEvent(MidiMessage::noteOn(1, 60, .9f), 0);
    auto loud = renderVector(p, 1024, events);
    requireVector(loud.getRMSLevel(0, 256, 768) > 3 * quiet.getRMSLevel(0, 256, 768),
                  "MIDI velocity had no effect");

    // A saw at C8 has a seventh harmonic above Nyquist. Its reflected frequency must remain inaudible.
    sinePatch(p);
    parameter(p, "oscAShape", 0);
    p.prepareToPlay(sampleRate, 128);
    events.clear();
    events.addEvent(MidiMessage::noteOn(1, 108, .9f), 0);
    const auto high = renderVector(p, 9000, events);
    auto band = [&](double hz) {
        double re = 0, im = 0;
        for (int i = 0; i < 8192; ++i)
        {
            double angle = MathConstants<double>::twoPi * i / 8192.;
            const double value = high.getSample(0, i + 512) * (.5 - .5 * std::cos(angle));
            angle = MathConstants<double>::twoPi * hz * i / sampleRate;
            re += value * std::cos(angle);
            im += value * std::sin(angle);
        }
        return std::hypot(re, im);
    };
    const double hz = MidiMessage::getMidiNoteInHertz(108);
    requireVector(band(sampleRate - 7 * hz) < .002 * band(hz), "folded high harmonic in saw oscillator");
    sinePatch(p);
    parameter(p, "ampRelease", 3);
    parameter(p, "delayTime", 100);
    parameter(p, "delayFeedback", 35);
    parameter(p, "delayMix", 50);
    p.prepareToPlay(sampleRate, 128);
    events.clear();
    events.addEvent(MidiMessage::noteOn(1, 60, .9f), 0);
    events.addEvent(MidiMessage::noteOff(1, 60), 1200);
    const auto echo = renderVector(p, 6400, events);
    requireVector(echo.getMagnitude(0, 3000, 500) < .0001f && echo.getMagnitude(1, 3700, 500) > .01f &&
                      echo.getMagnitude(0, 4900, 500) > .01f,
                  "stereo delay taps did not follow the dry note");
    sinePatch(p);
    // The audition keyboard is independent of the host MIDI channel and releases all of its own voices on close.
    p.reset();
    p.setEditorOpen(true);
    p.keyboardNote(72, true, .75f);
    events.clear();
    renderVector(p, 256, events);
    requireVector(p.wantsAudition() && p.keyDown(72) && p.outputPeak(0) > .001f,
                  "audition keyboard or meter failed");
    p.setEditorOpen(false);
    renderVector(p, 4000, events);
    requireVector(p.activeVoices() == 0 && !p.keyDown(72), "stuck audition note");

    // Program selection and edited parameter values both survive a session round-trip.
    p.setCurrentProgram(6);
    parameter(p, "cutoff", 1937.2f);
    parameter(p, "oscBWidth", 42.3f);
    MemoryBlock bytes;
    p.getStateInformation(bytes);
    VectorSynth restored;
    restored.setStateInformation(bytes.getData(), (int)bytes.getSize());
    requireVector(restored.getCurrentProgram() == 6 && restored.programIsEdited(),
                  "current preset or edited state was lost");
    for (int i = 0; i < p.getParameters().size(); ++i)
        requireVector(std::abs(restored.getParameters()[i]->getValue() - p.getParameters()[i]->getValue()) <
                          .0001f,
                      "parameter recall differs");

    StringArray names;
    std::vector<std::pair<float, float>> fingerprints;
    for (int index = 0; index < p.getNumPrograms(); ++index)
    {
        const auto name = p.getProgramName(index);
        requireVector(name.isNotEmpty() && !names.contains(name), "duplicate preset name");
        names.add(name);
        p.setCurrentProgram(index);
        p.prepareToPlay(sampleRate, 128);
        events.clear();
        for (int note : {48, 55, 60, 64})
            events.addEvent(MidiMessage::noteOn(1, note, .77f), 0);
        events.addEvent(MidiMessage::controllerEvent(1, 1, 96), 16000);
        auto audio = renderVector(p, 32000, events);
        requireVector(audio.getMagnitude(0, 32000) > .006f && (index >= 9 || p.activeVoices() == 4),
                      "silent preset " + name);
        const auto signature = std::make_pair(audio.getRMSLevel(0, 0, 16000), audio.getRMSLevel(1, 16000, 16000));
        for (auto prior : fingerprints)
            requireVector(std::abs(signature.first - prior.first) > .00001f ||
                              std::abs(signature.second - prior.second) > .00001f, "duplicate sounding preset " + name);
        fingerprints.push_back(signature);
    }
    // Exercise maximum unison, high resonance and voice stealing with sample-offset note events.
    p.setCurrentProgram(4);
    parameter(p, "oscBUnison", 4);
    parameter(p, "resonance", 100);
    parameter(p, "cutoff", 20000);
    parameter(p, "envAmount", 72);
    p.prepareToPlay(44100, 256);
    events.clear();
    for (int i = 0; i < 40; ++i)
        events.addEvent(MidiMessage::noteOn(1, 45 + i, 1.f), 3 * i);
    renderVector(p, 4096, events);
    requireVector(p.activeVoices() == 16, "voice allocator exceeded its polyphony");
    events.clear();
    events.addEvent(MidiMessage::allSoundOff(1), 0);
    renderVector(p, 512, events);
    requireVector(p.activeVoices() == 0, "MIDI panic left voices active");
}
} // namespace studio
