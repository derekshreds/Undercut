#include "../Plugins/Builtins.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr double fs = 48000.;
void expect(bool ok, const String &detail)
{
    if (!ok)
        throw std::runtime_error(("Instrument performance: " + detail).toStdString());
}
void set(AudioProcessor &p, const String &id, float physical)
{
    for (auto *v : p.getParameters())
        if (auto *r = dynamic_cast<RangedAudioParameter *>(v); r && r->getParameterID() == id)
        {
            r->setValueNotifyingHost(r->convertTo0to1(physical));
            return;
        }
    throw std::runtime_error(("Missing instrument parameter " + id).toStdString());
}
AudioBuffer<float> render(AudioProcessor &p, const MidiBuffer &events, int samples)
{
    p.prepareToPlay(fs, 127);
    AudioBuffer<float> output(2, samples);
    MidiBuffer midi;
    for (int i = 0; i < samples; i += 127)
    {
        int n = std::min(127, samples - i);
        midi.clear();
        midi.addEvents(events, i, n, -i);
        AudioBuffer<float> block(output.getArrayOfWritePointers(), 2, i, n);
        p.processBlock(block, midi);
    }
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < samples; ++i)
            if (!std::isfinite(output.getSample(c, i)))
                expect(false, "nonfinite output");
    return output;
}
float difference(const AudioBuffer<float> &a, const AudioBuffer<float> &b, int from, int count)
{
    float result = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = from; i < from + count; ++i)
            result = std::max(result, std::abs(a.getSample(c, i) - b.getSample(c, i)));
    return result;
}
double amplitude(const AudioBuffer<float> &a, int first, int n, double frequency)
{
    double re = 0, im = 0;
    for (int i = 0; i < n; ++i)
    {
        double angle = MathConstants<double>::twoPi * i / n;
        const auto x = a.getSample(0, i + first) * (.5 - .5 * std::cos(angle));
        angle = MathConstants<double>::twoPi * i * frequency / fs;
        re += x * std::cos(angle);
        im += x * std::sin(angle);
    }
    return std::hypot(re, im) / n;
}
void check(const String &id)
{
    auto device = createBuiltin(id);
    expect(device != nullptr, "missing " + id);
    auto &p = *device;
    expect(p.getNumPrograms() == 6 && p.getParameters().size() == 7,
           "bank or existing parameter contract changed");
    auto *quality = p.getParameters()[6];
    expect(quality->isBoolean() && quality->getValue() == 1.f && p.getCurrentProgram() == 2,
           "new instance did not start on the recommended band-limited patch");
    p.setCurrentProgram(0);
    expect(quality->getValue() == 0.f, "Original no longer selects the legacy waveform");
    StringArray names;
    std::vector<float> signatures;
    MidiBuffer notes;
    notes.addEvent(MidiMessage::noteOn(1, 64, .85f), 9);
    notes.addEvent(MidiMessage::noteOn(1, 71, .69f), 8000);
    for (int i = 0; i < p.getNumPrograms(); ++i)
    {
        p.setCurrentProgram(i);
        auto name = p.getProgramName(i);
        expect(name.isNotEmpty() && !names.contains(name), "duplicate program");
        names.add(name);
        auto a = render(p, notes, 20000);
        auto fingerprint = a.getRMSLevel(0, 2048, 5120) + a.getRMSLevel(1, 16384, 3072);
        expect(fingerprint > .001f, "silent preset " + name);
        for (auto f : signatures)
            expect(std::abs(f - fingerprint) > .0001f, "duplicate sounding presets");
        signatures.push_back(fingerprint);
    }
    p.setCurrentProgram(3);
    set(p, "tone", 2132);
    MemoryBlock bytes;
    p.getStateInformation(bytes);
    auto restored = createBuiltin(id);
    restored->setStateInformation(bytes.getData(), (int)bytes.getSize());
    expect(restored->getCurrentProgram() == 3, "lost selected factory program");
    for (int i = 0; i < p.getParameters().size(); ++i)
        expect(std::abs(p.getParameters()[i]->getValue() - restored->getParameters()[i]->getValue()) < 1.e-5f,
               "lost edited preset value");
    auto xml = AudioProcessor::getXmlFromBinary(bytes.getData(), (int)bytes.getSize());
    xml->removeAttribute("factoryProgram");
    for (auto *child : xml->getChildIterator())
        if (child->getStringAttribute("id") == "bandlimit")
        {
            xml->removeChildElement(child, true);
            break;
        }
    AudioProcessor::copyXmlToBinary(*xml, bytes);
    restored->setStateInformation(bytes.getData(), (int)bytes.getSize());
    expect(restored->getCurrentProgram() == 0 && restored->getParameters()[6]->getValue() == 0.f &&
               std::abs(restored->getParameters()[0]->getValue() - p.getParameters()[0]->getValue()) < 1.e-5f,
           "legacy patch did not restore neutral program and its original controls");
    p.setCurrentProgram(0);
    set(p, "attack", 7);
    set(p, "release", 40);
    set(p, "detune", 0);
    set(p, "tone", 560);
    set(p, "blend", 24);
    MidiBuffer base;
    base.addEvent(MidiMessage::noteOn(1, 69, .8f), 0);
    auto dry = render(p, base, 16000);
    for (auto change : {MidiMessage::controllerEvent(1, 1, 127), MidiMessage::channelPressureChange(1, 127),
                        MidiMessage::aftertouchChange(1, 69, 127)})
    {
        MidiBuffer mod = base;
        mod.addEvent(change, 2103);
        auto wet = render(p, mod, 16000);
        expect(difference(dry, wet, 0, 2103) == 0, "expression applied before MIDI sample offset");
        expect(difference(dry, wet, 4000, 10000) > .004f, "expression did not modulate " + id);
    }
    MidiBuffer unrelated = base;
    unrelated.addEvent(MidiMessage::aftertouchChange(1, 70, 127), 100);
    unrelated.addEvent(MidiMessage::channelPressureChange(2, 127), 300);
    unrelated.addEvent(MidiMessage::controllerEvent(2, 1, 127), 301);
    expect(difference(dry, render(p, unrelated, 16000), 0, 16000) == 0,
           "pressure or modulation bled across note/channel");
    set(p, "tone", 12000);
    MidiBuffer performance = base;
    performance.addEvent(MidiMessage::pitchWheel(1, 16383), 4103);
    performance.addEvent(MidiMessage::controllerEvent(1, 64, 127), 7990);
    performance.addEvent(MidiMessage::noteOff(1, 69), 8000);
    performance.addEvent(MidiMessage::controllerEvent(1, 64, 0), 15007);
    auto expression = render(p, performance, 24000);
    expect(amplitude(expression, 9000, 5000, 493.875) > 5. * amplitude(expression, 9000, 5000, 440),
           "bent pedal-held note did not reach two semitones");
    expect(expression.getRMSLevel(0, 12000, 2000) > .01f && expression.getMagnitude(20000, 4000) < .00001f,
           "sustain/release failed");
    MidiBuffer crowded;
    for (int i = 0; i < 24; ++i)
        crowded.addEvent(MidiMessage::noteOn(1, 45 + i, .6f), 0);
    auto before = render(p, crowded, 6000);
    crowded.addEvent(MidiMessage::noteOn(1, 81, .95f), 3107);
    auto stolen = render(p, crowded, 6000);
    expect(difference(before, stolen, 0, 3107) == 0 && difference(before, stolen, 3107, 1) < .04f &&
               difference(before, stolen, 4000, 2000) > .01f,
           "voice stealing introduced a hard edge or dropped the new note");
    // A seventh harmonic above Nyquist folds into 18.7 kHz at C8. The optional finite-harmonic
    // generator must suppress this component while retaining the intended fundamental.
    p.setCurrentProgram(0);
    set(p, "tone", id == "pad" ? 16000.f : 18000.f);
    set(p, "blend", 100);
    set(p, "detune", 0);
    set(p, "attack", 4);
    MidiBuffer high;
    high.addEvent(MidiMessage::noteOn(1, 108, 1.f), 0);
    auto legacyHigh = render(p, high, 16000);
    set(p, "bandlimit", 1);
    auto cleanHigh = render(p, high, 16000);
    double f0 = MidiMessage::getMidiNoteInHertz(108), fold = std::abs(fs - 7 * f0);
    const auto oldAlias = amplitude(legacyHigh, 3000, 10000, fold) / amplitude(legacyHigh, 3000, 10000, f0);
    const auto newAlias = amplitude(cleanHigh, 3000, 10000, fold) / amplitude(cleanHigh, 3000, 10000, f0);
    expect(oldAlias > .002 && newAlias < .00015, "high-register folded saw/pulse partial was not suppressed");
    // Measure the sample added by a sudden parameter move relative to an otherwise identical held note.
    for (auto pair : {std::pair<const char *, float>{"level", -48.f}, {"tone", 60.f}})
    {
        const bool level = String(pair.first) == "level";
        float maxJump = 0;
        for (int phase = 0; phase < 3; ++phase)
        {
            auto valueAtStep = [&](bool change)
            {
                p.setCurrentProgram(0);
                set(p, "tone", 12000);
                set(p, "attack", 4);
                set(p, pair.first, pair.second);
                p.prepareToPlay(fs, 127);
                AudioBuffer<float> b(2, 127);
                MidiBuffer m;
                m.addEvent(MidiMessage::noteOn(1, 69, .9f), 0);
                for (int j = 0; j < 100 + phase; ++j)
                    p.processBlock(b, m);
                if (change)
                    set(p, pair.first, level ? 0.f : 12000.f);
                p.processBlock(b, m);
                return b.getSample(0, 0);
            };
            maxJump = std::max(maxJump, std::abs(valueAtStep(true) - valueAtStep(false)));
        }
        expect(maxJump < .005f, "instantaneous parameter discontinuity in " + String(pair.first));
    }
}
} // namespace
void checkInstrumentPerformance()
{
    check("synth");
    check("pad");
}
} // namespace studio
