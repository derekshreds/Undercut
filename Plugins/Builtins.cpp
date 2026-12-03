#include "Beacon.h"
#include "DiscreteSwitch.h"
#include "Processor.h"

namespace studio::devices
{
const char *nameFor(Kind kind)
{
    switch (kind)
    {
    case Kind::synth:
        return "Ember Synth";
    case Kind::pad:
        return "Drift Pad";
    case Kind::eq:
        return "Contour EQ";
    case Kind::compressor:
        return "Press Compressor";
    case Kind::limiter:
        return "Beacon Limiter";
    }
    return "";
}

const std::vector<Parameter> &parametersFor(Kind kind)
{
    static const std::vector<Parameter> synth{{"tone", "Cutoff", " Hz", 60, 18000, 3100, 1, 1500},
                                              {"blend", "Saw / square", " %", 0, 100, 20, 0.1f, 0},
                                              {"detune", "Detune", " ct", 0, 35, 5, 0.1f, 0},
                                              {"attack", "Attack", " ms", 1, 3000, 8, 1, 150},
                                              {"release", "Release", " ms", 10, 5000, 260, 1, 350},
                                              {"level", "Output", " dB", -48, 0, -13, 0.1f, 0},
                                              {"bandlimit", "Band-limited", "", 0, 1, 1, 1, 0}};
    static const std::vector<Parameter> pad{{"tone", "Cutoff", " Hz", 60, 16000, 1800, 1, 1200},
                                            {"blend", "Harmonics", " %", 0, 100, 42, 0.1f, 0},
                                            {"detune", "Spread", " ct", 0, 40, 13, 0.1f, 0},
                                            {"attack", "Attack", " ms", 3, 6000, 580, 1, 500},
                                            {"release", "Release", " ms", 20, 8000, 1850, 1, 900},
                                            {"level", "Output", " dB", -48, 0, -13, 0.1f, 0},
                                            {"bandlimit", "Band-limited", "", 0, 1, 1, 1, 0}};
    static const std::vector<Parameter> eq{{"bass", "Low shelf", " dB", -18, 18, 0, 0.1f, 0},
                                           {"bassHz", "Low frequency", " Hz", 30, 500, 140, 1, 140},
                                           {"mid", "Mid bell", " dB", -18, 18, 0, 0.1f, 0},
                                           {"midHz", "Mid frequency", " Hz", 120, 9000, 1500, 1, 1200},
                                           {"q", "Mid Q", "", 0.25f, 8, 1, 0.01f, 1},
                                           {"air", "High shelf", " dB", -18, 18, 0, 0.1f, 0},
                                           {"airHz", "High frequency", " Hz", 1500, 18000, 8500, 1, 6500},
                                           {"trim", "Output", " dB", -18, 12, 0, 0.1f, 0}};
    static const std::vector<Parameter> compressor{{"threshold", "Threshold", " dB", -60, 0, -18, 0.1f, 0},
                                                   {"ratio", "Ratio", " : 1", 1, 20, 4, 0.1f, 4},
                                                   {"attack", "Attack", " ms", 0.1f, 200, 12, 0.1f, 20},
                                                   {"release", "Release", " ms", 10, 1800, 160, 1, 200},
                                                   {"makeup", "Makeup", " dB", -12, 24, 0, 0.1f, 0},
                                                   {"mix", "Mix", " %", 0, 100, 100, 0.1f, 0},
                                                   {"keyHP", "Key high-pass", " Hz", 0, 500, 0, 1, 80},
                                                   {"knee", "Knee", " dB", 0, 18, 6, .1f, 0},
                                                   {"detectorMode", "Detector", "", 0, 1, 0, 1, 0},
                                                   {"stereoLink", "Stereo link", " %", 0, 100, 100, .1f, 0},
                                                   {"keyLP", "Key low-pass", " Hz", 0, 20000, 0, 1, 2100},
                                                   {"linkedDetector", "Linked detector", "", 0, 3, 0, 1, 0},
                                                   {"maxReduction", "Max reduction", " dB", 0, 36, 0, .1f, 8}};
    static const std::vector<Parameter> limiter{{"drive", "Input gain", " dB", -12, 24, 0, 0.1f, 0},
                                                {"ceiling", "Ceiling", " dB", -18, 0, -1, 0.1f, 0},
                                                {"release", "Release", " ms", 10, 1200, 150, 1, 160},
                                                {"truePeak", "True peak", "", 0, 1, 0, 1, 0},
                                                {"hold", "Hold", " ms", 0, 120, 12, 0.1f, 20},
                                                {"margin", "Safety margin", " dB", 0, 1, 0.15f, 0.01f, 0},
                                                {"releaseMode", "Release mode", "", 0, 1, 0, 1, 0},
                                                {"sustainRecovery", "Sustain recovery", " x", 1.1f, 4.5f, 2.6f, .1f, 0},
                                                {"transientRecovery", "Transient recovery", " x", .15f, .95f, .35f, .01f, 0},
                                                {"bassRecovery", "Bass recovery", " %", 0, 100, 0, 1, 0},
                                                {"releaseSync", "Release sync", "", 0, float(beaconReleaseDivisions.size() - 1), 0, 1, 0}};
    switch (kind)
    {
    case Kind::synth:
        return synth;
    case Kind::pad:
        return pad;
    case Kind::eq:
        return eq;
    case Kind::compressor:
        return compressor;
    case Kind::limiter:
        return limiter;
    }
    return synth;
}

static juce::AudioProcessorValueTreeState::ParameterLayout layoutFor(Kind kind)
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    for (const auto &p : parametersFor(kind))
    {
        if (juce::String(p.id) == "bandlimit")
        {
            layout.add(std::make_unique<DiscreteSwitch>(juce::ParameterID{p.id, 1}, p.name, p.initial >= .5f));
            continue;
        }
        if (kind == Kind::compressor && juce::String(p.id) == "detectorMode")
        {
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{p.id, 2}, p.name, juce::StringArray{"Peak", "RMS"}, 0));
            continue;
        }
        if (kind == Kind::compressor && juce::String(p.id) == "linkedDetector")
        {
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{p.id, 5}, p.name, juce::StringArray{"L/R max", "L/R power", "Mid", "Side"}, 0));
            continue;
        }
        if (kind == Kind::limiter && juce::String(p.id) == "releaseMode")
        {
            layout.add(std::make_unique<juce::AudioParameterChoice>(
                juce::ParameterID{p.id, 2}, p.name, juce::StringArray{"Fixed", "Adaptive"}, 0));
            continue;
        }
        if (kind == Kind::limiter && juce::String(p.id) == "releaseSync")
        {
            juce::StringArray choices;
            for (const auto& division : beaconReleaseDivisions) choices.add(division.name);
            layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{p.id, 6}, p.name, choices, 0));
            continue;
        }
        juce::NormalisableRange<float> range(p.minimum, p.maximum, p.step);
        if (p.centre > p.minimum && p.centre < p.maximum && p.centre != 0)
            range.setSkewForCentre(p.centre);
        auto attributes = juce::AudioParameterFloatAttributes().withLabel(juce::String(p.unit).trim());
        const auto id = juce::String(p.id);
        const bool keyLowPass = kind == Kind::compressor && id == "keyLP";
        const bool maxReduction = kind == Kind::compressor && id == "maxReduction";
        if (keyLowPass)
            attributes = attributes.withStringFromValueFunction([](float hz, int) {
                return hz == 0.f ? juce::String("Off") : juce::String(juce::roundToInt(hz)) + " Hz";
            }).withValueFromStringFunction([](const juce::String& text) {
                return text.getFloatValue() * (text.containsIgnoreCase("kHz") ? 1000.f : 1.f);
            });
        if (maxReduction)
            attributes = attributes.withStringFromValueFunction([](float db, int) {
                return db == 0.f ? juce::String("Off") : juce::String(db, 1) + " dB";
            }).withValueFromStringFunction([](const juce::String& text) { return text.getFloatValue(); });
        const bool newerFloat = (kind == Kind::compressor && id == "stereoLink") ||
                                (kind == Kind::limiter && id == "sustainRecovery");
        const bool transientRecovery = kind == Kind::limiter && id == "transientRecovery";
        const bool bassRecovery = kind == Kind::limiter && id == "bassRecovery";
        if (bassRecovery)
            attributes = attributes.withStringFromValueFunction([](float percent, int) {
                return percent == 0.f ? juce::String("Off") : juce::String(juce::roundToInt(percent)) + " %";
            });
        const int hint = maxReduction ? 6 : bassRecovery ? 5 : keyLowPass || transientRecovery ? 4 : newerFloat ? 3 : 1;
        layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{p.id, hint}, p.name, range,
                                                               p.initial, attributes));
    }
    return layout;
}

Processor::Processor(Kind k)
    : AudioProcessor(
          [k]
          {
              BusesProperties buses;
              if (k != Kind::synth && k != Kind::pad)
                  buses = buses.withInput("Input", juce::AudioChannelSet::stereo(), true);
              if (k == Kind::compressor)
                  buses = buses.withInput("Sidechain", juce::AudioChannelSet::stereo(), false);
              return buses.withOutput("Output", juce::AudioChannelSet::stereo(), true);
          }()),
      kind(k),
      state(*this, nullptr, juce::Identifier(juce::String(nameFor(k)).removeCharacters(" ")), layoutFor(k))
{
    size_t index = 0;
    for (const auto &p : parametersFor(kind))
        raw[index++] = state.getRawParameterValue(p.id);
}

bool Processor::isBusesLayoutSupported(const BusesLayout &layout) const
{
    const auto output = layout.getMainOutputChannelSet();
    if (kind == Kind::compressor && layout.inputBuses.size() > 1)
    {
        const auto &key = layout.inputBuses.getReference(1);
        if (!key.isDisabled() && key != juce::AudioChannelSet::mono() && key != juce::AudioChannelSet::stereo())
            return false;
    }
    return (output == juce::AudioChannelSet::mono() || output == juce::AudioChannelSet::stereo()) &&
           (isInstrument() || layout.getMainInputChannelSet() == output);
}

int Processor::getNumPrograms()
{
    return kind == Kind::eq || kind == Kind::compressor ? 5 : 1;
}
const juce::String Processor::getProgramName(int i)
{
    if (!juce::isPositiveAndBelow(i, getNumPrograms()))
        return {};
    static const char *eq[]{"Flat", "Vocal presence", "Low-end cleanup", "Guitar focus", "Air shelf"};
    static const char *comp[]{"Studio compression", "Vocal leveling", "Drum transient punch", "Bass duck",
                              "Parallel bus"};
    if (kind == Kind::eq)
        return eq[i];
    if (kind == Kind::compressor)
        return comp[i];
    return "Default";
}
void Processor::setCurrentProgram(int i)
{
    if (!juce::isPositiveAndBelow(i, getNumPrograms()))
        return;
    for (auto *p : getParameters())
        p->setValueNotifyingHost(p->getDefaultValue());
    auto set = [&](const char *id, float value)
    {
        auto *p = state.getParameter(id);
        p->setValueNotifyingHost(p->convertTo0to1(value));
    };
    if (kind == Kind::eq)
    {
        if (i == 1)
        {
            set("bass", -2);
            set("bassHz", 200);
            set("midHz", 2800);
            set("mid", 2);
            set("q", .8f);
        }
        if (i == 2)
        {
            set("bass", -6);
            set("bassHz", 85);
            set("mid", -2);
            set("midHz", 240);
        }
        if (i == 3)
        {
            set("bass", -4);
            set("bassHz", 100);
            set("midHz", 1600);
            set("mid", 2.5f);
            set("air", -1.5f);
        }
        if (i == 4)
        {
            set("air", 2.5f);
            set("airHz", 9500);
        }
    }
    else if (kind == Kind::compressor)
    {
        if (i == 1)
        {
            set("ratio", 3);
            set("threshold", -22);
            set("attack", 8);
            set("release", 110);
            set("keyHP", 90);
            set("knee", 9);
        }
        if (i == 2)
        {
            set("ratio", 4);
            set("threshold", -20);
            set("attack", 32);
            set("release", 85);
            set("keyHP", 55);
        }
        if (i == 3)
        {
            set("ratio", 10);
            set("threshold", -23);
            set("attack", 1);
            set("release", 135);
            set("knee", 3);
        }
        if (i == 4)
        {
            set("ratio", 8);
            set("threshold", -30);
            set("attack", 10);
            set("release", 95);
            set("makeup", 7);
            set("mix", 38);
        }
    }
    factoryProgram.store(i);
}

void Processor::getStateInformation(juce::MemoryBlock &destination)
{
    auto tree = state.copyState();
    tree.setProperty("factoryProgram", getCurrentProgram(), nullptr);
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, destination);
}

void Processor::setStateInformation(const void *data, int size)
{
    if (auto xml = getXmlFromBinary(data, size))
        if (xml->hasTagName(state.state.getType().toString()))
        {
            auto tree = juce::ValueTree::fromXml(*xml);
            // APVTS retains its last live value for missing entries: install the original-compatible defaults.
            for (const auto &spec : parametersFor(kind))
                if (!tree.getChildWithProperty("id", spec.id).isValid())
                {
                    juce::ValueTree child("PARAM");
                    child.setProperty("id", spec.id, nullptr);
                    child.setProperty("value", spec.initial, nullptr);
                    tree.appendChild(child, nullptr);
                }
            factoryProgram.store(
                juce::jlimit(0, getNumPrograms() - 1, (int)tree.getProperty("factoryProgram", 0)));
            state.replaceState(tree);
        }
}

void Processor::meter(const juce::AudioBuffer<float> &buffer) noexcept
{
    auto peak = buffer.getNumChannels() > 0 && buffer.getNumSamples() > 0
                    ? buffer.getMagnitude(0, buffer.getNumSamples())
                    : 0.0f;
    outputPeak.store(peak, std::memory_order_relaxed);
}
} // namespace studio::devices
