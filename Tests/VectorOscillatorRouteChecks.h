#pragma once

#include "../Plugins/VectorModulation.h"
#include "VectorStereoKeyTrackingChecks.h"

namespace studio::vectorOscillatorRouteChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;
using vectorKeyTrackingChecks::heldNote;
using vectorStereoKeyTrackingChecks::render;
using vectorStereoKeyTrackingChecks::sidePeak;

inline void require(bool condition, const String& detail)
{
    if (!condition)
        throw std::runtime_error(("Vector oscillator routes: " + detail).toStdString());
}

inline void patch(VectorSynth& synth, Path path)
{
    vectorFilterSlopeChecks::patch(synth, path, 7200.f, 0);
    using Setting = std::pair<const char*, float>;
    for (const auto& [id, value] : {
        Setting{"oscAShape", 3.f}, {"oscCShape", 3.f}, {"oscBShape", 0.f}, {"oscDShape", 0.f},
        {"oscBUnison", 4.f}, {"oscDUnison", 4.f}, {"oscBDetune", 19.f}, {"oscDDetune", 23.f},
        {"oscBTune", 12.f}, {"oscDTune", 12.f}, {"oscAWidth", 0.f}, {"oscBWidth", 0.f},
        {"oscCWidth", 0.f}, {"oscDWidth", 0.f}, {"stackDetune", 31.f}, {"stackSub", 36.f},
        {"layerAFilterBypass", 1.f}, {"layerBFilterBypass", 1.f}, {"output", -12.f}
    })
        set(synth, id, value);
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 + vectorMod::slots, "oscillator routes were omitted");
    for (int slot = 0; slot < vectorMod::slots; ++slot)
    {
        auto* original = dynamic_cast<AudioParameterChoice*>(synth.state.getParameter(vectorMod::id(slot, "Target")));
        auto* oscillator = dynamic_cast<AudioParameterChoice*>(synth.state.getParameter(vectorMod::id(slot, "TextureTarget")));
        require(original && original->choices == vectorMod::destinations() &&
                original->choices.size() == 14 && oscillator && oscillator == parameters[196 + slot] &&
                oscillator->choices == vectorMod::oscillatorDestinationChoices() && oscillator->getIndex() == 0 &&
                oscillator->getVersionHint() == 25 && oscillator->isAutomatable(),
                "an original destination grid changed or a new destination is out of order");
        for (int option = 0; option < original->choices.size(); ++option)
            require(std::abs(original->convertTo0to1(float(option)) - float(option) / 13.f) < 1.e-6f,
                    "an existing normalized automation choice changed");
    }

    const auto score = heldNote(41);
    for (auto path : {Path::classicA, Path::layerB, Path::stackA})
        for (double rate : {48000., 96000.})
        {
            patch(synth, path);
            const bool second = path == Path::layerB, stack = path == Path::stackA;
            if (!stack)
            {
                const auto level = second ? "oscDLevel" : "oscBLevel";
                const auto dry = render(synth, score, rate);
                set(synth, "route1MacroSource", 1.f);
                set(synth, "route1TextureTarget", second ? 3.f : 1.f);
                set(synth, "route1Depth", 70.f);
                require(difference(dry, render(synth, score, rate)) == 0.f,
                        "a Macro set to zero changed the closed patch");
                set(synth, "macro1", 100.f);
                const auto opened = render(synth, score, rate);
                require(difference(dry, opened) > .04f, "the second saw did not open");
                set(synth, "route1Depth", 0.f);
                set(synth, level, 70.f);
                require(difference(opened, render(synth, score, rate)) < 1.e-7f,
                        "Oscillator 2 level did not match setting the oscillator directly");
            }

            const auto narrow = render(synth, score, rate);
            require(sidePeak(narrow) == 0.f, "the narrow baseline is not centered");
            set(synth, "route2MacroSource", 1.f);
            set(synth, "route2TextureTarget", second ? 4.f : 2.f);
            set(synth, "route2Depth", 76.f);
            set(synth, "macro1", 100.f);
            const auto openWidth = render(synth, score, rate);
            require(sidePeak(openWidth) > .025f, "oscillator width did not spread from zero");
            set(synth, "route2Depth", 0.f);
            if (stack)
                set(synth, "stackWidth", 76.f);
            else
                set(synth, second ? "oscDWidth" : "oscBWidth", 76.f);
            require(difference(openWidth, render(synth, score, rate)) < 1.e-7f,
                    "unison width changed more than the intended generator width");
            set(synth, "route2Depth", -100.f);
            require(difference(narrow, render(synth, score, rate)) < 1.e-7f,
                    "negative unison width did not return to the centered bound");
        }

    patch(synth, Path::classicA);
    set(synth, "route1MacroSource", 1.f);
    set(synth, "route1Target", float(vectorMod::pitch));
    set(synth, "route1TextureTarget", 1.f);
    set(synth, "route1Depth", 65.f);
    set(synth, "route2MacroSource", 1.f);
    set(synth, "route2TextureTarget", 2.f);
    set(synth, "route2Depth", 78.f);
    const auto held = [&](VectorSynth& processor, int block) {
        set(processor, "macro1", 0.f);
        return render(processor, score, 48000., block, [&](int offset) {
            if (offset == 8192) set(processor, "macro1", 100.f);
            if (offset == 16384) set(processor, "macro1", 0.f);
        });
    };
    const auto neutral = render(synth, score, 48000.);
    const auto move = held(synth, 128);
    require(difference(neutral, move, 0, 8192) == 0.f &&
            difference(neutral, move, 8192, 8193) < .02f && sidePeak(move, 11000, 16384) > .025f &&
            difference(neutral, move, 23552, 24576) < 1.e-6f &&
            difference(move, held(synth, 256)) == 0.f,
            "held gestures did not slew, return, or agree across host buffers");

    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth recalled;
    recalled.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(move, held(recalled, 128)) == 0.f, "saved oscillator routing changed the played gesture");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (int slot = 0; slot < vectorMod::slots; ++slot)
        old.removeChild(old.getChildWithProperty("id", vectorMod::id(slot, "TextureTarget")), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    recalled.setStateInformation(state.getData(), int(state.getSize()));
    require(recalled.state.getRawParameterValue("route1TextureTarget")->load() == 0.f &&
            recalled.state.getRawParameterValue("route1Target")->load() == float(vectorMod::pitch),
            "an earlier state lost its original destination or inherited the oscillator route");
}
}
