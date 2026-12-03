#pragma once

#include "VectorStereoKeyTrackingChecks.h"

namespace studio::vectorDeadNoteChecks
{
using namespace juce;
using vectorFilterSlopeChecks::difference;
using vectorFilterSlopeChecks::set;
using vectorStereoKeyTrackingChecks::render;

inline void require(bool pass, const String& message)
{
    if (!pass) throw std::runtime_error(("Vector dead notes: " + message).toStdString());
}

inline void patch(VectorSynth& synth, bool active = true)
{
    vectorFilterSlopeChecks::patch(synth, vectorFilterSlopeChecks::Path::classicA, 2000.f, 0);
    for (const auto& [id, value] : {
        std::pair{"deadNoteMode", active ? 1.f : 0.f}, {"deadNoteKey", 12.f}, {"deadNoteColor", 42.f},
        {"deadNoteDecay", 32.f}, {"deadNoteLevel", -8.f}, {"layerAFilterBypass", 1.f},
        {"oscAShape", 3.f}, {"oscALevel", 71.f}, {"ampAttack", 6.f}, {"ampRelease", 54.f},
        {"layerBLevel", 0.f}, {"delayMix", 0.f}, {"lfoPitch", 0.f}, {"output", -12.f}})
        set(synth, id, value);
}

inline MidiBuffer tap(int note = 12, float velocity = .81f, bool release = false)
{
    MidiBuffer midi;
    midi.addEvent(MidiMessage::noteOn(1, note, velocity), 3072);
    if (release) midi.addEvent(MidiMessage::noteOff(1, note), 3148);
    return midi;
}

inline double brightness(const AudioBuffer<float>& audio, int first, int end)
{
    double amplitude = 0., edges = 0.;
    const auto* data = audio.getReadPointer(0);
    for (int i = first; i < end; ++i)
    {
        const auto sample = double(data[i]), edge = sample - data[i - 1];
        amplitude += sample * sample;
        edges += edge * edge;
    }
    return edges / amplitude;
}

inline void checkTap()
{
    VectorSynth synth;
    patch(synth);
    for (double rate : {48000., 96000.})
    {
        const auto sound = render(synth, tap(), rate);
        const int duration = int(.032 * rate);
        const auto tail = 3072 + duration;
        const auto peak = sound.getMagnitude(0, 3072, duration);
        require(sound.getMagnitude(0, 0, 3072) == 0.f && peak > .002f && peak < .4f &&
                    sound.getMagnitude(0, tail, sound.getNumSamples() - tail) == 0.f,
                "The transient did not follow the exact MIDI onset or decay to silence");
        require(vectorStereoKeyTrackingChecks::sidePeak(sound) == 0.f &&
                    difference(sound, render(synth, tap(), rate, 256)) == 0.f,
                "A dead strike was stereo or depended on callback size");
        require(difference(sound, render(synth, tap(12, .81f, true), rate)) == 0.f,
                "A dead note release lengthened or cut the transient");
        const auto ghosted = render(synth, tap(12, .43f), rate);
        require(peak > 2.f * ghosted.getMagnitude(0, 3072, duration), "Velocity did not change strike weight");
        auto overlap = tap(12, .81f, true);
        overlap.addEvent(MidiMessage::noteOn(1, 12, .56f), 3358);
        overlap.addEvent(MidiMessage::noteOff(1, 12), 3515);
        const auto doubleTap = render(synth, overlap, rate);
        require(difference(sound, doubleTap, 0, 3358) == 0.f &&
                    difference(sound, doubleTap, 3358, tail) > .002f,
                "An overlapping press did not create a second independent attack");
        set(synth, "deadNoteKey", 39.f);
        require(difference(sound, render(synth, tap(39), rate)) == 0.f,
                "The strike inherited a pitched waveform from the trigger key");
        set(synth, "deadNoteKey", 12.f);
        const auto layout = synth.getBusesLayout();
        auto mono = layout;
        mono.outputBuses.set(0, AudioChannelSet::mono());
        require(synth.setBusesLayout(mono), "Mono bus was refused");
        const auto mixed = render(synth, tap(), rate);
        for (int sample = 0; sample < mixed.getNumSamples(); ++sample)
            require(mixed.getSample(0, sample) == sound.getSample(0, sample), "Mono render changed the strike");
        require(synth.setBusesLayout(layout), "Could not restore stereo");
    }
    set(synth, "deadNoteColor", 0.f);
    const auto round = render(synth, tap(), 48000.);
    set(synth, "deadNoteColor", 100.f);
    const auto contact = render(synth, tap(), 48000.);
    require(brightness(contact, 3073, 4200) > 1.4 * brightness(round, 3073, 4200),
            "Color did not change the transient spectrum");
    set(synth, "deadNoteDecay", 8.f);
    const auto quick = render(synth, tap(), 48000.);
    require(quick.getMagnitude(0, 3550, 350) == 0.f && contact.getMagnitude(0, 3550, 350) > .00015f,
            "Decay did not change the short strike in place");
}

inline void checkHeld()
{
    VectorSynth synth;
    for (int mode : {0, 2, 3})
    {
        patch(synth);
        if (mode == 3)
        {
            set(synth, "arpMode", 1.f);
            set(synth, "arpRate", 3.f);
        }
        else set(synth, "voiceMode", float(mode));
        auto melody = [&](bool withTap) {
            MidiBuffer events;
            events.addEvent(MidiMessage::noteOn(1, 33, .81f), 0);
            events.addEvent(withTap ? MidiMessage::noteOn(1, 12, .81f) :
                MidiMessage::controllerEvent(1, 102, 0), 3072);
            events.addEvent(MidiMessage::noteOn(1, 36, .76f), 6144);
            events.addEvent(MidiMessage::noteOff(1, 36), 8192);
            return events;
        };
        auto individual = tap();
        individual.addEvent(MidiMessage::controllerEvent(1, 102, 0), 0);
        const auto pitched = render(synth, melody(false), 48000.);
        const auto muted = render(synth, individual, 48000.);
        const auto all = render(synth, melody(true), 48000.);
        require(difference(all, pitched, 0, 3072) == 0.f &&
                    difference(all, pitched, 4800, 24576) == 0.f,
                "The dead note disturbed a pitched voice or the held arp chord");
        float error = 0.f;
        for (int ch : {0, 1})
            for (int i = 3072; i < 4608; ++i)
                error = std::max(error, std::abs((all.getSample(ch, i) - pitched.getSample(ch, i)) - muted.getSample(ch, i)));
        require(error < 1.e-7f, "The unpitched strike did not mix independently");
    }

    patch(synth);
    auto duplicate = tap(12, .81f, true);
    duplicate.addEvent(MidiMessage::noteOn(1, 12, .61f), 3300);
    duplicate.addEvent(MidiMessage::noteOff(1, 12), 5800);
    duplicate.addEvent(MidiMessage::noteOn(1, 12, .65f), 4096);
    duplicate.addEvent(MidiMessage::noteOff(1, 12), 6950);
    const auto original = render(synth, duplicate, 48000.);
    const auto remapped = render(synth, duplicate, 48000., 128, [&](int offset) {
        if (offset == 3968) set(synth, "deadNoteKey", 40.f);
    });
    require(difference(original, remapped) == 0.f,
            "A remap changed a still-pressed strike key before its final release");

    patch(synth);
    MidiBuffer normal;
    normal.addEvent(MidiMessage::noteOn(1, 40, .80f), 0);
    normal.addEvent(MidiMessage::noteOn(1, 40, .71f), 4096);
    normal.addEvent(MidiMessage::noteOff(1, 40), 5000);
    normal.addEvent(MidiMessage::noteOff(1, 40), 8900);
    const auto tuned = render(synth, normal, 48000.);
    const auto reserved = render(synth, normal, 48000., 128, [&](int offset) {
        if (offset == 3968) set(synth, "deadNoteKey", 40.f);
    });
    require(difference(tuned, reserved) == 0.f,
            "Assigning the key during a pitched overlap changed the held articulation");
}

inline void checkTransport()
{
    struct Head : AudioPlayHead
    {
        PositionInfo pos;
        Optional<PositionInfo> getPosition() const override { return pos; }
    } head;
    VectorSynth synth;
    patch(synth);
    synth.setPlayHead(&head);
    synth.prepareToPlay(48000., 128);
    head.pos.setBpm(120.);
    AudioBuffer<float> audio(2, 128);
    MidiBuffer midi;
    auto position = [&](int samples, bool playing) {
        head.pos.setTimeInSamples(samples);
        head.pos.setPpqPosition(samples / 24000.);
        head.pos.setIsPlaying(playing);
    };
    for (int pass = 0; pass < 3; ++pass)
    {
        position(0, true);
        midi.addEvent(MidiMessage::noteOn(1, 12, .95f), 0);
        synth.processBlock(audio, midi);
        require(audio.getMagnitude(0, 128) > .001f, "The transport fixture did not start a strike");
        position(pass == 0 ? 128 : 24000, pass != 0);
        if (pass == 2)
        {
            position(128, true);
            midi.addEvent(MidiMessage::allSoundOff(1), 0);
        }
        synth.processBlock(audio, midi);
        require(audio.getMagnitude(0, 128) == 0.f, "A stop, seek or All Sound Off retained a dead strike");
    }
    synth.reset();
    position(0, true);
    midi.addEvent(MidiMessage::noteOn(1, 12, .95f), 0);
    synth.processBlock(audio, midi);
    require(audio.getMagnitude(0, 128) > .001f, "Processor reset left an unavailable strike key");
    synth.reset();
    synth.processBlock(audio, midi);
    require(audio.getMagnitude(0, 128) == 0.f, "Processor reset left a ghost tail");
    synth.setPlayHead(nullptr);
}

inline void check()
{
    VectorSynth synth;
    const auto& all = synth.getParameters();
    constexpr std::array ids{"deadNoteMode", "deadNoteKey", "deadNoteDecay", "deadNoteColor", "deadNoteLevel"};
    constexpr std::array defaults{0.f, 12.f, 32.f, 42.f, -15.f};
    require(all.size() >= 219, "Dead note parameters were omitted");
    for (size_t i = 0; i < ids.size(); ++i)
    {
        auto* parameter = synth.state.getParameter(ids[i]);
        require(parameter && parameter == all[214 + int(i)] && parameter->isAutomatable() &&
                    parameter->getVersionHint() == 29 &&
                    std::abs(parameter->convertFrom0to1(parameter->getDefaultValue()) - defaults[i]) < .001f,
                "A dead note hosted identity or default moved");
    }
    checkTap();
    checkHeld();
    checkTransport();
    patch(synth);
    set(synth, "deadNoteKey", 17.f);
    set(synth, "deadNoteDecay", 45.f);
    MemoryBlock state;
    synth.getStateInformation(state);
    VectorSynth loaded;
    loaded.setStateInformation(state.getData(), int(state.getSize()));
    require(difference(render(synth, tap(17), 48000.), render(loaded, tap(17), 48000.)) == 0.f,
            "An active trigger key did not recall");
    auto older = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (auto id : ids) older.removeChild(older.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*older.createXml(), state);
    loaded.setStateInformation(state.getData(), int(state.getSize()));
    for (size_t i = 0; i < ids.size(); ++i)
        require(std::abs(loaded.state.getRawParameterValue(ids[i])->load() - defaults[i]) < .001f,
                "An archived patch inherited a dead note mapping");
}
}
