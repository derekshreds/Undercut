#pragma once

#include "VectorFilterSlopeChecks.h"
#include <functional>

namespace studio::vectorKeyTrackingChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector filter key tracking: " + message).toStdString());
}

constexpr const char* tracking[]{"layerAFilterKeyTrack", "layerBFilterKeyTrack"};

inline MidiBuffer heldNote(int note)
{
    MidiBuffer midi;
    midi.addEvent(MidiMessage::noteOn(1, note, .8f), 0);
    return midi;
}

inline AudioBuffer<float> render(VectorSynth& synth, const MidiBuffer& score,
                                 const std::function<void(int)>& automate = {})
{
    constexpr int frames = 24576, block = 128;
    synth.prepareToPlay(48000., block);
    AudioBuffer<float> output(2, frames);
    for (int start = 0; start < frames; start += block)
    {
        if (automate) automate(start);
        MidiBuffer midi;
        midi.addEvents(score, start, block, -start);
        AudioBuffer<float> part(output.getArrayOfWritePointers(), 2, start, block);
        synth.processBlock(part, midi);
    }
    synth.releaseResources();
    return output;
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray legacyIds;
    for (int i = 0; i < 181; ++i)
    {
        auto* param = dynamic_cast<RangedAudioParameter*>(parameters[i]);
        require(param && param->getParameterIndex() == i, "legacy parameter ordinal moved");
        legacyIds.add(param->getParameterID());
    }
    const auto prefix = legacyIds.joinIntoString("\n");
    require(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
                "d6df224895b44522df67fa9dc9dbe4ede931ca78fd3a402f0808734ffa38b0bd",
            "the complete 0.43 parameter prefix changed");
    for (int layer = 0; layer < 2; ++layer)
    {
        auto* param = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(tracking[layer]));
        require(param && param == parameters[181 + layer] && param->getVersionHint() == 17 && param->isAutomatable() &&
                    param->getLabel() == "%" && param->convertFrom0to1(0.f) == -100.f &&
                    param->convertFrom0to1(parameters[181 + layer]->getDefaultValue()) == 0.f &&
                    param->convertFrom0to1(1.f) == 100.f,
                "unexpected tracking range, default or host identity");
    }

    for (auto path : {Path::classicA, Path::layerB, Path::stackA})
    {
        const int layer = path == Path::layerB ? 1 : 0;
        const auto* cutoff = layer == 0 ? "cutoff" : "layerBCutoff";
        for (float slope : {0.f, 1.f})
        {
            patch(synth, path, 1200.f, 0);
            set(synth, layer == 0 ? "layerAFilterSlope" : "layerBFilterSlope", slope);
            const auto base = render(synth, heldNote(72));
            set(synth, tracking[1 - layer], 100.f);
            require(difference(base, render(synth, heldNote(72))) == 0.f, "the other layer's tracking leaked into the active filter");
            const auto middleC = render(synth, heldNote(60));
            set(synth, tracking[layer], -100.f);
            require(difference(middleC, render(synth, heldNote(60))) == 0.f, "the written C4 reference shifted");

            constexpr std::array settings{std::tuple{72, 100.f, 2400.f}, std::tuple{72, -100.f, 600.f},
                                          std::tuple{48, 100.f, 600.f}, std::tuple{84, 50.f, 2400.f}};
            for (const auto& [note, amount, expectedHz] : settings)
            {
                set(synth, cutoff, 1200.f);
                set(synth, tracking[layer], amount);
                const auto score = heldNote(note);
                const auto tracked = render(synth, score);
                set(synth, tracking[layer], 0.f);
                const auto neutral = render(synth, score);
                set(synth, cutoff, expectedHz);
                require(difference(tracked, neutral) > .001f &&
                            difference(tracked, render(synth, score)) < 1.e-6f,
                        "signed response diverged from the equivalent cutoff in path " + String(int(path)));
            }
        }
    }

    patch(synth, Path::classicA, 510.f, 0);
    const auto score = heldNote(84);
    const auto neutral = render(synth, score);
    const auto switched = render(synth, score, [&](int start) {
        if (start == 8192) set(synth, tracking[0], 100.f);
        if (start == 16384) set(synth, tracking[0], 0.f);
    });
    require(difference(neutral, switched, 0, 8192) == 0.f &&
                difference(neutral, switched, 8192, 8193) < .001f &&
                difference(neutral, switched, 12288, 16384) > .01f &&
                difference(neutral, switched, 21376, 24576) < 1.e-6f,
            "held-note automation did not transition back to the zero-depth sound");

    patch(synth, Path::classicA, 1200.f, 0);
    set(synth, "oscALevel", 0.f);
    set(synth, "layerANoise", 100.f);
    set(synth, "voiceMode", 2.f);
    set(synth, "glideTime", 1000.f);
    set(synth, tracking[0], 100.f);
    const auto noise = render(synth, heldNote(72));
    auto bentScore = heldNote(72);
    bentScore.addEvent(MidiMessage::pitchWheel(1, 16383), 4096);
    set(synth, "oscATune", -24.f);
    require(difference(noise, render(synth, bentScore)) == 0.f, "oscillator tuning or pitch bend changed the tracked filter");
    auto legato = heldNote(60);
    legato.addEvent(MidiMessage::noteOn(1, 72, .8f), 8192);
    const auto retuned = render(synth, legato);
    set(synth, tracking[0], 0.f);
    set(synth, "cutoff", 2400.f);
    require(difference(retuned, render(synth, legato), 16384, 24576) < 1.e-6f,
            "a legato voice tracked gliding oscillator pitch instead of the new written note");

    patch(synth, Path::classicA, 510.f, 0);
    set(synth, tracking[0], 62.25f);
    set(synth, tracking[1], -36.5f);
    const auto reference = render(synth, score);
    MemoryBlock saved;
    synth.getStateInformation(saved);
    VectorSynth reopened;
    reopened.setStateInformation(saved.getData(), int(saved.getSize()));
    require(reopened.state.getRawParameterValue(tracking[0])->load() == 62.25f &&
                reopened.state.getRawParameterValue(tracking[1])->load() == -36.5f &&
                difference(reference, render(reopened, score)) == 0.f,
            "serialized signed depths did not recall the patch");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    for (const auto* id : tracking) old.removeChild(old.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), saved);
    reopened.setStateInformation(saved.getData(), int(saved.getSize()));
    require(difference(neutral, render(reopened, score)) == 0.f &&
                reopened.state.getRawParameterValue(tracking[0])->load() == 0.f &&
                reopened.state.getRawParameterValue(tracking[1])->load() == 0.f,
            "an older preset inherited key tracking");
}
}
