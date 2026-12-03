#pragma once

#include "VectorFilterDriveChecks.h"

namespace studio::vectorFilterEnvelopeVelocityChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;
using vectorFilterDriveChecks::partial;
using vectorKeyTrackingChecks::render;

constexpr const char* ids[]{"layerAFilterEnvVelocity", "layerBFilterEnvVelocity"};
constexpr int strikeAt = 155;

inline void require(bool condition, const String& message)
{
    if (!condition) throw std::runtime_error(("Vector filter envelope velocity: " + message).toStdString());
}

inline MidiBuffer strike(uint8 velocity)
{
    MidiBuffer notes;
    notes.addEvent(MidiMessage::noteOn(1, 69, velocity), strikeAt);
    return notes;
}

inline void voicePatch(VectorSynth& synth, Path path, float semitones)
{
    patch(synth, path, 205.f, 0);
    const bool b = path == Path::layerB;
    set(synth, b ? "oscCShape" : "oscAShape", 0);
    set(synth, b ? "layerBFilterAttack" : "filterAttack", 60.f);
    set(synth, b ? "layerBFilterDecay" : "filterDecay", 600.f);
    set(synth, b ? "layerBFilterSustain" : "filterSustain", 100.f);
    set(synth, b ? "layerBEnvAmount" : "envAmount", semitones);
    set(synth, b ? "layerBFilterSlope" : "layerAFilterSlope", 1.f);
    set(synth, b ? "layerBFilterDrive" : "layerAFilterDrive", 3.f);
    set(synth, b ? "layerBFilterKeyTrack" : "layerAFilterKeyTrack", 26.f);
    set(synth, b ? "layerBPhaseScatter" : "layerAPhaseScatter", 32.f);
    set(synth, "output", -20.f);
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray prefixIds;
    for (int i = 0; i < 189; ++i)
    {
        auto* parameter = dynamic_cast<RangedAudioParameter*>(parameters[i]);
        require(parameter && parameter->getParameterIndex() == i, "legacy parameter ordinal moved");
        prefixIds.add(parameter->getParameterID());
    }
    const auto before = prefixIds.joinIntoString("\n");
    require(SHA256(before.toRawUTF8(), before.getNumBytesAsUTF8()).toHexString() ==
                "8bcd8a231153149f0c9597e4ff47d8bd0b30a39e6d5f09ebdd5ed4128ecb162e",
            "the 0.52 native parameter ordering changed");
    for (int layer = 0; layer < 2; ++layer)
    {
        auto* control = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(ids[layer]));
        require(control && control == parameters[189 + layer] && control->isAutomatable() &&
                    control->getVersionHint() == 21 && control->getLabel() == "%" &&
                    control->convertFrom0to1(parameters[189 + layer]->getDefaultValue()) == 45.f &&
                    control->convertFrom0to1(0.f) == 0.f && control->convertFrom0to1(1.f) == 100.f,
                "envelope velocity range, default or host identity moved");
    }

    const auto soft = strike(42), hard = strike(127);
    const auto softMidi = MidiMessage::noteOn(1, 69, uint8(42)).getFloatVelocity();
    const auto softGain = softMidi * (.32f + .68f * softMidi);
    for (const auto path : {Path::classicA, Path::layerB, Path::stackA})
    {
        const auto layer = path == Path::layerB ? 1 : 0;
        const auto* depth = layer == 0 ? "envAmount" : "layerBEnvAmount";
        voicePatch(synth, path, 48.f);
        const auto classic = render(synth, soft);
        set(synth, ids[1 - layer], 0.f);
        require(difference(classic, render(synth, soft)) == 0.f, "envelope sensitivity leaked into the other layer");

        set(synth, ids[layer], 0.f);
        auto fixedSoft = render(synth, soft);
        const auto fixedHard = render(synth, hard);
        fixedSoft.applyGain(1.f / softGain);
        require(difference(fixedSoft, fixedHard) < 1.e-6f,
                "0% changed the envelope sweep between quiet and full velocity");

        set(synth, ids[layer], 100.f);
        const auto sensitive = render(synth, soft);
        require(difference(fixedHard, render(synth, hard)) == 0.f &&
                    difference(classic, sensitive, 0, strikeAt + 16) == 0.f &&
                    difference(classic, sensitive, strikeAt + 480, 8192) > .003f,
                "sensitivity shifted the start of the attack or changed a full-velocity note");
        require(partial(sensitive, 1320.) < .35 * partial(classic, 1320.),
                "quiet notes maintained their legacy upper harmonics with full sensitivity");

        set(synth, ids[layer], 0.f);
        set(synth, depth, 48.f * softGain);
        require(difference(sensitive, render(synth, soft)) < .00015f,
                "100% changed attack/decay timing rather than just scaling the envelope depth");
        const auto* bypass = layer == 0 ? "layerAFilterBypass" : "layerBFilterBypass";
        set(synth, bypass, 1.f);
        const auto skipped = render(synth, soft);
        set(synth, ids[layer], 100.f);
        require(difference(skipped, render(synth, soft)) == 0.f,
                "filter bypass retained envelope velocity");
    }

    voicePatch(synth, Path::classicA, 48.f);
    set(synth, "output", -8.f);
    const auto oldSound = render(synth, soft);
    constexpr int begin = 8192, end = 14336;
    const auto automate = render(synth, soft, [&](int at) {
        if (at == begin) set(synth, ids[0], 100.f);
        if (at == end) set(synth, ids[0], 45.f);
    });
    const auto unchanged = difference(oldSound, automate, 0, begin);
    const auto transition = difference(oldSound, automate, begin, begin + 1);
    const auto changed = difference(oldSound, automate, begin + 1800, end);
    const auto recovered = difference(oldSound, automate, end + 3000, 24576);
    require(unchanged == 0.f && transition < .0001f && changed > .009f && recovered < 2.e-6f,
            "automation stepped abruptly or failed to restore the legacy response (" +
                String(unchanged, 9) + ", " + String(transition, 9) + ", " + String(changed, 9) + ", " +
                String(recovered, 9) + " FS)");

    set(synth, ids[0], 81.f);
    set(synth, ids[1], 67.f);
    const auto saved = render(synth, soft);
    MemoryBlock bytes;
    synth.getStateInformation(bytes);
    VectorSynth restored;
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(difference(saved, render(restored, soft)) == 0.f, "velocity setting did not recall sample-exactly");
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize())));
    for (const auto* id : ids) legacy.removeChild(legacy.getChildWithProperty("id", id), nullptr);
    MemoryBlock oldState;
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), oldState);
    restored.setStateInformation(oldState.getData(), int(oldState.getSize()));
    require(difference(oldSound, render(restored, soft)) == 0.f, "0.52 state retained new velocity sensitivity");
}
} // namespace studio::vectorFilterEnvelopeVelocityChecks
