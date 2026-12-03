#pragma once

#include "VectorStereoKeyTrackingChecks.h"

namespace studio::vectorSawBlendChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorKeyTrackingChecks::heldNote;
using vectorStereoKeyTrackingChecks::render;

inline void set(VectorSynth& synth, const String& key, float value)
{
    vectorFilterSlopeChecks::set(synth, key.toRawUTF8(), value);
}

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector saw blend: " + message).toStdString());
}

inline double partial(const AudioBuffer<float>& audio, double hz, double rate)
{
    constexpr int start = 11000, count = 13000;
    const auto increment = MathConstants<double>::twoPi * hz / rate;
    double sinDot = 0., cosDot = 0.;
    for (int i = 0; i < count; ++i)
    {
        const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / count);
        const auto sample = window * audio.getSample(0, start + i);
        sinDot += sample * std::sin(i * increment);
        cosDot += sample * std::cos(i * increment);
    }
    return std::hypot(cosDot, sinDot) * 4. / count;
}

inline String id(int osc, const char* suffix)
{
    return "osc" + String::charToString(juce_wchar('A' + osc)) + suffix;
}

inline void patch(VectorSynth& synth, int osc, int shape = 3, bool stack = false)
{
    using vectorFilterSlopeChecks::Path;
    vectorFilterSlopeChecks::patch(synth, stack ? Path::stackA : osc < 2 ? Path::classicA : Path::layerB, 18000.f, 0);
    for (int i = 0; i < 4; ++i)
    {
        set(synth, id(i, "Level"), i == osc ? 76.f : 0.f);
        set(synth, id(i, "Shape"), float(shape));
        set(synth, id(i, "Tune"), 0.f);
        set(synth, id(i, "Unison"), 1.f);
    }
    for (const auto& [key, value] : {std::pair{"layerAFilterBypass", 1.f}, {"layerBFilterBypass", 1.f},
                                    {"oscAExtra", 0.f}, {"oscBExtra", 0.f}, {"delayMix", 0.f},
                                    {"stackMix", 46.f}, {"output", -12.f}})
        set(synth, key, value);
}

struct GestureEnergy
{
    double high = 0., side = 0.;
};
inline GestureEnergy gestureEnergy(const AudioBuffer<float>& audio, double rate)
{
    GestureEnergy result;
    const auto weight = 1. - std::exp(-MathConstants<double>::twoPi * 1600. / rate);
    double bassL = 0., bassR = 0.;
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto left = audio.getSample(0, i), right = audio.getSample(1, i);
        bassL += weight * (left - bassL);
        bassR += weight * (right - bassR);
        if (i >= 10000)
        {
            const auto highL = left - bassL, highR = right - bassR, side = .5 * (left - right);
            result.high += highL * highL + highR * highR;
            result.side += side * side;
        }
    }
    return result;
}

inline void factoryGesture()
{
    VectorSynth synth;
    require(synth.getProgramName(41) == "Motion / Saw Current", "the new factory patch was not appended");
    synth.setCurrentProgram(41);
    require(synth.macroNames()[0] == "Open the saw", "the factory gesture has no name");
    constexpr double rate = 48000.;
    const auto score = heldNote(50);
    const auto closed = render(synth, score, rate);
    set(synth, "macro1", 100.f);
    const auto opened = render(synth, score, rate);
    const auto before = gestureEnergy(closed, rate), after = gestureEnergy(opened, rate);
    require(after.high > 9. * before.high && after.side > 9. * before.side &&
            opened.getRMSLevel(0, 12000, 10000) > .03f && opened.getMagnitude(0, 24576) < .7f,
            "the factory Macro failed to reveal a wide, strong high band with headroom");
    set(synth, "layerBLevel", 0.f);
    const auto floor = render(synth, score, rate);
    set(synth, "macro1", 0.f);
    require(floor.getRMSLevel(0, 12000, 10000) > .02f &&
            vectorStereoKeyTrackingChecks::sidePeak(floor) == 0.f &&
            difference(floor, render(synth, score, rate)) == 0.f,
            "opening the factory Macro affected the separate centered sine sub");
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 208 && synth.getNumPrograms() >= 42, "the new four controls were omitted");
    for (int osc = 0; osc < 4; ++osc)
    {
        auto* amount = synth.state.getParameter(id(osc, "SawBlend"));
        auto* shape = dynamic_cast<AudioParameterChoice*>(synth.state.getParameter(id(osc, "Shape")));
        require(amount && amount == parameters[204 + osc] && amount->getVersionHint() == 26 &&
                amount->isAutomatable() && amount->getDefaultValue() == 0.f &&
                amount->convertFrom0to1(1.f) == 100.f && shape && shape->choices == StringArray{"Saw", "Pulse", "Triangle", "Sine"},
                "an appended amount or the four original waveform choices moved");
    }

    constexpr int note = 45;
    const auto bass = heldNote(note);
    const auto hz = MidiMessage::getMidiNoteInHertz(note);
    for (double rate : {48000., 96000.})
        for (int osc = 0; osc < 4; ++osc)
        {
            patch(synth, osc, osc % 2 == 0 ? 3 : 2);
            const auto dry = render(synth, bass, rate);
            const auto opening = id(osc, "SawBlend");
            const auto dryRoot = partial(dry, hz, rate);
            for (float amount : {25.f, 50.f, 75.f, 100.f})
            {
                set(synth, opening, amount);
                const auto blend = render(synth, bass, rate);
                require(partial(blend, hz, rate) > .62 * dryRoot,
                        "the blend canceled the played root");
                if (amount == 100.f)
                    require(partial(blend, 2. * hz, rate) > .12 * dryRoot &&
                            partial(blend, 2. * hz, rate) > 60. * partial(dry, 2. * hz, rate),
                            "opening the saw did not add meaningful harmonics");
            }
            const auto end = render(synth, bass, rate);
            set(synth, id(osc, "Shape"), 0.f);
            const auto direct = render(synth, bass, rate);
            set(synth, opening, 0.f);
            require(difference(direct, render(synth, bass, rate)) == 0.f, "blending an existing saw changed it");
            float polarityResidual = 0.f;
            for (int i = 0; i < end.getNumSamples(); ++i)
                polarityResidual = std::max(polarityResidual, std::abs(end.getSample(0, i) + direct.getSample(0, i)));
            require(polarityResidual < 1.e-7f, "the full blend did not reach the phase-aligned saw");
        }

    patch(synth, 1, 1);
    set(synth, "oscBPwmDepth", 18.f);
    set(synth, "oscBSawBlend", 53.f);
    const auto withPulse = render(synth, bass, 48000.);
    set(synth, "oscBPulseWidth", 28.f);
    require(difference(withPulse, render(synth, bass, 48000.)) > .025f,
            "pulse shape stopped responding inside the blend");
    set(synth, "oscBSawBlend", 100.f);
    const auto allSaw = render(synth, bass, 48000.);
    set(synth, "oscBPulseWidth", 72.f);
    require(difference(allSaw, render(synth, bass, 48000.)) == 0.f,
            "duty affected the fully blended saw");

    patch(synth, 0, 3, true);
    const auto hybrid = render(synth, bass, 48000.);
    set(synth, "oscASawBlend", 100.f);
    require(difference(hybrid, render(synth, bass, 48000.)) > .01f, "the blend missed the Classic part of Stack");
    set(synth, "stackMix", 100.f);
    const auto dedicated = render(synth, bass, 48000.);
    set(synth, "oscASawBlend", 0.f);
    require(difference(dedicated, render(synth, bass, 48000.)) == 0.f, "the blend changed the dedicated Stack generator");

    patch(synth, 0);
    const auto neutral = render(synth, bass, 48000.);
    const auto perform = [&](VectorSynth& processor, int block) {
        set(processor, "oscASawBlend", 0.f);
        return render(processor, bass, 48000., block, [&](int frame) {
            if (frame == 8192) set(processor, "oscASawBlend", 100.f);
            if (frame == 16384) set(processor, "oscASawBlend", 0.f);
        });
    };
    const auto moved = perform(synth, 128);
    require(difference(neutral, moved, 0, 8192) == 0.f &&
            difference(neutral, moved, 8192, 8193) < .002f &&
            difference(neutral, moved, 11100, 15700) > .035f &&
            difference(neutral, moved, 23552, 24576) == 0.f &&
            difference(moved, perform(synth, 256)) == 0.f,
            "held-note blend failed to slew, settle or reproduce across host buffers");

    const auto trebleMidi = 96;
    set(synth, "oscillatorBandwidth", 1.f);
    set(synth, "oscASawBlend", 100.f);
    const auto treble = render(synth, heldNote(trebleMidi), 48000.);
    const auto trebleHz = MidiMessage::getMidiNoteInHertz(trebleMidi);
    require(partial(treble, 48000. - 13. * trebleHz, 48000.) < .004 * partial(treble, trebleHz, 48000.),
            "the morphed saw folded an out-of-band partial");

    set(synth, "oscASawBlend", 72.f);
    set(synth, "oscBSawBlend", 39.f);
    const auto tone = synth.captureLayerTone(false);
    require(tone.has_value() && synth.pasteLayerTone(true, *tone) == VectorSynth::LayerTonePaste::pasted &&
            std::abs(synth.state.getRawParameterValue("oscCSawBlend")->load() - 72.f) < .01f &&
            std::abs(synth.state.getRawParameterValue("oscDSawBlend")->load() - 39.f) < .01f,
            "Copy tone did not transfer the oscillator blend");

    const auto active = render(synth, bass, 48000.);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth recalled;
    recalled.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(active, render(recalled, bass, 48000.)) == 0.f, "the active blend failed preset recall");
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (int osc = 0; osc < 4; ++osc)
        legacy.removeChild(legacy.getChildWithProperty("id", id(osc, "SawBlend")), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), state);
    recalled.setStateInformation(state.getData(), int(state.getSize()));
    for (int osc = 0; osc < 4; ++osc)
        require(recalled.state.getRawParameterValue(id(osc, "SawBlend"))->load() == 0.f,
                "an archived patch inherited an oscillator blend");
    factoryGesture();
}
}
