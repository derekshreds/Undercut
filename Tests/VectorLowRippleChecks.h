#pragma once

#include "VectorSawBlendChecks.h"
#include <juce_dsp/juce_dsp.h>

namespace studio::vectorLowRippleChecks
{
using namespace juce;
using vectorSawBlendChecks::set;
using vectorSawBlendChecks::partial;
using vectorFilterSlopeChecks::difference;
using vectorKeyTrackingChecks::heldNote;
using vectorStereoKeyTrackingChecks::render;

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector Low Ripple: " + message).toStdString());
}

inline std::array<double, 3> bandEnergy(const AudioBuffer<float>& audio, double rate)
{
    constexpr int order = 12, frames = 1 << order;
    juce::dsp::FFT transform(order);
    std::array<double, 3> energy{};
    for (int c = 0; c < audio.getNumChannels(); ++c)
    {
        std::vector<float> bins(2 * frames, 0.f);
        for (int start = audio.getNumSamples() / 2; start + frames <= audio.getNumSamples(); start += frames / 2)
        {
            for (int i = 0; i < frames; ++i)
                bins[size_t(i)] = audio.getSample(c, start + i) *
                    (.5f - .5f * std::cos(MathConstants<float>::twoPi * float(i) / frames));
            transform.performFrequencyOnlyForwardTransform(bins.data(), true);
            for (int bin = 1; bin < frames / 2; ++bin)
            {
                const auto hz = double(bin) * rate / frames;
                const auto power = double(bins[size_t(bin)]) * bins[size_t(bin)];
                if (hz >= 90. && hz <= 900.) energy[0] += power;
                if (hz >= 2000.) energy[1] += power;
                if (hz > 900. && hz < 2000.) energy[2] += power;
            }
        }
    }
    return energy;
}

inline void check()
{
    VectorSynth synth;
    require(synth.getNumPrograms() == 43 && synth.getProgramName(41) == "Motion / Saw Current" &&
            synth.getProgramName(42) == "Bass / Low Ripple", "the low patch was not appended");
    synth.setCurrentProgram(42);
    require(synth.macroNames()[0] == "Open low saw", "the bass Macro has no name");
    for (auto note : {28, 33, 38})
    {
        set(synth, "macro1", 0.f);
        const auto bass = heldNote(note);
        const auto closed = render(synth, bass, 48000.);
        set(synth, "macro1", 100.f);
        const auto opened = render(synth, bass, 48000.);
        const auto before = bandEnergy(closed, 48000.), after = bandEnergy(opened, 48000.);
        const auto root = MidiMessage::getMidiNoteInHertz(note);
        const auto fundamental = partial(opened, root, 48000.) / partial(closed, root, 48000.);
        require(after[0] > 2.5 * before[0] && after[1] < .065 * after[0] &&
                after[2] > .0025 * after[0] &&
                fundamental > .95 &&
                opened.getMagnitude(0, opened.getNumSamples()) < .7f,
                "MIDI " + String(note) + " fundamental " + String(fundamental, 3) +
                    ", low-band lift " + String(after[0] / before[0], 3) +
                    ", upper-to-low " + String(after[1] / after[0], 6) +
                    ", 900–2 kHz / low " + String(after[2] / after[0], 6));
    }

    const auto a = heldNote(33);
    const auto moving = render(synth, a, 48000.);
    for (auto id : {"route4Depth", "route5Depth", "route8Depth"})
        set(synth, id, 0.f);
    const auto parked = render(synth, a, 48000.);
    require(difference(moving, parked, 8192, 24576) > .017f,
            "the rhythmic filter and oscillator motion did not stay audible on a held note");

    set(synth, "layerBLevel", 0.f);
    const auto centre = render(synth, a, 48000.);
    set(synth, "macro1", 0.f);
    require(difference(centre, render(synth, a, 48000.)) == 0.f &&
            vectorStereoKeyTrackingChecks::sidePeak(centre) == 0.f &&
            partial(centre, 55., 48000.) > .025 && partial(centre, 27.5, 48000.) > .006,
            "the Stack center or its dedicated octave sub changed");
}
}
