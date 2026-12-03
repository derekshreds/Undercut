#pragma once

#include "VectorSawBlendChecks.h"
#include "VectorClockChecks.h"
#include <complex>
#include <functional>

namespace studio::vectorLfoContourChecks
{
using namespace juce;
using vectorSawBlendChecks::set;
using vectorFilterSlopeChecks::difference;

constexpr double rate = 48000.;
constexpr int cycle = 12000, frames = 8 * cycle, changeFrame = 49664;

inline void require(bool ok, const String& reason)
{
    if (!ok) throw std::runtime_error(("Vector LFO contour: " + reason).toStdString());
}

inline void patch(VectorSynth& synth, float contour)
{
    synth.setCurrentProgram(33);
    for (const auto& [id, value] : std::initializer_list<std::pair<const char*, float>>{
             {"lfoSync", 5.f}, {"lfoSkew", contour}, {"rippleSaw", 34.f}, {"lfoPitch", 0.f},
             {"wheelPitch", 0.f}, {"delayMix", 0.f}, {"ampSustain", 95.f},
             {"resonance", 22.f}, {"layerBResonance", 22.f}})
        set(synth, id, value);
}

inline AudioBuffer<float> render(AudioProcessor& synth, int key = 33, const std::function<void()>& automate = {})
{
    vectorTiming::Host head;
    head.info.setBpm(120.);
    head.info.setIsPlaying(true);
    synth.releaseResources();
    synth.setPlayHead(&head);
    synth.setRateAndBufferSizeDetails(rate, 128);
    synth.prepareToPlay(rate, 128);
    AudioBuffer<float> audio(2, frames);
    MidiBuffer midi;
    for (int at = 0; at < frames; at += 128)
    {
        head.info.setTimeInSamples(at);
        head.info.setPpqPosition(at / (2. * cycle));
        if (at == changeFrame && automate)
            automate();
        if (at == 0)
            midi.addEvent(MidiMessage::noteOn(1, key, .86f), 0);
        AudioBuffer<float> block(audio.getArrayOfWritePointers(), 2, at, 128);
        synth.processBlock(block, midi);
        midi.clear();
    }
    synth.setPlayHead(nullptr);
    return audio;
}

inline double peakPhase(const AudioBuffer<float>& audio, double root, int firstCycle, int count)
{
    constexpr int window = 1536;
    double loudest = 0., peak = 0.;
    for (int sample = 1; sample < 49; ++sample)
    {
        const double phase = sample * .01;
        double energy = 0.;
        for (int beat = firstCycle; beat < firstCycle + count; ++beat)
        {
            const int start = int((beat + phase) * cycle) - window / 2;
            for (int harmonic = 4; harmonic <= int(900. / root); ++harmonic)
            {
                std::complex<double> sum{};
                for (int i = 0; i < window; ++i)
                {
                    constexpr auto tau = MathConstants<double>::twoPi;
                    const auto hann = .5 - .5 * std::cos(tau * i / window);
                    const auto mid = .5 * (audio.getSample(0, start + i) + audio.getSample(1, start + i));
                    sum += hann * mid * std::polar(1., tau * root * harmonic * i / rate);
                }
                energy += std::norm(sum);
            }
        }
        if (energy > loudest)
        {
            peak = phase;
            loudest = energy;
        }
    }
    return peak;
}

inline void check()
{
    VectorSynth synth;
    auto* contour = synth.state.getParameter("lfoSkew");
    require(contour && contour->getParameterIndex() == 219 && contour->getVersionHint() == 30 &&
            contour->isAutomatable() && contour->convertFrom0to1(0.f) == -100.f &&
            contour->convertFrom0to1(1.f) == 100.f && contour->getDefaultValue() == .5f &&
            synth.getNumPrograms() == 43 && synth.getProgramName(33) == "Stack / Rubber Relay",
            "the new parameter displaced existing host IDs or factory programs");
    patch(synth, 0.f);
    MemoryBlock bytes;
    synth.getStateInformation(bytes);
    VectorSynth reference;
    reference.setStateInformation(bytes.getData(), int(bytes.getSize()));
    const auto neutral = render(reference);
    auto xml = AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize()));
    require(xml != nullptr, "could not save the neutral test patch");
    auto legacy = ValueTree::fromXml(*xml);
    legacy.removeChild(legacy.getChildWithProperty("id", "lfoSkew"), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), bytes);

    for (int key : {33, 40})
    {
        set(synth, "lfoSkew", -100.f);
        const auto early = render(synth, key);
        set(synth, "lfoSkew", 100.f);
        const auto late = render(synth, key);
        const auto root = MidiMessage::getMidiNoteInHertz(key);
        const auto a = peakPhase(early, root, 2, 3), b = peakPhase(late, root, 2, 3);
        const auto aRoot = vectorSawBlendChecks::partial(early, root, rate);
        const auto bRoot = vectorSawBlendChecks::partial(late, root, rate);
        require(a > .05 && b < .47 && b - a >= .10 && aRoot > .01 && bRoot > .01 &&
                bRoot / aRoot > .8 && bRoot / aRoot < 1.25 &&
                difference(early, late, 2 * cycle, 4 * cycle) > .025f &&
                synth.keyDown(key) && synth.activeVoices() == 1,
                "MIDI " + String(key) + " peak phases " + String(a, 3) + " to " + String(b, 3) +
                    ", fundamental ratio " + String(bRoot / aRoot, 3));
    }

    set(synth, "lfoSkew", -100.f);
    const auto early = render(synth);
    const auto switched = render(synth, 33, [&] { set(synth, "lfoSkew", 100.f); });
    const auto a = peakPhase(early, 55., 6, 2), b = peakPhase(switched, 55., 6, 2);
    require(difference(early, switched, 0, changeFrame) == 0.f && b - a >= .10 &&
            synth.activeVoices() == 1,
            "automation changed samples before the edit or failed to reshape the held voice");
    MemoryBlock edited;
    synth.getStateInformation(edited);
    VectorSynth restored;
    restored.setStateInformation(edited.getData(), int(edited.getSize()));
    const auto recalled = restored.state.getRawParameterValue("lfoSkew")->load();
    const auto recallError = difference(render(restored), render(synth), 0, frames);
    // Pre-existing edits in the test patch can round by half a float ULP in XML.
    require(recalled == 100.f && recallError <= 1.e-7f,
            "the active contour recalled " + String(recalled, 3) + "% with a " +
            String(recallError, 8) + " FS render difference");
    restored.setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(restored.state.getRawParameterValue("lfoSkew")->load() == 0.f &&
            difference(neutral, render(restored), 0, frames) == 0.f,
            "older state inherited the added contour or changed neutral PCM");
}
}
