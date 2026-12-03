#pragma once

#include "../Plugins/VectorStack.h"
#include "VectorKeyTrackingChecks.h"

namespace studio::vectorFilterDriveChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::patch;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;
using vectorKeyTrackingChecks::heldNote;
using vectorKeyTrackingChecks::render;

constexpr const char* ids[]{"layerAFilterDrive", "layerBFilterDrive"};

inline void require(bool condition, const String& message)
{
    if (!condition) throw std::runtime_error(("Vector filter drive: " + message).toStdString());
}

inline double partial(const AudioBuffer<float>& wave, double frequency)
{
    constexpr int first = 8192, count = 8192;
    double real = 0., imaginary = 0.;
    for (int i = 0; i < count; ++i)
    {
        const double sample = wave.getSample(0, first + i) *
            (.5 - .5 * std::cos(MathConstants<double>::twoPi * i / count));
        const double phase = MathConstants<double>::twoPi * frequency * i / 48000.;
        real += sample * std::cos(phase);
        imaginary += sample * std::sin(phase);
    }
    return 4. * std::hypot(real, imaginary) / count;
}

inline void checkAliasing()
{
    const vectorFilter::Drive shaper(Decibels::decibelsToGain(12.f) - 1.f);
    constexpr int frames = 4096, carrierBin = 971, aliasBin = frames - 3 * carrierBin;
    constexpr auto tau = MathConstants<double>::twoPi;
    double shapedReal = 0., shapedImaginary = 0., rawReal = 0., rawImaginary = 0.;
    float previous = float(.58 * std::sin(-tau * carrierBin / frames));
    for (int n = 0; n < frames; ++n)
    {
        const auto sample = float(.58 * std::sin(tau * carrierBin * n / frames));
        const auto shaped = shaper.antialiased(sample, previous);
        const auto raw = shaper.oversampled(sample);
        const auto phase = tau * aliasBin * n / frames;
        shapedReal += shaped * std::cos(phase);
        shapedImaginary += shaped * std::sin(phase);
        rawReal += raw * std::cos(phase);
        rawImaginary += raw * std::sin(phase);
        previous = sample;
    }
    const auto alias = std::hypot(shapedReal, shapedImaginary);
    const auto hardAlias = std::hypot(rawReal, rawImaginary);
    require(hardAlias > frames * .012 && alias < .28 * hardAlias,
            "the antiderivative did not suppress the third harmonic folded into the sample band");
}

inline void checkStackSub()
{
    const auto& tables = oscillators::Wavetables::get();
    const auto& decimator = vectorStack::DecimatorDesign::get();
    const vectorFilter::Drive drive(Decibels::decibelsToGain(18.f) - 1.f);
    vectorStack::Controls patch;
    patch.set(65.f, 12.f, 92.f, 84.f, 65.f, 0.f, 2, 4.f);
    vectorStack::Voice clean, driven;
    for (auto* voice : {&clean, &driven})
    {
        voice->start(61u, 0, 220., 48000., .84f);
        voice->prepare(tables, patch, 220., 1200., 1.f, 48000., 16, true);
        voice->steps.fill(0); // Isolate the protected oscillator while preserving the Stack path.
    }
    float peak = 0.f;
    for (int i = 0; i < 512; ++i)
    {
        const auto plain = clean.next(tables, patch, decimator, 0.f, 0.f, 1.f, 0, 0.f, 1.f);
        const auto coloured = driven.next(tables, patch, decimator, 0.f, 0.f, 1.f, 0, 0.f, 1.f, 1., &drive);
        peak = std::max(peak, std::abs(plain[0]));
        require(plain == coloured && plain[0] == plain[1], "additional drive changed the centered sine sub");
    }
    require(peak > .1f, "Stack test did not actually generate the sine sub");
}

inline void check()
{
    VectorSynth synth;
    const auto& parameters = synth.getParameters();
    require(parameters.size() >= 196 && synth.getNumPrograms() >= 41, "factory or automation layout moved");
    StringArray old;
    for (int i = 0; i < 187; ++i)
    {
        auto* parameter = dynamic_cast<RangedAudioParameter*>(parameters[i]);
        require(parameter && parameter->getParameterIndex() == i, "legacy parameter ordinal moved");
        old.add(parameter->getParameterID());
    }
    const auto prefix = old.joinIntoString("\n");
    require(SHA256(prefix.toRawUTF8(), prefix.getNumBytesAsUTF8()).toHexString() ==
                "b57a385659fd803bf067177d30f31e93fffb0693742a565f2c312262e6e3a9bc",
            "the 0.50 native parameter ordering changed");
    for (int layer = 0; layer < 2; ++layer)
    {
        auto* knob = dynamic_cast<AudioParameterFloat*>(synth.state.getParameter(ids[layer]));
        require(knob && knob == parameters[187 + layer] && knob->isAutomatable() && knob->getLabel() == "dB" &&
                    knob->getVersionHint() == 20 && parameters[187 + layer]->getDefaultValue() == 0.f &&
                    knob->convertFrom0to1(0.f) == 0.f && knob->convertFrom0to1(1.f) == 18.f,
                "filter drive range, default or host identity moved");
    }
    checkAliasing();
    checkStackSub();

    const auto note = heldNote(69);
    for (auto path : {Path::classicA, Path::layerB, Path::stackA})
    {
        const int layer = path == Path::layerB ? 1 : 0;
        const auto* bypass = layer == 0 ? "layerAFilterBypass" : "layerBFilterBypass";
        patch(synth, path, 3200.f, 0);
        set(synth, "oscALevel", 100.f);
        set(synth, "oscCLevel", 100.f);
        const auto flat = render(synth, note);
        set(synth, ids[1 - layer], 18.f);
        require(difference(flat, render(synth, note)) == 0.f, "drive leaked into the other layer");
        set(synth, ids[layer], 12.f);
        const auto shaped = render(synth, note);
        const auto delta = difference(flat, shaped);
        require(delta > .008f && delta < .45f && difference(shaped, render(synth, note)) == 0.f,
                "driven filter did not recall its audible response");
        if (path != Path::stackA)
            require(partial(shaped, 3. * 440.) > std::max(.002, 4. * partial(flat, 3. * 440.)),
                    "a driven sine produced insufficient new harmonics");

        set(synth, layer == 0 ? "layerAFilterSlope" : "layerBFilterSlope", 1.f);
        set(synth, layer == 0 ? "layerAFilterKeyTrack" : "layerBFilterKeyTrack", 46.f);
        set(synth, layer == 0 ? "layerAPitchDrift" : "layerBPitchDrift", 5.4f);
        set(synth, layer == 0 ? "layerAPhaseScatter" : "layerBPhaseScatter", 24.f);
        set(synth, layer == 0 ? "envAmount" : "layerBEnvAmount", 13.f);
        const auto cut = render(synth, note);
        require(difference(shaped, cut) > .004f, "existing filter and oscillator controls stopped shaping the driven voice");
        set(synth, bypass, 1.f);
        const auto skipped = render(synth, note);
        set(synth, ids[layer], 0.f);
        require(difference(skipped, render(synth, note)) == 0.f, "filter bypass left Drive active");
    }

    patch(synth, Path::classicA, 3800.f, 0);
    const auto neutral = render(synth, note);
    constexpr int go = 4096, stop = 14336;
    const auto automated = render(synth, note, [&](int at) {
        if (at == go) set(synth, ids[0], 18.f);
        else if (at == stop) set(synth, ids[0], 0.f);
    });
    require(difference(neutral, automated, 0, go) == 0.f &&
                difference(neutral, automated, go, go + 1) < .0001f &&
                difference(neutral, automated, go + 1200, stop) > .022f &&
                difference(neutral, automated, stop + 2400, 24576) < 2.e-6f,
            "drive automation stepped on a held note or failed to return to neutral");

    set(synth, ids[0], 9.3f);
    set(synth, ids[1], 13.7f);
    const auto savedSound = render(synth, note);
    MemoryBlock bytes;
    synth.getStateInformation(bytes);
    VectorSynth restored;
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(difference(savedSound, render(restored, note)) == 0.f, "state recall lost the filter drive");
    auto oldState = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize())));
    for (const auto* id : ids) oldState.removeChild(oldState.getChildWithProperty("id", id), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*oldState.createXml(), legacy);
    restored.setStateInformation(legacy.getData(), int(legacy.getSize()));
    require(difference(neutral, render(restored, note)) == 0.f, "loading a 0.50 patch retained previous filter drive");
}
} // namespace studio::vectorFilterDriveChecks
