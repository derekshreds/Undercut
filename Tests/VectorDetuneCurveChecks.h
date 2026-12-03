#pragma once

#include "../Plugins/VectorStack.h"
#include "VectorKeyTrackingChecks.h"

namespace studio::vectorDetuneCurveChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;
using vectorKeyTrackingChecks::heldNote;
using vectorKeyTrackingChecks::render;

constexpr auto id = "stackDetuneCurve";

inline void require(bool condition, const String& message)
{
    if (!condition) throw std::runtime_error(("Vector detune curve: " + message).toStdString());
}

inline void checkLayout()
{
    using namespace vectorStack;
    const auto original = detuneLayout(0.f);
    require(original == detunePositions, "the neutral placement grid moved");
    auto previous = detuneLayout(-100.f);
    for (const auto amount : {-100.f, -50.f, 0.f, 50.f, 100.f})
    {
        const auto placement = detuneLayout(amount);
        require(placement.front() == -1.f && placement.back() == 1.f && placement[3] == 0.f,
                "center or outer pitch anchors moved");
        for (size_t i = 4; i < placement.size() - 1; ++i)
            require(placement[i] > placement[i - 1] && placement[i] == -placement[6 - i] &&
                        (amount == -100.f || placement[i] > previous[i]),
                    "the inner lanes did not move symmetrically and monotonically");
        previous = placement;
    }
    require(detuneLayout(-100.f)[4] < .03f && previous[4] > .56f, "the new range does not shape the inside pair");

    Controls base, wide, tight;
    for (auto entry : {std::pair{&base, 0.f}, std::pair{&wide, 100.f}, std::pair{&tight, -100.f}})
    {
        entry.first->set(93.f, 61.f, 87.f, 92.f, 34.f, 8.f, 3, 4.f, entry.second);
        entry.first->setHarmony(68.f, 2);
    }
    require(base.left == wide.left && base.right == wide.right && base.left == tight.left && base.right == tight.right &&
                base.harmonyPitch == wide.harmonyPitch && base.harmonyPitch == tight.harmonyPitch,
            "the new curve moved pan positions or harmony intervals");

    const auto& tables = Waves::get();
    Voice v;
    v.start(289u, 1135u, 440., 48000., base.phase);
    v.prepare(tables, base, 440., 3200., 1.f, 48000., 16);
    const auto steps = v.steps;
    const auto sub = v.subStep;
    const auto& decimator = DecimatorDesign::get();
    for (int i = 0; i < 73; ++i)
        v.next(tables, v.smooth, decimator, 0.f, 0.f, 1.f, 0);
    const auto phases = v.phases;
    const auto subPhase = v.subPhase;
    v.prepare(tables, wide, 440., 3200., 1.f, 48000., 16);
    require(v.smooth.pitch[4] > base.pitch[4] && v.smooth.pitch[4] < wide.pitch[4],
            "changing curve moved directly to the target tuning");
    for (auto* target : {&wide, &tight, &base})
    {
        for (int i = 0; i < 330; ++i)
        {
            v.prepare(tables, *target, 440., 3200., 1.f, 48000., 16);
            require(v.steps.front() == steps.front() && v.steps.back() == steps.back() && v.steps[3] == steps[3] &&
                        v.subStep == sub && v.subPhase == subPhase && v.phases == phases,
                    "tuning the curve moved a pitch anchor or reset oscillator phase");
            for (size_t j = 4; j < 7; ++j)
                require(std::abs(v.smooth.pitch[j] * v.smooth.pitch[6 - j] - 1.f) < 2.e-7f &&
                            std::abs(double(v.harmonySteps[j]) / v.steps[j] - target->harmonyPitch[j]) < .0002,
                        "the live glide moved the note center or altered a harmony interval");
        }
        require(v.smooth.pitch == target->pitch, "the glide did not settle exactly on the selected shape");
    }
}

inline void check()
{
    VectorSynth synth;
    const auto& all = synth.getParameters();
    require(all.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray prefixIds;
    for (int i = 0; i < 191; ++i)
    {
        const auto* prior = dynamic_cast<RangedAudioParameter*>(all[i]);
        require(prior && prior->getParameterIndex() == i, "an earlier parameter index moved");
        prefixIds.add(prior->getParameterID());
    }
    const auto prefix = prefixIds.joinIntoString("\n");
    require(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
                "76bc1d95a4159672b82185a9075916dd921154638e92c6fada283da4350ff185",
            "the 0.54 native parameter ordering changed");
    auto* curve = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(id));
    require(curve && curve == all[191] && curve->getVersionHint() == 22 && curve->isAutomatable() &&
                curve->getLabel() == "%" && all[191]->getDefaultValue() == .5f &&
                curve->convertFrom0to1(0.f) == -100.f && curve->convertFrom0to1(1.f) == 100.f,
            "the curve's host range, default or identity moved");
    checkLayout();

    const auto score = heldNote(69);
    patch(synth, Path::stackA, 4600.f, 0);
    for (const auto entry : {std::pair{"stackDetune", 49.f}, {"stackWidth", 91.f}, {"stackPhase", 70.f},
                             {"stackSub", 30.f}, {"stackHarmonyMix", 45.f}, {"stackWingIntervals", 2.f},
                             {"rippleSaw", 21.f}, {"rippleWheelDepth", 53.f}})
        set(synth, entry.first, entry.second);
    const auto original = render(synth, score);
    set(synth, id, -72.f);
    const auto tight = render(synth, score);
    set(synth, id, 74.f);
    const auto wide = render(synth, score);
    require(difference(tight, wide) > .024f && difference(original, tight) > .014f &&
                difference(original, wide) > .014f,
            "shaping the inner saws did not audibly change the stereo Stack");

    set(synth, id, 0.f);
    const auto moved = render(synth, score, [&](int at) {
        if (at == 8192) set(synth, id, -100.f);
        if (at == 16384) set(synth, id, 100.f);
    });
    require(difference(original, moved, 0, 8192) == 0.f &&
                difference(original, moved, 8192, 8193) < .001f &&
                difference(original, moved, 10000, 16000) > .015f,
            "live automation reset or failed to move a playing saw bank");

    set(synth, id, 74.f);
    MemoryBlock saved;
    synth.getStateInformation(saved);
    VectorSynth restored;
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    require(difference(wide, render(restored, score)) == 0.f, "curve state did not recall sample-exactly");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    old.removeChild(old.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), saved);
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    require(difference(original, render(restored, score)) == 0.f, "older presets retained the last curve setting");
}
} // namespace studio::vectorDetuneCurveChecks
