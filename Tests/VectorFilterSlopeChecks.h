#pragma once

#include "../Plugins/VectorSynth.h"
#include <juce_cryptography/juce_cryptography.h>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace studio::vectorFilterSlopeChecks
{
using namespace juce;

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector slope: " + message).toStdString());
}

inline void set(VectorSynth& synth, const char* id, float value)
{
    auto* param = synth.state.getParameter(id);
    require(param != nullptr, "missing parameter " + String(id));
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

enum class Path { classicA, layerB, stackA };

inline void patch(VectorSynth& synth, Path path, float cutoff, int mode)
{
    synth.setCurrentProgram(0);
    const bool second = path == Path::layerB;
    const bool stack = path == Path::stackA;
    using Setting = std::pair<const char*, float>;
    for (const auto& [id, value] : {Setting{"oscAShape", 3.f}, {"oscCShape", 3.f}, {"oscALevel", 72.f},
            {"oscCLevel", 72.f}, {"oscBLevel", 0.f}, {"oscDLevel", 0.f}, {"oscAUnison", 1.f},
            {"oscCUnison", 1.f}, {"oscATune", 0.f}, {"oscCTune", 0.f}, {"oscAExtra", 0.f},
            {"layerALevel", second ? 0.f : 100.f}, {"layerBLevel", second ? 100.f : 0.f},
            {"voiceModel", stack ? 1.f : 0.f}, {"stackMix", 100.f}, {"stackDetune", 0.f}, {"stackWidth", 0.f},
            {"stackSub", 0.f}, {"stackPM", 0.f}, {"stackDrive", 0.f}, {"stackHarmonyMix", 0.f},
            {"cutoff", cutoff}, {"layerBCutoff", cutoff}, {"filterMode", float(mode)}, {"layerBFilterMode", float(mode)},
            {"resonance", 0.f}, {"layerBResonance", 0.f}, {"envAmount", 0.f}, {"layerBEnvAmount", 0.f},
            {"ampAttack", 1.f}, {"layerBAmpAttack", 1.f}, {"ampSustain", 100.f}, {"layerBAmpSustain", 100.f},
            {"lfoPitch", 0.f}, {"lfoFilter", 0.f}, {"delayMix", 0.f}, {"output", -8.f}})
        set(synth, id, value);
}

inline AudioBuffer<float> render(VectorSynth& synth, bool doPrepare = true, double rate = 48000., bool switchSlope = false)
{
    constexpr int frames = 24576, block = 128;
    if (doPrepare) synth.prepareToPlay(rate, block);
    MidiBuffer midi;
    midi.addEvent(MidiMessage::noteOn(1, 69, .80f), 0);
    AudioBuffer<float> output(synth.getMainBusNumOutputChannels(), frames);
    for (int at = 0; at < frames; at += block)
    {
        if (switchSlope && at == 8192) set(synth, "layerAFilterSlope", 1.f);
        if (switchSlope && at == 16384) set(synth, "layerAFilterSlope", 0.f);
        AudioBuffer<float> part(output.getArrayOfWritePointers(), output.getNumChannels(), at, block);
        synth.processBlock(part, midi);
        midi.clear();
    }
    return output;
}

inline double fundamental(const AudioBuffer<float>& audio, double rate)
{
    constexpr int frames = 8192, start = 16384;
    const double step = MathConstants<double>::twoPi * 440. / rate;
    double cosine = 0., sine = 0.;
    for (int i = 0; i < frames; ++i)
    {
        const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / frames);
        const double sample = window * audio.getSample(0, start + i);
        cosine += std::cos(i * step) * sample;
        sine += std::sin(i * step) * sample;
    }
    return std::hypot(cosine, sine) / frames;
}

inline float difference(const AudioBuffer<float>& a, const AudioBuffer<float>& b, int start = 0, int end = 24576)
{
    float result = 0.f;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = start; i < end; ++i)
        {
            const auto x = a.getSample(ch, i), y = b.getSample(ch, i);
            if (!std::isfinite(x) || !std::isfinite(y)) require(false, "non-finite output");
            result = std::max(result, std::abs(x - y));
        }
    return result;
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray legacyIds;
    for (int i = 0; i < 179; ++i)
    {
        const auto* param = dynamic_cast<RangedAudioParameter*>(parameters[i]);
        require(param && param->getParameterIndex() == i, "legacy parameter ordinal moved");
        legacyIds.add(param->getParameterID());
    }
    const auto prefix = legacyIds.joinIntoString("\n");
    require(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
                "871e51c1e9336f7999a68d09781732bddbcdaafeed10a71cf396e4a9f7765918",
            "the complete 0.42 parameter prefix changed");
    const char* slope[]{"layerAFilterSlope", "layerBFilterSlope"};
    for (int layer = 0; layer < 2; ++layer)
    {
        auto* param = dynamic_cast<AudioParameterChoice*>(synth.state.getParameter(slope[layer]));
        require(param && param == parameters[179 + layer] && param->getVersionHint() == 16 && param->isAutomatable() &&
                    parameters[179 + layer]->getDefaultValue() == 0.f && param->choices == StringArray{"Original", "Steep"},
                "unexpected slope choices or host identity");
    }
    constexpr std::array regimes{std::tuple{0, 120.f, 20.}, std::tuple{1, 120.f, 8.},
                                  std::tuple{2, 1600.f, 20.}};
    for (auto path : {Path::classicA, Path::layerB, Path::stackA})
        for (double rate : {48000., 96000.})
            for (auto [mode, cutoff, minimumDB] : regimes)
            {
                const int layer = path == Path::layerB ? 1 : 0;
                patch(synth, path, cutoff, mode);
                const auto original = render(synth, true, rate);
                set(synth, slope[1 - layer], 1.f);
                require(difference(original, render(synth, true, rate)) == 0.f,
                        "changing the other layer changed this layer's tone");
                set(synth, slope[layer], 1.f);
                const auto steep = render(synth, true, rate);
                const auto reference = fundamental(original, rate), shaped = fundamental(steep, rate);
                const auto drop = 20. * std::log10(reference / shaped);
                require(reference > 1.e-6 && shaped > 1.e-8 && drop > minimumDB && drop < 33.,
                        "extra poles did not narrow the filter at " + String(rate) + " Hz, mode " + String(mode) +
                        ", path " + String(int(path)) + ", reduction " + String(drop, 2) + " dB");
                require(difference(steep, render(synth, true, rate)) == 0.f,
                        "steep filter state survived a fresh prepare or note reset");
            }

    patch(synth, Path::classicA, 230.f, 0);
    const auto original = render(synth);
    const auto switched = render(synth, true, 48000., true);
    require(difference(original, switched, 0, 8192) == 0.f &&
                difference(original, switched, 8192, 8193) < .001f &&
                difference(original, switched, 10240, 16384) > .002f &&
                difference(original, switched, 17408, 24576) == 0.f,
            "slope automation jumped on a held note or failed to restore the legacy path");

    set(synth, slope[0], 1.f);
    const auto reference = render(synth);
    MemoryBlock saved;
    synth.getStateInformation(saved);
    VectorSynth reopened;
    patch(reopened, Path::classicA, 230.f, 0);
    reopened.prepareToPlay(48000., 128);
    reopened.setStateInformation(saved.getData(), int(saved.getSize()));
    require(difference(reference, render(reopened, false)) == 0.f, "state loaded after prepare ramped the first note");

    auto old = juce::ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    for (const auto* id : slope) old.removeChild(old.getChildWithProperty("id", id), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*old.createXml(), legacy);
    reopened.releaseResources();
    reopened.setStateInformation(legacy.getData(), int(legacy.getSize()));
    require(difference(original, render(reopened)) == 0.f, "loading older state did not restore both slopes");
    set(reopened, slope[0], 1.f);
    set(reopened, slope[1], 1.f);
    reopened.setCurrentProgram(33);
    for (const auto* id : slope)
        require(reopened.state.getRawParameterValue(id)->load() == 0.f, "a factory patch inherited steep filtering");

    patch(reopened, Path::classicA, 700.f, 0);
    set(reopened, slope[0], 1.f);
    const auto stereo = render(reopened);
    auto monoLayout = reopened.getBusesLayout();
    monoLayout.getChannelSet(false, 0) = AudioChannelSet::mono();
    require(reopened.setBusesLayout(monoLayout), "mono layout rejected");
    const auto mono = render(reopened);
    for (int at = 0; at < mono.getNumSamples(); ++at)
        if (std::abs(mono.getSample(0, at) - .5f * (stereo.getSample(0, at) + stereo.getSample(1, at))) > 1.e-6f)
            require(false, "mono steep result did not match the centered stereo patch");
}
}
