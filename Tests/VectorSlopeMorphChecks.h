#pragma once

#include "VectorKeyTrackingChecks.h"

namespace studio::vectorSlopeMorphChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::fundamental;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::require;
using vectorFilterSlopeChecks::set;

constexpr std::array ids{"layerAFilterPoleMorph", "layerBFilterPoleMorph"};
constexpr std::array slope{"layerAFilterSlope", "layerBFilterSlope"};

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "slope morph layout moved");
    for (size_t layer = 0; layer < ids.size(); ++layer)
    {
        auto* exposed = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(ids[layer]));
        require(exposed && exposed == parameters[192 + int(layer)] && exposed->getVersionHint() == 23 &&
                    exposed->isAutomatable() && parameters[192 + int(layer)]->getDefaultValue() == 0.f &&
                    exposed->convertFrom0to1(.5f) == 50.f && exposed->convertFrom0to1(1.f) == 100.f,
                "slope morph range or automation identity changed");
    }

    const auto render = [&](double rate = 48000.) { return vectorFilterSlopeChecks::render(synth, true, rate); };
    for (const auto path : {Path::classicA, Path::layerB, Path::stackA})
        for (const auto rate : {48000., 96000.})
            for (int mode : {0, 1, 2})
            {
                const size_t layer = path == Path::layerB ? 1 : 0;
                patch(synth, path, mode == 2 ? 1600.f : 120.f, mode);
                const auto original = render(rate);
                set(synth, ids[1 - layer], 75.f);
                require(difference(original, render(rate)) == 0.f, "slope morph leaked to the other layer");
                set(synth, ids[layer], 50.f);
                const auto intermediate = render(rate);
                set(synth, ids[layer], 100.f);
                const auto morphedSteep = render(rate);
                set(synth, ids[layer], 0.f);
                set(synth, slope[layer], 1.f);
                const auto steep = render(rate);
                require(difference(steep, morphedSteep) == 0.f, "morph changed the historical steep endpoint");
                set(synth, ids[layer], 50.f);
                require(difference(intermediate, render(rate)) == 0.f, "slope directions disagree at halfway");
                set(synth, ids[layer], 100.f);
                require(difference(original, render(rate)) == 0.f, "morph changed the historical original endpoint");
                if (mode != 1)
                {
                    const auto before = fundamental(original, rate), middle = fundamental(intermediate, rate);
                    const auto after = fundamental(steep, rate);
                    const auto firstDrop = 20. * std::log10(before / middle);
                    const auto secondDrop = 20. * std::log10(middle / after);
                    require(firstDrop > 9. && secondDrop > 9. && std::abs(firstDrop - secondDrop) < 1.2,
                            "the intermediate low/high-pass slope did not contribute one extra pole");
                }
                else
                {
                    require(difference(original, intermediate) > 1.e-5f &&
                                difference(intermediate, steep) > 1.e-5f,
                            "band-pass slope morph did not interpolate its endpoint responses");
                }
            }

    patch(synth, Path::layerB, 720.f, 0);
    set(synth, "oscCShape", 0.f);
    set(synth, "layerBResonance", 67.f);
    set(synth, slope[1], 1.f);
    const auto score = vectorKeyTrackingChecks::heldNote(48);
    const auto neutral = vectorKeyTrackingChecks::render(synth, score);
    const auto animated = vectorKeyTrackingChecks::render(synth, score, [&](int at) {
        if (at == 8192) set(synth, ids[1], 100.f);
        if (at == 16384) set(synth, ids[1], 0.f);
    });
    require(difference(neutral, animated, 0, 8192) == 0.f &&
                difference(neutral, animated, 8192, 8193) < .001f &&
                difference(neutral, animated, 9856, 16384) > .004f &&
                difference(neutral, animated, 18432, 24576) == 0.f,
            "held saw morph did not glide, reveal new harmonics, and return to the original tone");

    set(synth, ids[1], 66.f);
    set(synth, "layerBFilterBypass", 1.f);
    const auto bypass = render();
    set(synth, ids[1], 0.f);
    require(difference(bypass, render()) == 0.f, "bypass still changed with slope morph");
    set(synth, "layerBFilterBypass", 0.f);
    set(synth, ids[1], 66.f);
    const auto reference = render();
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth fresh;
    fresh.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(reference, vectorFilterSlopeChecks::render(fresh)) == 0.f,
            "the saved intermediate setting recalled different audio");
    auto stored = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (const auto* id : ids) stored.removeChild(stored.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*stored.createXml(), state);
    fresh.setStateInformation(state.getData(), int(state.getSize()));
    set(synth, ids[1], 0.f);
    require(difference(render(), vectorFilterSlopeChecks::render(fresh)) == 0.f,
            "pre-morph state inherited the latest slope");
}
}
