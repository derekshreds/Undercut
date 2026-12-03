#pragma once

#include "VectorFilterSlopeChecks.h"

namespace studio::vectorPhaseScatterChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;

constexpr const char* ids[]{"layerAPhaseScatter", "layerBPhaseScatter"};
constexpr int frames = 16384, first = 64, second = 8192 + first, automateAt = 1024, held = 2500;

inline void require(bool condition, const String& message)
{
    if (!condition) throw std::runtime_error(("Vector phase scatter: " + message).toStdString());
}

inline AudioBuffer<float> strike(VectorSynth& synth, int block, int automationLayer = -1)
{
    synth.prepareToPlay(48000., block);
    AudioBuffer<float> output(2, frames);
    MidiBuffer score;
    for (const auto at : {first, second})
    {
        score.addEvent(MidiMessage::noteOn(12, 57, .8f), at);
        score.addEvent(MidiMessage::noteOff(12, 57), at + held);
    }
    for (int at = 0; at < frames;)
    {
        int count = std::min(block, frames - at);
        if (automationLayer >= 0)
        {
            if (at == automateAt) set(synth, ids[automationLayer], 100.f);
            if (at < automateAt) count = std::min(count, automateAt - at);
        }
        MidiBuffer midi;
        midi.addEvents(score, at, count, -at);
        AudioBuffer<float> view(output.getArrayOfWritePointers(), 2, at, count);
        synth.processBlock(view, midi);
        at += count;
    }
    synth.releaseResources();
    return output;
}

inline void neutralPatch(VectorSynth& synth, Path path)
{
    patch(synth, path, 3000.f, 0);
    set(synth, "layerAFilterBypass", 1.f);
    set(synth, "layerBFilterBypass", 1.f);
    set(synth, "ampRelease", 3.f);
    set(synth, "layerBAmpRelease", 3.f);
}

inline float repeatDelta(const AudioBuffer<float>& audio)
{
    float result = 0.f;
    for (int i = 0; i < held; ++i)
        result = std::max(result, std::abs(audio.getSample(0, first + i) - audio.getSample(0, second + i)));
    return result;
}

inline double correlation(const AudioBuffer<float>& a, const AudioBuffer<float>& b)
{
    double aa = 0., bb = 0., ab = 0.;
    for (int i = first + 512; i < first + 2048; ++i)
    {
        const double x = a.getSample(0, i), y = b.getSample(0, i);
        aa += x * x;
        bb += y * y;
        ab += x * y;
    }
    return ab / std::sqrt(aa * bb);
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray idsBeforeScatter;
    for (int i = 0; i < 185; ++i)
    {
        auto* parameter = dynamic_cast<RangedAudioParameter*>(parameters[i]);
        require(parameter && parameter->getParameterIndex() == i, "legacy parameter ordinal moved");
        idsBeforeScatter.add(parameter->getParameterID());
    }
    const auto prefix = idsBeforeScatter.joinIntoString("\n");
    require(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
                "0637cd51b1ebe4b327b1dcfccba0db45ee672aa936b7e9d3d5750d4c00b56358",
            "0.46 parameter ordering changed");
    for (int i = 0; i < 2; ++i)
    {
        auto* amount = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(ids[i]));
        require(amount && amount == parameters[185 + i] && amount->getVersionHint() == 19 &&
                    amount->isAutomatable() && amount->getLabel() == "%" &&
                    parameters[185 + i]->getDefaultValue() == 0.f && amount->convertFrom0to1(1.f) == 100.f,
                "unexpected host scatter range, default or identity");
    }

    for (auto path : {Path::classicA, Path::layerB})
    {
        const auto layer = path == Path::layerB ? 1 : 0;
        neutralPatch(synth, path);
        const auto fixed = strike(synth, 128);
        require(repeatDelta(fixed) == 0.f, "zero scatter lost the fixed phase for repeated notes");
        set(synth, ids[1 - layer], 100.f);
        require(difference(fixed, strike(synth, 128), 0, frames) == 0.f, "the other layer's scatter leaked");
        const auto written = strike(synth, 128, layer);
        const auto beforeRetrigger = difference(fixed, written, 0, second);
        const auto nextStrike = difference(fixed, written, second, second + held);
        require(beforeRetrigger == 0.f && nextStrike > .04f,
                "phase automation changed a held voice or missed the next trigger on layer " + String(layer) +
                    " (" + String(beforeRetrigger, 9) + ", " + String(nextStrike, 9) + ")");
        set(synth, ids[layer], 51.f);
        const auto scattered = strike(synth, 128);
        require(repeatDelta(scattered) > .022f && difference(fixed, scattered, 0, frames) > .04f &&
                    difference(scattered, strike(synth, 67), 0, frames) == 0.f &&
                    difference(scattered, strike(synth, 257), 0, frames) == 0.f,
                "repeated voices did not vary or recall changed with the host block size");

        MemoryBlock state;
        synth.getStateInformation(state);
        VectorSynth reopened;
        reopened.setStateInformation(state.getData(), int(state.getSize()));
        require(difference(scattered, strike(reopened, 128), 0, frames) == 0.f, "phase scatter did not recall exactly");
        auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
        for (const auto* id : ids) old.removeChild(old.getChildWithProperty("id", id), nullptr);
        MemoryBlock legacy;
        AudioProcessor::copyXmlToBinary(*old.createXml(), legacy);
        reopened.setStateInformation(legacy.getData(), int(legacy.getSize()));
        require(difference(fixed, strike(reopened, 128), 0, frames) == 0.f,
                "loading a 0.46 patch retained a previous scatter amount");
    }

    neutralPatch(synth, Path::stackA);
    set(synth, "stackMix", 58.f);
    set(synth, "stackPhase", 78.f);
    set(synth, "stackSub", 44.f);
    const auto stack = strike(synth, 128);
    set(synth, ids[0], 100.f);
    require(difference(stack, strike(synth, 128), 0, frames) == 0.f,
            "Classic scatter changed Stack's phase, blend or sub");

    neutralPatch(synth, Path::classicA);
    set(synth, "oscAShape", 0.f);
    set(synth, "oscATune", 0.f);
    set(synth, ids[0], 100.f);
    const auto master = strike(synth, 128);
    set(synth, "oscALevel", 0.f);
    set(synth, "oscBShape", 0.f);
    set(synth, "oscBLevel", 72.f);
    set(synth, "oscBTune", 0.f);
    set(synth, "oscBUnison", 1.f);
    const auto unsynced = strike(synth, 128);
    set(synth, "oscBSyncPitch", 0.f);
    set(synth, "oscBSyncMix", 100.f);
    const auto synced = strike(synth, 128);
    require(correlation(master, synced) > .97 && correlation(master, unsynced) < .90,
            "hard sync lost the scattered master phase or the free slave followed it");
}
} // namespace studio::vectorPhaseScatterChecks
