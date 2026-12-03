#pragma once

#include "VectorStereoKeyTrackingChecks.h"

namespace studio::vectorLegatoChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::set;
using vectorStereoKeyTrackingChecks::render;

inline void require(bool pass, const String& detail)
{
    if (!pass) throw std::runtime_error(("Vector legato: " + detail).toStdString());
}

inline void patch(VectorSynth& synth, bool pure)
{
    vectorFilterSlopeChecks::patch(synth, vectorFilterSlopeChecks::Path::classicA, 285.f, 0);
    for (const auto& [id, amount] : {
        std::pair{"oscAShape", pure ? 3.f : 0.f}, {"oscALevel", 86.f}, {"oscAUnison", 1.f},
        {"oscAExtra", 0.f}, {"oscBLevel", 0.f}, {"layerBLevel", 0.f},
        {"layerAFilterBypass", pure ? 1.f : 0.f}, {"resonance", 10.f},
        {"ampAttack", 7.f}, {"ampDecay", 25.f}, {"ampSustain", 35.f},
        {"filterAttack", 9.f}, {"filterDecay", 33.f}, {"filterSustain", 1.f}, {"envAmount", 36.f},
        {"glideTime", 132.f}, {"glideMode", 0.f}, {"voiceMode", 2.f},
        {"wheelPitch", 0.f}, {"wheelFilter", 0.f}, {"delayMix", 0.f}, {"output", -9.f}})
        set(synth, id, amount);
}

inline MidiBuffer phrase(double rate, int firstNote = 45, int secondNote = 57)
{
    MidiBuffer score;
    score.addEvent(MidiMessage::noteOn(1, firstNote, .82f), 0);
    score.addEvent(MidiMessage::noteOn(1, secondNote, .82f), int(.040 * rate));
    return score;
}

inline double pitchIn(const AudioBuffer<float>& wave, double rate, double start, double finish)
{
    auto* signal = wave.getReadPointer(0);
    double first = 0., last = 0.;
    int cycles = 0;
    for (int i = int(start * rate); i < int(finish * rate); ++i)
        if (signal[i - 1] < 0.f && signal[i] >= 0.f)
        {
            const auto at = i - double(signal[i]) / (signal[i] - signal[i - 1]);
            if (cycles++ == 0) first = at;
            last = at;
        }
    require(cycles >= 2, "Insufficient pitch crossings");
    return rate * (cycles - 1) / (last - first);
}

inline void checkGlide(VectorSynth& synth)
{
    for (double rate : {48000., 96000.})
    {
        patch(synth, true);
        const auto notes = phrase(rate);
        const auto linear = render(synth, notes, rate);
        set(synth, "glideCurve", 82.f);
        const auto early = render(synth, notes, rate);
        set(synth, "glideCurve", -82.f);
        const auto late = render(synth, notes, rate);
        const auto frequency = [rate](const auto& wave) { return pitchIn(wave, rate, .075, .106); };
        const auto ahead = frequency(early), centre = frequency(linear), behind = frequency(late);
        require(ahead > centre + 22. && behind < centre - 17. &&
                std::abs(pitchIn(early, rate, .194, .237) - 220.) < .08 &&
                std::abs(pitchIn(late, rate, .194, .237) - 220.) < .08,
                "Curve did not change the travel while preserving the arrival (" +
                    String(ahead, 2) + " / " + String(centre, 2) + " / " + String(behind, 2) + " Hz)");
        const auto onset = int(.040 * rate);
        require(difference(early, late, 0, onset) == 0.f, "A glide curve touched the first note's attack");

        set(synth, "glideCurve", 82.f);
        const auto editedWhileGliding = render(synth, notes, rate, 256, [&](int at) {
            if (at == 4096) set(synth, "glideCurve", -82.f);
        });
        require(difference(early, editedWhileGliding) < 1.e-6f, "A live curve edit redrew an in-flight glide");
    }
}

inline double highRms(const AudioBuffer<float>& buffer, int from, int frames)
{
    double sum = 0., low = 0.;
    const auto* audio = buffer.getReadPointer(0);
    for (int i = 0; i < from + frames; ++i)
    {
        low += .18 * (audio[i] - low);
        const auto signal = audio[i] - low;
        if (i >= from) sum += signal * signal;
    }
    return std::sqrt(sum / frames);
}

inline void checkArticulation(VectorSynth& synth)
{
    constexpr int reopen = 8000, returned = 17600;
    constexpr double rate = 48000.;
    auto score = MidiBuffer{};
    score.addEvent(MidiMessage::noteOn(1, 45, .82f), 0);
    score.addEvent(MidiMessage::noteOn(1, 52, .82f), reopen);
    score.addEvent(MidiMessage::noteOff(1, 52), returned);
    patch(synth, true);
    set(synth, "glideTime", 0.f);
    const auto hold = render(synth, score, rate);
    set(synth, "legatoRetrigger", 1.f);
    require(difference(hold, render(synth, score, rate)) == 0.f,
            "Filter retrigger reset an oscillator or amplitude in the bypassed path");
    set(synth, "legatoRetrigger", 2.f);
    const auto amp = render(synth, score, rate);
    const auto heldLevel = hold.getRMSLevel(0, reopen + 145, 288);
    const auto newLevel = amp.getRMSLevel(0, reopen + 145, 288);
    require(newLevel > 1.6f * heldLevel, "Amplitude retrigger changed level from " +
            String(heldLevel, 6) + " to " + String(newLevel, 6) + ", peak difference " +
            String(difference(hold, amp), 6));
    set(synth, "legatoRetrigger", 3.f);
    require(difference(amp, render(synth, score, rate)) == 0.f, "Both selected an unrelated envelope");

    patch(synth, false);
    set(synth, "glideTime", 0.f);
    set(synth, "ampSustain", 100.f);
    const auto closed = render(synth, score, rate);
    set(synth, "legatoRetrigger", 1.f);
    const auto filter = render(synth, score, rate);
    require(highRms(filter, reopen + 410, 650) > 1.5 * highRms(closed, reopen + 410, 650) &&
            difference(closed, filter, 0, reopen) == 0.f,
            "The filter-only mode did not give the overlapping attack new contour");
    set(synth, "legatoRetrigger", 0.f);
    const auto fallback = render(synth, score, rate, 128, [&](int at) {
        if (at == 16384) set(synth, "legatoRetrigger", 3.f);
    });
    require(difference(closed, fallback) == 0.f, "Releasing to an earlier held note retriggered a contour");

    set(synth, "notePriority", 2.f);
    auto ignored = MidiBuffer{};
    ignored.addEvent(MidiMessage::noteOn(1, 52, .82f), 0);
    ignored.addEvent(MidiMessage::noteOn(1, 45, .82f), reopen);
    set(synth, "legatoRetrigger", 0.f);
    const auto prior = render(synth, ignored, rate);
    set(synth, "legatoRetrigger", 3.f);
    require(difference(prior, render(synth, ignored, rate)) == 0.f, "An unsounded priority note retriggered a contour");
}

inline void check()
{
    VectorSynth synth;
    const auto& params = synth.getParameters();
    require(params.size() >= 210, "Two performance controls were omitted");
    auto* glide = synth.state.getParameter("glideCurve");
    auto* retrigger = dynamic_cast<AudioParameterChoice*>(synth.state.getParameter("legatoRetrigger"));
    require(glide == params[208] && glide->isAutomatable() && glide->getVersionHint() == 27 &&
            std::abs(glide->convertFrom0to1(glide->getDefaultValue())) < .001f &&
            retrigger == params[209] && retrigger->isAutomatable() && retrigger->getVersionHint() == 27 &&
            retrigger->choices == StringArray{"Hold", "Filter", "Amplitude", "Both"} && retrigger->getIndex() == 0,
            "The new host identities or defaults moved");
    checkGlide(synth);
    checkArticulation(synth);
    set(synth, "glideCurve", -71.f);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    require(restored.state.getRawParameterValue("glideCurve")->load() == -71.f &&
            restored.state.getRawParameterValue("legatoRetrigger")->load() == 3.f,
            "An active legato performance did not recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (auto id : {"glideCurve", "legatoRetrigger"})
        old.removeChild(old.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    restored.setStateInformation(state.getData(), int(state.getSize()));
    require(std::abs(restored.state.getRawParameterValue("glideCurve")->load()) < .001f &&
            restored.state.getRawParameterValue("legatoRetrigger")->load() == 0.f,
            "An archived patch inherited active legato articulation");
}
}
