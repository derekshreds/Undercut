#pragma once

#include "VectorKeyTrackingChecks.h"

namespace studio::vectorStereoKeyTrackingChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;
using vectorKeyTrackingChecks::heldNote;

inline constexpr auto depthId = "stereoKeyTrack";
inline constexpr auto pivotId = "stereoKeyPivot";

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector stereo key tracking: " + message).toStdString());
}

inline void patch(VectorSynth& synth, Path path)
{
    vectorFilterSlopeChecks::patch(synth, path, 2300.f, 0);
    using Setting = std::pair<const char*, float>;
    for (const auto& [id, value] : { Setting{"oscAShape", 0.f}, {"oscCShape", 0.f}, {"oscAUnison", 4.f},
            {"oscCUnison", 5.f}, {"oscADetune", 29.f}, {"oscCDetune", 31.f}, {"oscAWidth", 88.f},
            {"oscCWidth", 84.f}, {"stackDetune", 39.f}, {"stackWidth", 89.f}, {"stackPhase", 64.f},
            {"stackSub", 18.f}, {"output", -16.f}, {"delayMix", 0.f} })
        set(synth, id, value);
}

inline AudioBuffer<float> render(AudioProcessor& synth, const MidiBuffer& score, double rate, int block = 128,
                                 const std::function<void(int)>& automate = {})
{
    constexpr int total = 24576;
    synth.setRateAndBufferSizeDetails(rate, block);
    synth.prepareToPlay(rate, block);
    AudioBuffer<float> output(synth.getMainBusNumOutputChannels(), total);
    for (int first = 0; first < total; first += block)
    {
        if (automate) automate(first);
        MidiBuffer midi;
        midi.addEvents(score, first, block, -first);
        AudioBuffer<float> part(output.getArrayOfWritePointers(), output.getNumChannels(), first, block);
        synth.processBlock(part, midi);
    }
    synth.releaseResources();
    return output;
}

inline float sidePeak(const AudioBuffer<float>& audio, int start = 0, int end = 24576)
{
    float peak = 0.f;
    for (int i = start; i < end; ++i)
        peak = std::max(peak, std::abs(audio.getSample(0, i) - audio.getSample(1, i)));
    return peak;
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "the parameter or Program grid moved");
    for (const auto& [id, index, minimum, neutral, maximum] :
         { std::tuple{depthId, 194, 0.f, 0.f, 100.f}, std::tuple{pivotId, 195, 24.f, 48.f, 84.f} })
    {
        auto* param = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(id));
        require(param && param == parameters[index] && param->getVersionHint() == 24 && param->isAutomatable() &&
                param->convertFrom0to1(0.f) == minimum && param->convertFrom0to1(parameters[index]->getDefaultValue()) == neutral &&
                param->convertFrom0to1(1.f) == maximum, "incorrect range or automation identity for " + String(id));
    }
    for (auto path : {Path::classicA, Path::layerB, Path::stackA})
        for (double rate : {48000., 96000.})
        {
            patch(synth, path);
            const auto bass = heldNote(34), middle = heldNote(42), upper = heldNote(53), pivot = heldNote(48);
            const auto bassOpen = render(synth, bass, rate), middleOpen = render(synth, middle, rate);
            const auto upperOpen = render(synth, upper, rate), pivotOpen = render(synth, pivot, rate);
            require(sidePeak(bassOpen) > .005f && sidePeak(middleOpen) > .005f && sidePeak(upperOpen) > .005f,
                    "the wide baseline lacks stereo energy in path " + String(int(path)));
            set(synth, pivotId, 84.f);
            require(difference(bassOpen, render(synth, bass, rate)) == 0.f, "the pivot changed a neutral patch");
            set(synth, pivotId, 48.f);
            set(synth, depthId, 100.f);
            const auto bassNarrow = render(synth, bass, rate), middleNarrow = render(synth, middle, rate);
            require(sidePeak(bassNarrow) == 0.f && std::abs(sidePeak(middleNarrow) - .5f * sidePeak(middleOpen)) < 1.e-6f,
                    "the bass did not center or the octave transition changed");
            require(difference(upperOpen, render(synth, upper, rate)) == 0.f && difference(pivotOpen, render(synth, pivot, rate)) == 0.f,
                    "the pivot and higher keys must retain the existing stereo image");
            for (int i = 0; i < bassNarrow.getNumSamples(); ++i)
                require(std::abs(.5f * (bassOpen.getSample(0, i) + bassOpen.getSample(1, i)) - bassNarrow.getSample(0, i)) < 1.e-6f,
                        "narrowing changed the bass mid signal");
        }

    patch(synth, Path::classicA);
    const auto bass = heldNote(36);
    const auto neutral = render(synth, bass, 48000.);
    const auto automate = [&](int first) {
        if (first == 8192) set(synth, depthId, 100.f);
        if (first == 16384) set(synth, pivotId, 36.f);
    };
    const auto moved = render(synth, bass, 48000., 128, automate);
    set(synth, depthId, 0.f);
    set(synth, pivotId, 48.f);
    require(difference(neutral, moved, 0, 8192) == 0.f && difference(neutral, moved, 8192, 8193) < .001f &&
            sidePeak(moved, 9472, 16384) == 0.f && difference(neutral, moved, 17920, 24576) == 0.f &&
            difference(moved, render(synth, bass, 48000., 256, automate)) == 0.f,
            "held depth or pivot automation did not slew, settle and reproduce across callbacks");

    set(synth, pivotId, 49.f);
    set(synth, depthId, 83.5f);
    const auto active = render(synth, bass, 96000.);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth fresh;
    fresh.setStateInformation(state.getData(), int(state.getSize()));
    require(fresh.state.getRawParameterValue(pivotId)->load() == 49.f &&
            std::abs(fresh.state.getRawParameterValue(depthId)->load() - 83.5f) < .001f &&
            difference(active, render(fresh, bass, 96000.)) == 0.f, "the saved width settings did not recall exactly");
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (const auto* id : {depthId, pivotId}) legacy.removeChild(legacy.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), state);
    fresh.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(neutral, render(fresh, bass, 48000.)) == 0.f, "an older preset inherited active narrowing");

    auto monoLayout = synth.getBusesLayout();
    monoLayout.outputBuses.set(0, AudioChannelSet::mono());
    require(synth.setBusesLayout(monoLayout), "mono layout unavailable");
    const auto narrowedMono = render(synth, bass, 48000.);
    set(synth, depthId, 0.f);
    require(difference(narrowedMono, render(synth, bass, 48000.)) == 0.f, "a mono instance changed");
}
}
