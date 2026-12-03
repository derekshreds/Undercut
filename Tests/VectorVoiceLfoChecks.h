#pragma once

#include "../Plugins/VectorSynth.h"
#include "../Plugins/VectorModulation.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace studio::vectorVoiceLfoChecks
{
using namespace juce;
constexpr double rate = 48000.;

inline void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

inline void set(VectorSynth& instrument, const char* id, float value)
{
    auto* parameter = instrument.state.getParameter(id);
    require(parameter != nullptr, "Missing voice timing parameter");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

struct Host final : AudioPlayHead
{
    PositionInfo position;
    Optional<PositionInfo> getPosition() const override { return position; }
};

inline AudioBuffer<float> render(double beat, int division, int anchor, float phase, bool pwm = false,
                                 bool playing = true, bool providePpq = true, double downbeat = 0.,
                                 AudioPlayHead::TimeSignature meter = {4, 4}, const MemoryBlock* preset = nullptr,
                                 MemoryBlock* captured = nullptr)
{
    Host host;
    VectorSynth instrument;
    instrument.setCurrentProgram(0);
    using Setting = std::pair<const char*, float>;
    for (auto [id, value] : {Setting{"oscAShape", pwm ? 1.f : 3.f}, {"oscATune", 0}, {"oscAUnison", 1},
                            {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"layerAFilterBypass", 1},
                            {"ampAttack", 1}, {"ampSustain", 100}, {"lfoPitch", 0}, {"lfoFilter", 0},
                            {"delayMix", 0}, {"voiceLfoWave", 0}, {"oscAPwmDepth", pwm ? 45.f : 0.f},
                            {"route1Source", pwm ? 0.f : float(vectorMod::lfo2)},
                            {"route1Target", float(vectorMod::pan)}, {"route1Depth", 100},
                            {"voiceLfoSync", float(division)}, {"voiceLfoPhase", phase}, {"voiceLfoAnchor", float(anchor)}})
        set(instrument, id, value);
    if (preset) instrument.setStateInformation(preset->getData(), int(preset->getSize()));
    if (captured) instrument.getStateInformation(*captured);
    instrument.setPlayHead(&host);
    instrument.prepareToPlay(rate, 256);
    host.position.setBpm(120.);
    host.position.setTimeSignature(meter);
    host.position.setPpqPositionOfLastBarStart(downbeat);
    host.position.setIsPlaying(playing);
    AudioBuffer<float> audio(2, 11936);
    for (int at = 0; at < audio.getNumSamples();)
    {
        const int count = std::min(at % 2 == 0 ? 121 : 239, audio.getNumSamples() - at);
        host.position.setTimeInSamples(at);
        if (providePpq) host.position.setPpqPosition(beat + at / 24000.);
        AudioBuffer<float> block(audio.getArrayOfWritePointers(), 2, at, count);
        MidiBuffer midi;
        if (at == 0) midi.addEvent(MidiMessage::noteOn(1, 57, .8f), 11);
        instrument.processBlock(block, midi);
        at += count;
    }
    return audio;
}

inline float difference(const AudioBuffer<float>& a, const AudioBuffer<float>& b)
{
    float peak = 0.f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            peak = std::max(peak, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
    return peak;
}

inline void check()
{
    for (bool pwm : {false, true})
    {
        const auto original = render(0., 8, 1, 0.f, pwm);
        const auto displaced = render(.25, 8, 1, 0.f, pwm);
        const auto rotated = render(0., 8, 1, 90.f, pwm);
        require(difference(original, displaced) > .05f, "Grid anchor did not move the routed or PWM modulation");
        require(difference(displaced, rotated) < 2.e-6f, "Grid timing and the authored phase do not agree");
        require(difference(original, render(3., 8, 1, 0.f, pwm, true, true, 3.)) < 2.e-6f,
                "A repeated quarter cycle drifted when the playhead moved");
        require(difference(render(0., 0, 0, 90.f, pwm), render(0., 0, 1, 90.f, pwm)) == 0.f,
                "Free timing did not retain the note anchor");
        require(difference(render(.25, 8, 0, 90.f, pwm, false), render(.25, 8, 1, 90.f, pwm, false)) == 0.f,
                "Stopped audition did not fall back to note timing");
        require(difference(render(.25, 8, 0, 90.f, pwm, true, false), render(.25, 8, 1, 90.f, pwm, true, false)) == 0.f,
                "Host without PPQ did not retain note timing");
    }
    const auto odd = render(1.625, 11, 1, 0.f, false, true, true, .75, {7, 8});
    auto shifted = render(.75, 11, 1, 90.f, false, true, true, .75, {7, 8});
    require(difference(odd, shifted) < 2.e-6f, "One bar ignored the nonzero 7/8 downbeat");

    MemoryBlock preset;
    const auto captured = render(.25, 8, 1, 103.5f, false, true, true, 0., {4, 4}, nullptr, &preset);
    require(difference(captured, render(.25, 0, 0, 0.f, false, true, true, 0., {4, 4}, &preset)) == 0.f,
            "Grid and phase did not survive preset recall");
}
}
