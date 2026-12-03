#pragma once

#include "VectorFilterDecayVelocityChecks.h"

namespace studio::vectorSawSpacingChecks
{
using namespace juce;
using vectorFilterDecayVelocityChecks::Hit;
using vectorFilterDecayVelocityChecks::print;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;

constexpr std::array<const char*, 2> spacingIds{"layerASawSpacing", "layerBSawSpacing"};
constexpr std::array<const char*, 2> envelopeIds{"layerASawContour", "layerBSawContour"};
constexpr double onset = .04;

inline void require(bool condition, const String& message)
{
    if (!condition) throw std::runtime_error(("Vector saw spacing: " + message).toStdString());
}

inline void patch(VectorSynth& synth, Path path)
{
    vectorFilterSlopeChecks::patch(synth, path, 310.f, 0);
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*, float>>{
        {"oscAShape", 0.f}, {"oscCShape", 0.f}, {"oscAUnison", 1.f}, {"oscCUnison", 1.f},
        {"layerAFilterBypass", 1.f}, {"layerBFilterBypass", 1.f},
        {"filterAttack", 112.f}, {"layerBFilterAttack", 112.f},
        {"filterDecay", 280.f}, {"layerBFilterDecay", 280.f},
        {"filterSustain", 0.f}, {"layerBFilterSustain", 0.f},
        {"stackMix", 100.f}, {"stackPhase", 0.f}, {"stackWidth", 0.f}, {"stackDetune", 0.f},
        {"stackPM", 0.f}, {"stackSub", 62.f}, {"stackDrive", 0.f}, {"output", -9.f}})
        set(synth, id, value);
}

inline std::array<Hit, 4> held(int note = 33)
{
    return {{{onset, MidiMessage::noteOn(1, note, uint8(108))}, {.89, MidiMessage::noteOff(1, note)},
             {1.12, MidiMessage::noteOn(1, note, uint8(93))}, {1.23, MidiMessage::noteOff(1, note)}}};
}

inline double partial(const AudioBuffer<float>& audio, double rate, double start, double seconds, double frequency)
{
    const int first = roundToInt(start * rate), count = roundToInt(seconds * rate);
    constexpr auto tau = MathConstants<double>::twoPi;
    const auto step = std::polar(1., tau * frequency / rate);
    std::complex<double> phase{1., 0.}, projection{};
    for (int i = 0; i < count; ++i)
    {
        const auto mid = .5 * (audio.getSample(0, first + i) + audio.getSample(1, first + i));
        projection += (.5 - .5 * std::cos(tau * i / count)) * mid * phase;
        phase *= step;
    }
    return std::abs(projection) * 4. / count;
}

inline double shift(const AudioBuffer<float>& before, const AudioBuffer<float>& after, double rate,
                    double start, double duration, double frequency)
{
    return 20. * std::log10(std::max(1.e-12, partial(after, rate, start, duration, frequency)) /
                           std::max(1.e-12, partial(before, rate, start, duration, frequency)));
}

inline void check()
{
    VectorSynth synth;
    for (size_t family = 0; family < 2; ++family)
        for (size_t layer = 0; layer < 2; ++layer)
        {
            const auto id = (family == 0 ? spacingIds : envelopeIds)[layer];
            const auto* parameter = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(id));
            require(parameter && parameter->getLabel() == "deg" && parameter->isAutomatable() &&
                        parameter->getParameterIndex() == 231 + 2 * int(layer) + int(family) &&
                        parameter->getVersionHint() == 34 &&
                        parameter->convertFrom0to1(synth.getParameters()[parameter->getParameterIndex()]->getDefaultValue()) == 0.f &&
                        parameter->convertFrom0to1(0.f) == (family == 0 ? 0.f : -180.f) &&
                        parameter->convertFrom0to1(1.f) == 180.f,
                    "invalid appended host parameter " + String(id));
        }

    const auto score = held();
    for (const double rate : {44100., 48000., 96000.})
        for (const auto path : {Path::classicA, Path::layerB, Path::stackA})
        {
            const size_t layer = path == Path::layerB ? 1 : 0;
            patch(synth, path);
            const auto base = print(synth, rate, 128, score);
            set(synth, spacingIds[1 - layer], 90.f);
            set(synth, envelopeIds[1 - layer], -40.f);
            require(difference(base, print(synth, rate, 128, score)) == 0.f, "the other layer changed the audible saw");
            set(synth, spacingIds[layer], 90.f);
            const auto split = print(synth, rate, 128, score);
            const auto second = shift(base, split, rate, .34, .4, 110.);
            const auto first = shift(base, split, rate, .34, .4, 55.);
            require(second < -24. && std::abs(first) < .022,
                    "90 degrees did not suppress the second harmonic with a stable first (" +
                    String(second, 3) + ", " + String(first, 3) + " dB)");
            if (path == Path::stackA)
            {
                const auto sub = shift(base, split, rate, .34, .4, 27.5);
                require(std::abs(sub) < .014, "Stack sub moved " + String(sub, 4) + " dB");
            }

            set(synth, spacingIds[layer], 0.f);
            set(synth, envelopeIds[layer], 95.f);
            const auto moving = print(synth, rate, 128, score);
            const auto atPeak = shift(base, moving, rate, .142, .058, 110.);
            const auto onTail = shift(base, moving, rate, .48, .31, 110.);
            require(atPeak < -8. && std::abs(onTail) < .1,
                    "envelope did not move through the held saw (" + String(atPeak, 3) + ", " +
                    String(onTail, 3) + " dB)");
            set(synth, spacingIds[layer], 90.f);
            set(synth, envelopeIds[layer], -96.f);
            const auto reverse = print(synth, rate, 128, score);
            require(std::abs(shift(base, reverse, rate, .142, .058, 110.)) < 1.f,
                    "negative envelope did not close the spacing");
        }

    constexpr double rate = 48000.;
    patch(synth, Path::classicA);
    set(synth, "oscAShape", 1.f);
    set(synth, "oscAPulseWidth", 33.f);
    const auto pulse = print(synth, rate, 128, score);
    set(synth, spacingIds[0], 90.f);
    require(difference(pulse, print(synth, rate, 128, score)) == 0.f, "unblended pulse was changed");
    set(synth, "oscASawBlend", 100.f);
    const auto blended = print(synth, rate, 128, score);
    set(synth, spacingIds[0], 0.f);
    require(shift(print(synth, rate, 128, score), blended, rate, .34, .4, 110.) < -24.,
            "the saw component at the end of a pulse blend did not shape");

    patch(synth, Path::stackA);
    set(synth, "stackHarmonyMix", 100.f);
    set(synth, "stackWingIntervals", 1.f);
    const auto base = print(synth, rate, 128, score);
    const auto automated = print(synth, rate, 128, score, [&] { set(synth, spacingIds[0], 90.f); });
    const auto frame = roundToInt((vectorFilterDecayVelocityChecks::firstStrike +
                                  vectorFilterDecayVelocityChecks::beat + .057) * rate);
    require(difference(base, automated, 0, frame) == 0.f &&
                shift(base, automated, rate, .64, .205, 110.) < -10.,
            "host automation did not shape a held Stack saw with tuned wings");

    set(synth, envelopeIds[0], -62.f);
    const auto tone = synth.captureLayerTone(false);
    require(tone && synth.pasteLayerTone(true, *tone) == VectorSynth::LayerTonePaste::pasted &&
                synth.state.getRawParameterValue(spacingIds[1])->load() == 90.f &&
                synth.state.getRawParameterValue(envelopeIds[1])->load() == -62.f,
            "layer tone copy omitted the two spacing controls");
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(print(synth, rate, 128, score), print(restored, rate, 128, score)) == 0.f,
            "spacing state did not recall exactly");

    auto xml = AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize()));
    require(xml != nullptr, "cannot decode authored spacing state");
    auto legacy = ValueTree::fromXml(*xml);
    for (const auto& ids : {spacingIds, envelopeIds})
        for (const auto* id : ids)
            legacy.removeChild(legacy.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), state);
    restored.setStateInformation(state.getData(), int(state.getSize()));
    for (const auto& ids : {spacingIds, envelopeIds})
        for (const auto* id : ids)
            require(restored.state.getRawParameterValue(id)->load() == 0.f, "old state retained " + String(id));
}
} // namespace studio::vectorSawSpacingChecks
