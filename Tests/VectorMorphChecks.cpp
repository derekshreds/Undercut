#include "../Plugins/VectorSynth.h"
#include "../Source/Engine/PresetInterchange.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void expect(bool ok, const String &reason)
{
    if (!ok)
        throw std::runtime_error(("Vector timbre morph: " + reason).toStdString());
}
void change(VectorSynth &p, const String &id, float physical)
{
    auto *value = p.state.getParameter(id);
    expect(value != nullptr, id);
    value->setValueNotifyingHost(value->convertTo0to1(physical));
}
AudioBuffer<float> chord(VectorSynth &p)
{
    p.setRateAndBufferSizeDetails(48000, 128);
    p.prepareToPlay(48000, 128);
    AudioBuffer<float> print(2, 24576), work(2, 128);
    for (int at = 0; at < print.getNumSamples(); at += 128)
    {
        MidiBuffer m;
        if (at == 0)
            for (int note : {50, 57, 62, 66})
                m.addEvent(MidiMessage::noteOn(1, note, uint8(91)), 0);
        if (at == 16384)
            m.addEvent(MidiMessage::allNotesOff(1), 32);
        p.processBlock(work, m);
        for (int c = 0; c < 2; ++c)
            print.copyFrom(c, at, work, c, 0, 128);
    }
    return print;
}
double diff(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    double peak = 0.;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            peak = std::max(peak, std::abs(double(a.getSample(c, i)) - b.getSample(c, i)));
    return peak;
}
} // namespace
void checkVectorMorph()
{
    VectorSynth p;
    expect(p.getParameters().size() >= 196 && p.getNumPrograms() >= 41, "factory count");
    for (int i = 0; i < 3; ++i)
        expect(p.getParameters()[102 + i] ==
                   p.state.getParameter(StringArray{"morphX", "morphY", "morphMix"}[i]),
               "stable parameter append");
    p.setCurrentProgram(0);
    for (int i = 0; i < 4; ++i)
        expect(!p.hasMorphCorner(i), "empty legacy bank");
    for (int i = 0; i < 4; ++i)
    {
        change(p, "cutoff", std::array<float, 4>{1000, 4000, 250, 1000}[size_t(i)]);
        change(p, "layerALevel", 20.f * (i + 1));
        p.captureMorphCorner(i);
        p.nameMorphCorner(i, String("Position ") + String(i + 1));
    }
    change(p, "morphX", 50);
    change(p, "morphY", 50);
    change(p, "morphMix", 100);
    expect(std::abs(p.morphedValue("cutoff") - 1000) < .15f &&
               std::abs(p.morphedValue("layerALevel") - 50) < .001f,
           "bilinear log/linear center");
    change(p, "morphMix", 50);
    expect(std::abs(p.morphedValue("layerALevel") - 65) < .001f, "blend with current controls");
    p.clearMorphCorner(3);
    change(p, "layerALevel", 96);
    change(p, "morphMix", 100);
    expect(std::abs(p.morphedValue("layerALevel") - 54) < .001f, "unassigned corner must follow base knobs");
    change(p, "morphX", 0);
    change(p, "morphY", 0);
    auto corner = chord(p);
    expect(p.recallMorphCorner(0), "load capture");
    change(p, "morphMix", 0);
    auto explicitPatch = chord(p);
    expect(diff(corner, explicitPatch) < .00001, "captured corner versus knob settings");
    p.setCurrentProgram(23);
    change(p, "morphX", 72.5);
    change(p, "morphY", 18.25);
    MemoryBlock saved;
    p.getStateInformation(saved);
    auto active = chord(p);
    VectorSynth next;
    next.setStateInformation(saved.getData(), int(saved.getSize()));
    expect(next.morphCornerName(2) == "Halo" && next.hasMorphCorner(3) && diff(active, chord(next)) < 1e-7,
           "complete patch recall");
    MemoryBlock exchange;
    expect(presets::capture(p, "vector", exchange).wasOk(), "standard VST preset capture");
    next.setCurrentProgram(0);
    expect(presets::apply(next, "vector", exchange).wasOk() && diff(active, chord(next)) < 1e-7,
           "VST preset exchange");
    // A damaged corner must fail before the host reports a successful preset change.
    auto damaged = exchange;
    const char cornerTag[] = "morphCorner1=\"";
    auto *bytes = static_cast<char *>(damaged.getData());
    auto *end = bytes + damaged.getSize();
    auto *tag = std::search(bytes, end, std::begin(cornerTag), std::end(cornerTag) - 1);
    expect(tag != end && end - tag > int(sizeof(cornerTag)) + 4, "corner payload in standard preset");
    tag[sizeof(cornerTag) - 1] = '!';
    expect(presets::apply(next, "vector", damaged).failed() && diff(active, chord(next)) < 1e-7,
           "damaged corner changed current sound");
    change(next, "morphX", 0);
    change(next, "morphY", 100);
    expect(diff(active, chord(next)) > .03, "corners are inaudibly similar");
    auto old = AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize()));
    for (int i = 0; i < 4; ++i)
    {
        old->removeAttribute("morphCorner" + String(i + 1));
        old->removeAttribute("morphLabel" + String(i + 1));
    }
    for (int i = old->getNumChildElements() - 1; i >= 0; --i)
        if (old->getChildElement(i)->getStringAttribute("id").startsWith("morph"))
            old->removeChildElement(old->getChildElement(i), true);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*old, legacy);
    next.setStateInformation(legacy.getData(), int(legacy.getSize()));
    expect(!next.hasMorphCorner(0) && next.state.getRawParameterValue("morphMix")->load() == 0,
           "old state retained a previous morph");

    p.nameMorphCorner(2, String::fromUTF8("Éclat"));
    const auto patchA = chord(p);
    p.setMacroName(0, "  Saw lift  ");
    p.setMacroName(1, String::fromUTF8("F♯ shade & <edge>"));
    p.setMacroName(2, "Macro 3");
    p.setMacroName(3, "Cutoff\nShade\tafter the long phrase now ends");
    const auto namesA = p.macroNames();
    expect(namesA[0] == "Saw lift" && namesA[1] == String::fromUTF8("F♯ shade & <edge>") &&
               namesA[2].isEmpty() && namesA[3] == "Cutoff Shade after the long" &&
               p.programIsEdited() && diff(patchA, chord(p)) == 0.,
           "names changed audio or failed to normalize display text");
    p.selectComparisonSlot(1);
    expect(p.activeComparisonSlot() == 1 && p.macroNames() == namesA && diff(patchA, chord(p)) == 0.,
           "first B switch changed the sound or lost its copied names");
    int stack = -1;
    for (int i = 0; i < p.getNumPrograms(); ++i)
        if (p.getProgramName(i) == "Stack / Aurora Ceiling")
            stack = i;
    expect(stack >= 0, "A/B needs a distinct Stack patch");
    p.setCurrentProgram(stack);
    expect(p.macroNames() == VectorSynth::MacroNames{} && !p.programIsEdited(),
           "a factory program inherited custom text from the comparison");
    p.setMacroName(0, "Wide edge");
    expect(p.programIsEdited(), "changing only a Macro label did not mark a patch edited");
    const auto namesB = p.macroNames();
    change(p, "stackDetune", 27.2f);
    change(p, "route1Depth", 18.5f);
    const auto patchB = chord(p);
    expect(diff(patchA, patchB) > .03, "A/B fixture sounds too similar");
    p.selectComparisonSlot(0);
    expect(p.morphCornerName(2) == String::fromUTF8("Éclat") && p.getCurrentProgram() == 23 && p.macroNames() == namesA &&
               diff(patchA, chord(p)) < 1.e-7,
           "A/B lost A after loading a different factory patch in B");
    p.selectComparisonSlot(1);
    expect(p.getCurrentProgram() == stack && p.macroNames() == namesB && diff(patchB, chord(p)) < 1.e-7,
           "A/B lost B's Stack, routing or names");

    MemoryBlock pairedPreset;
    expect(presets::capture(p, "vector", pairedPreset).wasOk() &&
               presets::apply(next, "vector", pairedPreset).wasOk() && next.activeComparisonSlot() == 1 &&
               next.macroNames() == namesB && diff(patchB, chord(next)) < 1.e-7,
           "VST preset did not restore the active comparison");
    next.selectComparisonSlot(0);
    expect(next.morphCornerName(2) == String::fromUTF8("Éclat") && next.macroNames() == namesA &&
               diff(patchA, chord(next)) < 1.e-7,
           "VST preset did not restore the other patch or its morph labels");
    next.copyComparisonToOtherSlot();
    expect(next.activeComparisonSlot() == 0 && diff(patchA, chord(next)) < 1.e-7, "copy changed the active sound");
    next.selectComparisonSlot(1);
    expect(next.macroNames() == namesA && diff(patchA, chord(next)) < 1.e-7, "copy did not replace the other patch");
    const auto beforeClear = chord(next);
    next.setMacroName(1, "  ");
    expect(next.macroNames()[1].isEmpty() && diff(beforeClear, chord(next)) == 0., "clearing a name changed audio");

    MemoryBlock pairedState;
    p.getStateInformation(pairedState);
    auto unnamed = AudioProcessor::getXmlFromBinary(pairedState.getData(), int(pairedState.getSize()));
    for (int i = 1; i <= 4; ++i)
    {
        unnamed->removeAttribute("macroLabel" + String(i));
        unnamed->removeAttribute("parkedMacroLabel" + String(i));
    }
    MemoryBlock oldComparison;
    AudioProcessor::copyXmlToBinary(*unnamed, oldComparison);
    next.setStateInformation(oldComparison.getData(), int(oldComparison.getSize()));
    expect(next.activeComparisonSlot() == 1 && next.macroNames() == VectorSynth::MacroNames{} &&
               diff(patchB, chord(next)) < 1.e-7, "an older comparison inherited labels or lost its sound");
    next.selectComparisonSlot(0);
    expect(next.macroNames() == VectorSynth::MacroNames{} && diff(patchA, chord(next)) < 1.e-7,
           "an older parked slot inherited labels or lost its sound");
    auto invalid = AudioProcessor::getXmlFromBinary(pairedState.getData(), int(pairedState.getSize()));
    invalid->setAttribute("patchComparison", "not valid base64");
    AudioProcessor::copyXmlToBinary(*invalid, pairedState);
    next.setStateInformation(pairedState.getData(), int(pairedState.getSize()));
    expect(next.activeComparisonSlot() == 0 && next.macroNames() == namesB && diff(patchB, chord(next)) < 1.e-7,
           "damaged alternate patch changed the active sound");
    next.selectComparisonSlot(1);
    expect(next.macroNames() == namesB && diff(patchB, chord(next)) < 1.e-7,
           "bad optional state left a stale comparison or its labels queued");
    next.setStateInformation(legacy.getData(), int(legacy.getSize()));
    expect(next.activeComparisonSlot() == 0 && next.macroNames() == VectorSynth::MacroNames{},
           "old preset retained a previously active comparison or its labels");
}
} // namespace studio
