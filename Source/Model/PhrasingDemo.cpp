#include "PhrasingDemo.h"
#include "MidiComp.h"
#include "MidiFiles.h"
#include "MidiExpression.h"
#include "MidiConductor.h"
#include "PublishFile.h"
#include "Builtins.h"

namespace studio
{
namespace
{
using namespace juce;
const StringArray names{"Long line", "Open hand", "Glass answer", "Pickup"};
Result storeMidi(const File &target, const Session &s, const MidiTake &t)
{
    if (auto r = target.getParentDirectory().createDirectory(); r.failed())
        return r;
    MidiFile smf;
    smf.setTicksPerQuarterNote(t.ticksPerQuarter);
    MidiMessageSequence clock, notes;
    const int ppq = t.ticksPerQuarter;
    midiClock::write(clock, s, int64(std::llround(ppq * t.sourceStartBeat)),
                     int64(std::llround(ppq * (t.sourceStartBeat + t.length))), ppq);
    smf.addTrack(clock);
    auto event = [&](MidiMessage m, double beat)
    {
        m.setTimeStamp(std::round(beat * ppq));
        notes.addEvent(m);
    };
    event(MidiMessage::textMetaEvent(3, t.name), 0);
    for (const auto &m : t.controls)
        event(midiMessage(m), m.beat);
    for (const auto &n : t.notes)
    {
        event(MidiMessage::noteOn(n.channel, n.pitch, n.velocity), n.beat);
        event(MidiMessage::noteOff(n.channel, n.pitch, n.releaseVelocity), n.beat + n.length);
    }
    event(MidiMessage::endOfTrack(), t.length);
    smf.addTrack(notes);
    TemporaryFile pending(target);
    {
        auto stream = pending.getFile().createOutputStream();
        if (!stream || !smf.writeTo(*stream, 1))
            return Result::fail("Cannot write the MIDI performance.");
    }
    return publishNewFile(pending.getFile(), target) ? Result::ok()
                                                     : Result::fail("Cannot collect factory MIDI source.");
}
MidiTake performance(int version)
{
    MidiTake t;
    t.name = names[version];
    t.start = version == 3 ? 12. : 0.;
    t.length = version == 3 ? 4. : 16.;
    t.sourceStartBeat = 8 + t.start;
    t.sourceTrack = 1;
    t.ticksPerQuarter = 960;
    t.file = "Sources/MIDI/Performances/" + t.name + ".mid";
    const int phrase[][6]{{67, 70, 74, 72, 70, 65},
                          {65, 69, 72, 74, 69, 67},
                          {62, 65, 69, 72, 67, 65},
                          {64, 67, 71, 74, 69, 67}};
    const double on[]{0, .75, 1.40, 2.12, 2.83, 3.46};
    for (int bar = 0; bar < (version == 3 ? 1 : 4); ++bar)
    {
        const int harmony = version == 3 ? 3 : bar;
        for (int n = 0; n < 6; ++n)
        {
            if (version == 0 && (n == 1 || n == 4))
                continue;
            if (version == 1 && n == 3 && bar % 2)
                continue;
            const auto channel = n % 2 + 2;
            const int pitch = phrase[harmony][n] + (version == 2 && n % 3 == 2 ? 12 : 0) +
                              (version == 3 && n >= 4 ? 12 : 0);
            const double offset = version == 1 && n % 2 ? .046 : version == 2 ? .018 : 0.;
            const double beat = std::round((4 * bar + on[n] + offset) * 960.) / 960.;
            const double duration = (version == 0   ? (n == 0 ? 1.32 : .74)
                                     : version == 1 ? .34 + .035 * (n % 3)
                                     : version == 2 ? .50
                                                    : .27);
            const double len = std::min(std::round(duration * 960.) / 960., t.length - beat);
            const auto vel = float(66 + (bar * 7 + n * 9 + version * 5) % 45) / 127.f;
            const auto lift = float(version == 0   ? 12 + n * 3
                                    : version == 1 ? 108 + (n % 3) * 8
                                    : version == 2 ? 48 + (n % 4) * 13
                                                   : 124 - n * 4) /
                              127.f;
            t.notes.push_back({pitch, beat, len, vel, channel, lift});
            t.controls.push_back({MidiControlType::cc, channel, 74, 37 + (n * 13 + version * 11) % 77, beat});
            t.controls.push_back(
                {MidiControlType::channelPressure, channel, 0, 32 + (bar * 7 + n * 9) % 71, beat + .09375});
            if (n == 3)
            {
                t.controls.push_back(
                    {MidiControlType::pitchBend, channel, 0, version == 2 ? 9060 : 8040, beat + .125});
                t.controls.push_back({MidiControlType::pitchBend, channel, 0, 8192, beat + .25});
            }
        }
    }
    // A held damper across the first splice makes the outgoing pedal reset audible.
    if (version == 0)
    {
        t.controls.push_back({MidiControlType::cc, 2, 64, 127, 3.25});
        t.controls.push_back({MidiControlType::cc, 2, 64, 0, 4.5});
    }
    std::stable_sort(t.controls.begin(), t.controls.end(),
                     [](const auto &a, const auto &b) { return a.beat < b.beat; });
    return t;
}
} // namespace
Result applyPhrasingEdit(Session &s)
{
    using namespace juce;
    if (s.tracks.empty() || s.tracks[0].clips.size() != 4)
        return Result::fail("The Glass Current source performance is unavailable.");
    s.name = "Glass Current - Night takes";
    s.cycleMidiTakes = true;
    s.loopStart = 8;
    s.loopEnd = 24;
    auto &track = s.tracks[0];
    track.name = "Felt lead";
    track.pan = -.05f;
    auto synth = createBuiltin("vector");
    if (!synth)
        return Result::fail("Vector Poly is unavailable.");
    int patch = 0;
    while (patch < synth->getNumPrograms() && synth->getProgramName(patch) != "Touch / Felt release")
        ++patch;
    if (patch == synth->getNumPrograms())
        return Result::fail("The Felt release patch is unavailable.");
    synth->setCurrentProgram(patch);
    MemoryBlock state;
    synth->getStateInformation(state);
    track.instrumentPlugin.state = state.toBase64Encoding();
    Clip comp;
    comp.beat = 8;
    comp.length = 16;
    comp.name = "Night takes";
    comp.midiTicksPerQuarter = 960;
    std::array<String, 4> ids;
    for (int i = 0; i < 4; ++i)
    {
        auto take = performance(i);
        if (auto r = storeMidi(s.folder.getChildFile(take.file), s, take); r.failed())
            return r;
        if (i == 0)
        {
            comp.file = take.file;
            comp.notes = take.notes;
            comp.controls = take.controls;
            if (auto r = midiComp::create(comp, take.name); r.failed())
                return r;
            auto &first = comp.midiComp.takes.front();
            first.sourceTrack = 1;
            first.sourceStartBeat = 8;
            ids[0] = first.id;
        }
        else if (auto r = midiComp::addTake(comp, std::move(take), &ids[size_t(i)]); r.failed())
            return r;
    }
    for (const auto &part :
         std::array<std::tuple<int, double, double>, 3>{{{1, 4., 8.}, {2, 8., 14.}, {3, 14., 16.}}})
        if (auto r = midiComp::selectRange(comp, ids[size_t(std::get<0>(part))], std::get<1>(part),
                                           std::get<2>(part));
            r.failed())
            return r;
    track.clips.erase(track.clips.begin() + 2);
    track.clips[1] = std::move(comp);
    for (int i = 0; i < 3; ++i)
    {
        auto alt = s;
        if (auto r = midiComp::selectWhole(alt.tracks[0].clips[1], ids[size_t(i)]); r.failed())
            return r;
        if (auto r = saveSessionSnapshot(alt, s.folder.getChildFile(names[i] + ".undercut")); r.failed())
            return r;
    }
    auto dry = s;
    auto find = [&](const String &id) -> RangedAudioParameter *
    {
        for (auto *param : synth->getParameters())
            if (auto *ranged = dynamic_cast<RangedAudioParameter *>(param);
                ranged && ranged->getParameterID() == id)
                return ranged;
        return nullptr;
    };
    auto *amp = find("liftAmp");
    auto *filt = find("liftFilter");
    if (!amp || !filt)
        return Result::fail("Key-lift controls are missing.");
    amp->setValueNotifyingHost(amp->convertTo0to1(0));
    filt->setValueNotifyingHost(filt->convertTo0to1(0));
    synth->getStateInformation(state);
    dry.tracks[0].instrumentPlugin.state = state.toBase64Encoding();
    if (auto r = saveSessionSnapshot(dry, s.folder.getChildFile("Fixed release.undercut")); r.failed())
        return r;
    return exportMidi(s, 0, s.folder.getChildFile("Sources/MIDI/Felt lead - comp.mid"));
}
} // namespace studio
