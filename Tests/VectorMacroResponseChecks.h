#pragma once

#include "../Plugins/VectorModulation.h"
#include "../Plugins/VectorSynth.h"
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>

namespace studio::vectorMacroResponseChecks
{
using namespace juce;

inline void expect(bool condition, const char* detail)
{
    if (!condition)
        throw std::runtime_error((String("Vector macro response: ") + detail).toStdString());
}

inline void set(VectorSynth& synth, const String& id, float value)
{
    auto* parameter = synth.state.getParameter(id);
    expect(parameter != nullptr, "missing parameter");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

inline AudioBuffer<float> render(VectorSynth& synth)
{
    constexpr int samples = 8192, block = 128;
    synth.prepareToPlay(48000., block);
    AudioBuffer<float> output(2, samples);
    MidiBuffer midi;
    midi.addEvent(MidiMessage::noteOn(1, 57, .8f), 0);
    for (int i = 0; i < samples; i += block)
    {
        AudioBuffer<float> part(output.getArrayOfWritePointers(), 2, i, block);
        synth.processBlock(part, midi);
        midi.clear();
    }
    return output;
}

inline float difference(const AudioBuffer<float>& a, const AudioBuffer<float>& b)
{
    float error = 0.f;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            error = std::max(error, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
    return error;
}

inline void check()
{
    using namespace vectorMod;
    for (float curve : {-100.f, -65.f, 0.f, 65.f, 100.f})
    {
        float previous = 0.f;
        for (int step = 0; step <= 257; ++step)
        {
            const auto input = float(step) / 257.f;
            const auto mapped = macroResponse(input, curve);
            expect(mapped >= previous && mapped <= 1.f && (curve != 0.f || mapped == input),
                   "response is unbounded, nonmonotonic or changed the linear path");
            previous = mapped;
        }
        expect(macroResponse(0.f, curve) == 0.f && previous == 1.f, "response moved a gesture endpoint");
    }

    VectorSynth synth;
    synth.setCurrentProgram(0);
    constexpr int priorParameterCount = 175;
    const auto& layout = synth.getParameters();
    expect(layout.size() >= priorParameterCount + macros && synth.getNumPrograms() >= 41,
           "factory or automation count moved");
    StringArray legacyIds;
    for (int i = 0; i < priorParameterCount; ++i)
    {
        auto* parameter = dynamic_cast<RangedAudioParameter*>(layout[i]);
        expect(parameter && parameter->getParameterIndex() == i, "legacy parameter ordinal moved");
        legacyIds.add(parameter->getParameterID());
    }
    // Ordered native IDs of the 0.41 parameter table, joined with LF.
    const auto prefix = legacyIds.joinIntoString("\n");
    expect(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
               "cb72db1342678ca2a22cd394254ffa344ffd18e40f87890887f8d9c6bb61e7ab",
           "the complete 0.41 parameter prefix changed");
    using Setting = std::pair<const char*, float>;
    for (auto [id, value] : {Setting{"oscAShape", 3}, {"oscAUnison", 1}, {"oscALevel", 100}, {"oscBLevel", 0},
                            {"layerALevel", 100}, {"layerBLevel", 0}, {"layerAFilterBypass", 1},
                            {"lfoPitch", 0}, {"lfoFilter", 0}, {"delayMix", 0}, {"ampAttack", 1},
                            {"ampSustain", 100}, {"route1MacroSource", 1}, {"route1Target", float(pitch)},
                            {"route1Depth", -50}, {"route2MacroSource", 1}, {"route2Target", float(pan)},
                            {"route2Depth", 80}, {"route3MacroSource", 2}, {"route3Target", float(gain)}, {"route3Depth", 50}})
        set(synth, id, value);
    for (int i = 0; i < macros; ++i)
    {
        auto* response = synth.state.getParameter(macroCurveId(i));
        const auto raw = synth.state.getRawParameterValue(macroCurveId(i));
        expect(response && raw && layout[priorParameterCount + i] == response &&
                   response->getParameterIndex() == priorParameterCount + i && response->getVersionHint() == 15 && response->isAutomatable() &&
                   response->getDefaultValue() == .5f && raw->load() == 0.f && response->getText(.5f, 0) == "Linear",
               "response registration or default is wrong");
        expect(std::abs(response->convertFrom0to1(response->getValueForText("Late 32.5%")) + 32.5f) < .001f,
               "host response text did not round trip");
    }
    synth.showRouteActivity(true);
    set(synth, "macro1", 50.f);
    set(synth, "macro2", 50.f);
    const auto linear = render(synth);
    expect(std::abs(synth.routeActivity(0) + .25f) < .00001f &&
           std::abs(synth.routeActivity(1) - .4f) < .00001f &&
           std::abs(synth.routeActivity(2) - .25f) < .00001f, "wrong linear depth");
    set(synth, "macro1Curve", 100.f);
    const auto early = render(synth);
    expect(std::abs(synth.routeActivity(0) + 4.f / 9.f) < .00001f &&
           std::abs(synth.routeActivity(1) - .8f * 8.f / 9.f) < .00001f &&
           std::abs(synth.routeActivity(2) - .25f) < .00001f,
           "early response did not reach both signed depths independently of another macro");
    set(synth, "macro1Curve", -100.f);
    const auto late = render(synth);
    expect(std::abs(synth.routeActivity(0) + .5f / 9.f) < .00001f &&
           std::abs(synth.routeActivity(1) - .8f / 9.f) < .00001f &&
           difference(early, linear) > .01f && difference(late, linear) > .01f,
           "late response or audible curve effect is missing");
    for (float endpoint : {0.f, 100.f})
    {
        set(synth, "macro1", endpoint);
        set(synth, "macro1Curve", 0.f);
        const auto reference = render(synth);
        for (float curve : {-100.f, 100.f})
        {
            set(synth, "macro1Curve", curve);
            expect(difference(reference, render(synth)) == 0.f, "response changed endpoint PCM");
        }
    }

    set(synth, "macro1", 50.f);
    set(synth, "macro1Curve", 100.f);
    synth.selectComparisonSlot(1);
    set(synth, "macro1Curve", -100.f);
    MemoryBlock bytes;
    synth.getStateInformation(bytes);
    VectorSynth recalled;
    recalled.setStateInformation(bytes.getData(), int(bytes.getSize()));
    expect(recalled.activeComparisonSlot() == 1 && recalled.state.getRawParameterValue("macro1Curve")->load() == -100.f,
           "current comparison slot lost its response parameter");
    const auto currentResidual = difference(late, render(recalled));
    if (currentResidual > .000002f)
        throw std::runtime_error((String("Current macro response recall residual ") + String(currentResidual, 9)).toStdString());
    recalled.selectComparisonSlot(0);
    expect(recalled.state.getRawParameterValue("macro1Curve")->load() == 100.f &&
           difference(early, render(recalled)) < .000002f, "parked comparison slot lost its response");

    auto xml = AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize()));
    auto older = ValueTree::fromXml(*xml);
    for (int i = 0; i < macros; ++i)
        older.removeChild(older.getChildWithProperty("id", macroCurveId(i)), nullptr);
    AudioProcessor::copyXmlToBinary(*older.createXml(), bytes);
    recalled.setStateInformation(bytes.getData(), int(bytes.getSize()));
    expect(recalled.state.getRawParameterValue("macro1Curve")->load() == 0.f &&
           difference(linear, render(recalled)) < .000002f, "legacy state inherited an active curve or changed linear PCM");
    recalled.setCurrentProgram(0);
    expect(recalled.state.getRawParameterValue("macro1Curve")->load() == 0.f, "factory program did not restore Linear");
}
}
