#pragma once

#include "../Plugins/VectorStack.h"
#include "VectorFilterSlopeChecks.h"

namespace studio::vectorPitchDriftChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;

inline void require(bool condition, const String& details)
{
    if (!condition) throw std::runtime_error(("Vector pitch drift: " + details).toStdString());
}

constexpr const char* ids[]{"layerAPitchDrift", "layerBPitchDrift"};
constexpr int frameCount = 131072, automationOn = 12288, automationOff = 91392;

inline AudioBuffer<float> printNote(VectorSynth& synth, int block, double rate, int automatedLayer = -1)
{
    synth.prepareToPlay(rate, block);
    AudioBuffer<float> output(2, frameCount);
    MidiBuffer midi;
    midi.addEvent(MidiMessage::noteOn(1, 69, .8f), 0);
    for (int at = 0; at < frameCount;)
    {
        auto n = std::min(block, frameCount - at);
        if (automatedLayer >= 0)
        {
            if (at == automationOn) set(synth, ids[automatedLayer], 20.f);
            if (at == automationOff) set(synth, ids[automatedLayer], 0.f);
            if (at < automationOn) n = std::min(n, automationOn - at);
            else if (at < automationOff) n = std::min(n, automationOff - at);
        }
        AudioBuffer<float> span(output.getArrayOfWritePointers(), 2, at, n);
        synth.processBlock(span, midi);
        at += n;
    }
    synth.releaseResources();
    return output;
}

inline Range<double> extrema(const AudioBuffer<float>& audio, double rate, int start, int end)
{
    const auto* samples = audio.getReadPointer(0);
    double low = 100., high = -100., previous = 0.;
    for (int i = start; i < end; ++i)
        if (samples[i - 1] <= 0.f && samples[i] > 0.f)
        {
            const auto at = i - double(samples[i]) / (double(samples[i]) - samples[i - 1]);
            if (previous > 0.)
            {
                const auto cents = 1200. * std::log2(rate / (440. * (at - previous)));
                low = std::min(low, cents);
                high = std::max(high, cents);
            }
            previous = at;
        }
    require(low <= high, "the test note did not play");
    return {low, high};
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray orderedIds;
    for (int i = 0; i < 183; ++i)
    {
        auto* parameter = dynamic_cast<RangedAudioParameter*>(parameters[i]);
        require(parameter && parameter->getParameterIndex() == i, "legacy parameter ordinal moved");
        orderedIds.add(parameter->getParameterID());
    }
    const auto prefix = orderedIds.joinIntoString("\n");
    require(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
                "8cd714e9bd564ed64e10730c5ba27f12804050ba070f6ce409c25d5b20ff1518",
            "the complete 0.44 parameter prefix changed");
    for (int layer = 0; layer < 2; ++layer)
    {
        auto* parameter = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(ids[layer]));
        require(parameter && parameter == parameters[183 + layer] && parameter->getVersionHint() == 18 &&
                    parameter->isAutomatable() && parameter->getLabel() == "ct" &&
                    parameters[183 + layer]->getDefaultValue() == 0.f &&
                    parameter->convertFrom0to1(0.f) == 0.f && parameter->convertFrom0to1(1.f) == 20.f,
                "drift range, default or identity moved");
    }

    for (auto path : {Path::classicA, Path::layerB, Path::stackA})
    {
        const int layer = path == Path::layerB ? 1 : 0;
        for (double rate : {48000., 96000.})
        {
            patch(synth, path, 7600.f, 0);
            set(synth, layer ? "layerBFilterBypass" : "layerAFilterBypass", 1.f);
            const auto flat = printNote(synth, 128, rate);
            set(synth, ids[1 - layer], 20.f);
            require(difference(flat, printNote(synth, 128, rate), 0, frameCount) == 0.f,
                    "the other layer's drift affected the monitored voice");
            set(synth, ids[layer], 20.f);
            const auto drifted = printNote(synth, 128, rate);
            require(difference(flat, drifted, 0, frameCount) > .035f &&
                        difference(drifted, printNote(synth, 257, rate), 0, frameCount) == 0.f &&
                        difference(drifted, printNote(synth, 64, rate), 0, frameCount) == 0.f,
                    "pitch movement was missing or depended on host block sizes or reset");
            if (path != Path::stackA)
            {
                auto spread = extrema(drifted, rate, 1024, frameCount);
                require(spread.getLength() > 6. && spread.getStart() > -20.05 && spread.getEnd() < 20.05,
                        "the measured pitch did not wander within its cents limit");
            }
        }
    }

    patch(synth, Path::classicA, 7300.f, 0);
    set(synth, "layerAFilterBypass", 1.f);
    const auto original = printNote(synth, 128, 48000.);
    const auto moving = printNote(synth, 128, 48000., 0);
    require(difference(original, moving, 0, automationOn) == 0.f &&
                difference(original, moving, automationOn, automationOn + 2) < .0001f &&
                difference(original, moving, automationOn + 5000, automationOff) > .035f &&
                difference(moving, printNote(synth, 173, 48000., 0), 0, frameCount) == 0.f,
            "held-note automation jumped or changed phase with host block sizes");
    const auto after = extrema(moving, 48000., automationOff + 2000, frameCount);
    require(after.getStart() > -.02 && after.getEnd() < .02, "zero depth did not restore exact tuning");

    set(synth, ids[0], 7.6f);
    set(synth, ids[1], 12.9f);
    const auto expected = printNote(synth, 128, 48000.);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(expected, printNote(restored, 128, 48000.), 0, frameCount) == 0.f,
            "saved drift recalled different audio");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (const auto* id : ids) old.removeChild(old.getChildWithProperty("id", id), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*old.createXml(), legacy);
    restored.setStateInformation(legacy.getData(), int(legacy.getSize()));
    require(difference(original, printNote(restored, 128, 48000.), 0, frameCount) == 0.f,
            "an existing patch kept previously loaded drift");

    const auto& waves = oscillators::Wavetables::get();
    vectorStack::Controls settings;
    settings.set(100.f, 5.f, 90.f, 50.f, 80.f, 20.f, 2, 0.f);
    vectorStack::Voice stable, drifting;
    for (auto* voice : {&stable, &drifting})
    {
        voice->start(137u, 0, 440., 48000., .5f);
        voice->prepare(waves, settings, 440., 2000., 1.f, 48000., 16);
    }
    const auto& filter = vectorStack::DecimatorDesign::get();
    for (int i = 0; i < 65; ++i)
    {
        stable.next(waves, settings, filter, 0.f, 0.f, 0.f, 0);
        drifting.next(waves, settings, filter, 0.f, 0.f, 0.f, 0, 0.f, 0.f, std::exp2(20. / 1200.));
    }
    require(stable.subPhase != 0 && stable.subPhase == drifting.subPhase && stable.phases != drifting.phases,
            "Stack's fixed sub pitch followed the drifting saw bank");
}
} // namespace studio::vectorPitchDriftChecks
