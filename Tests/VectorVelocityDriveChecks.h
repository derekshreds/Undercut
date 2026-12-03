#pragma once

#include "VectorStereoKeyTrackingChecks.h"

namespace studio::vectorVelocityDriveChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::Path;
using vectorFilterSlopeChecks::set;
using vectorStereoKeyTrackingChecks::render;

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector velocity drive: " + message).toStdString());
}

inline MidiBuffer played(float velocity, int note = 33)
{
    MidiBuffer events;
    events.addEvent(MidiMessage::noteOn(1, note, velocity), 0);
    return events;
}

inline void patch(VectorSynth& synth, Path path)
{
    vectorFilterSlopeChecks::patch(synth, path, 14000.f, 0);
    const bool layerB = path == Path::layerB;
    set(synth, layerB ? "oscCShape" : "oscAShape", 3.f);
    set(synth, layerB ? "oscCLevel" : "oscALevel", 93.f);
    set(synth, layerB ? "layerBFilterDrive" : "layerAFilterDrive", 5.f);
    set(synth, "velocityDriveThreshold", 79.f);
    set(synth, "velocityDriveDecay", 110.f);
    set(synth, "output", -10.f);
}

inline double third(const AudioBuffer<float>& audio, double rate)
{
    const int first = int(.008 * rate), frames = int(.085 * rate);
    double a = 0., b = 0.;
    for (int i = 0; i < frames; ++i)
    {
        const auto window = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / frames);
        const auto sample = window * audio.getSample(0, first + i);
        const auto phase = MathConstants<double>::twoPi * 165. * i / rate;
        a += sample * std::cos(phase);
        b += sample * std::sin(phase);
    }
    return std::hypot(a, b);
}

inline void check()
{
    VectorSynth synth;
    const auto& all = synth.getParameters();
    require(all.size() >= 214, "The four accent controls are missing");
    constexpr std::array ids{"layerAVelocityDrive", "layerBVelocityDrive", "velocityDriveThreshold", "velocityDriveDecay"};
    constexpr std::array neutral{0.f, 0.f, 80.f, 110.f};
    for (int i = 0; i < int(ids.size()); ++i)
    {
        auto* p = synth.state.getParameter(ids[size_t(i)]);
        require(p && all[210 + i] == p && p->isAutomatable() && p->getVersionHint() == 28 &&
                std::abs(p->convertFrom0to1(p->getDefaultValue()) - neutral[size_t(i)]) < .001f,
                "An appended hosted identity or default moved");
    }
    const auto hit = played(1.f), ghost = played(.48f);
    for (double rate : {48000., 96000.})
        for (auto route : {Path::classicA, Path::layerB, Path::stackA})
        {
            patch(synth, route);
            const bool b = route == Path::layerB;
            const auto* dial = b ? ids[1] : ids[0];
            const auto neutralHit = render(synth, hit, rate);
            const auto neutralGhost = render(synth, ghost, rate);
            set(synth, dial, 12.f);
            const auto accent = render(synth, hit, rate);
            const auto initial = difference(accent, neutralHit, 64, int(.062 * rate));
            const auto nearTail = difference(accent, neutralHit, int(.217 * rate), int(.25 * rate));
            require(initial > .008f && nearTail < .13f * initial &&
                    difference(neutralGhost, render(synth, ghost, rate)) == 0.f,
                    "Drive did not follow the threshold and decay, layer path " + String(int(route)) +
                    " attack " + String(initial, 5) + ", tail " + String(nearTail, 5));
            require(difference(accent, render(synth, hit, rate, 256)) == 0.f,
                    "Drive accents depended on 128/256 host block size");
            if (route != Path::stackA)
            {
                set(synth, dial, -10.f);
                const auto softened = render(synth, hit, rate);
                const auto base = third(neutralHit, rate);
                require(third(accent, rate) > base * 1.25 && third(softened, rate) < base * .91,
                        "Signed drive failed to shape the third harmonic in both directions");
            }

            set(synth, dial, 12.f);
            set(synth, "velocityDriveDecay", 29.f);
            const auto shortAccent = render(synth, hit, rate);
            require(difference(accent, shortAccent, int(.060 * rate), int(.138 * rate)) > .003f,
                    "Decay did not change the sound inside the held note");
            set(synth, "velocityDriveThreshold", 116.f);
            const auto moderate = played(.86f);
            const auto parked = render(synth, moderate, rate);
            set(synth, dial, 0.f);
            require(difference(parked, render(synth, moderate, rate)) == 0.f,
                    "The adjustable threshold failed to leave a quieter note alone");

            const auto* bypass = b ? "layerBFilterBypass" : "layerAFilterBypass";
            set(synth, bypass, 1.f);
            const auto bypassed = render(synth, hit, rate);
            set(synth, dial, 12.f);
            require(difference(bypassed, render(synth, hit, rate)) == 0.f,
                    "Drive accent leaked through filter bypass");
        }

    auto retap = played(.47f);
    retap.addEvent(MidiMessage::noteOn(1, 33, .97f), 8192);
    patch(synth, Path::layerB);
    set(synth, "voiceMode", 2.f);
    const auto without = render(synth, retap, 48000.);
    set(synth, ids[1], 12.f);
    const auto withAccent = render(synth, retap, 48000.);
    require(difference(without, withAccent, 0, 8192) == 0.f &&
            difference(without, withAccent, 8192, 13000) > .006f,
            "A fresh same-key strike did not lift drive during Legato Hold");
    set(synth, "layerALevel", 100.f);
    set(synth, "layerBLevel", 0.f);
    const auto floor = render(synth, retap, 48000.);
    set(synth, ids[1], 0.f);
    require(difference(floor, render(synth, retap, 48000.)) == 0.f,
            "A Layer B accent changed the Layer A floor on a same-key strike");

    auto fallBack = played(.98f);
    fallBack.addEvent(MidiMessage::noteOn(1, 39, .48f), 8192);
    fallBack.addEvent(MidiMessage::noteOff(1, 39), 16000);
    patch(synth, Path::layerB);
    set(synth, "voiceMode", 2.f);
    const auto selected = render(synth, fallBack, 48000.);
    const auto returnToHeld = render(synth, fallBack, 48000., 128, [&](int frame) {
        if (frame == 14592) set(synth, ids[1], 12.f);
    });
    require(difference(selected, returnToHeld) == 0.f,
            "Returning to a previously held hard note created an unrelated accent");

    set(synth, ids[1], -9.f);
    set(synth, ids[2], 102.f);
    set(synth, ids[3], 149.f);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth loaded;
    loaded.setStateInformation(state.getData(), int(state.getSize()));
    const auto get = [&](const char* id) { return loaded.state.getRawParameterValue(id)->load(); };
    require(std::abs(get(ids[1]) + 9.f) < .001f && get(ids[2]) == 102.f && get(ids[3]) == 149.f,
            "Active accent controls did not recall");
    auto older = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (const auto* id : ids) older.removeChild(older.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*older.createXml(), state);
    loaded.setStateInformation(state.getData(), int(state.getSize()));
    for (size_t i = 0; i < ids.size(); ++i)
        require(std::abs(get(ids[i]) - neutral[i]) < .001f, "An archived preset inherited prior drive accents");
}
}
