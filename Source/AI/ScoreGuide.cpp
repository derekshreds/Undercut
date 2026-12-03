#include "ScoreGuide.h"
#include "../Model/MidiHarmony.h"
#include "../Model/Timeline.h"
#include "../Model/SectionMarkers.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace studio::lyria
{
namespace
{
using namespace juce;
String decimal(double x)
{
    if (std::abs(x - std::round(x)) < .0004)
        return String(int64(std::llround(x)));
    return String(x, 3).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
}
String pitch(int n)
{
    return MidiMessage::getMidiNoteName(n, true, true, 4);
}
String shortName(String name)
{
    return name.replaceCharacters("\r\n", "  ").trim().substring(0, 80);
}
struct DescribedNote
{
    int pitch, velocity;
    double length;
    bool held;
};
struct Onset
{
    std::vector<DescribedNote> notes;
    int voices = 0;
};
struct Extent
{
    int lo = 20000, hi = -1;
    void add(int v)
    {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    String range(int centre = 0) const
    {
        return lo == hi ? String(lo - centre) : String(lo - centre) + " to " + String(hi - centre);
    }
};
using midiHarmony::chordSuffix;
String chord(const std::set<int> &pitches)
{
    if (pitches.size() < 3) return {};
    const int root = *pitches.begin();
    int mask = 0;
    for (int n : pitches) mask |= 1 << ((n - root + 120) % 12);
    if (const auto* suffix = chordSuffix(mask)) return MidiMessage::getMidiNoteName(root, true, false, 4) + suffix;
    return {};
}
struct VoiceGuide
{
    int noteCount = 0, low = 128, high = -1, maxGroups = 24;
    std::set<int> channels;
    std::map<int64, Onset> groups;
    std::map<int, Extent> cc;
    Extent bend, pressure, poly;
    struct VoicingProbe { double beat; int bar; std::set<int> notes; };
    std::vector<VoicingProbe> sounding;
    void setBars(Range<double> region,const ConductorMap& clock)
    {
        const int first=clock.barAt(region.getStart());
        for(int bar=first;bar<first+8 && clock.barStart(bar)<region.getEnd();++bar)
        {
            const auto span=region.getIntersectionWith({clock.barStart(bar),clock.barStart(bar+1)});
            for(int i=0;i<4;++i)sounding.push_back({span.getStart()+(i+.5)*span.getLength()/4.,bar,{}});
        }
    }
    void add(const Clip &c, Range<double> region)
    {
        if (!region.intersects({c.beat, c.beat + c.length}))
            return;
        for (const auto &n : c.notes)
        {
            if (n.pitch < 0 || n.pitch > 127 || n.velocity <= 0 || n.length <= 0)
                continue;
            const double start = c.beat + std::max(0., n.beat),
                         end = c.beat + std::min(c.length, n.beat + n.length);
            const auto visible = region.getIntersectionWith({start, end});
            if (visible.isEmpty())
                continue;
            ++noteCount;
            channels.insert(n.channel);
            low = std::min(low, n.pitch);
            high = std::max(high, n.pitch);
            const auto beat = visible.getStart() - region.getStart();
            auto &group = groups[std::llround(beat * 960.)];
            ++group.voices;
            if (group.notes.size() < 8)
                group.notes.push_back(
                    {n.pitch, roundToInt(n.velocity * 127), visible.getLength(), start < region.getStart()});
            if (int(groups.size()) > maxGroups)
                groups.erase(std::prev(groups.end()));
            for(auto& probe:sounding)if(visible.contains(probe.beat))probe.notes.insert(n.pitch);
        }
        // Keep the last control value before section start, plus the values played inside it.
        std::map<std::tuple<int, MidiControlType, int>, MidiControl> prior;
        auto observe = [&](const MidiControl &e) {
            switch (e.type)
            {
            case MidiControlType::cc:
                cc[e.number].add(e.value);
                break;
            case MidiControlType::pitchBend:
                bend.add(e.value);
                break;
            case MidiControlType::channelPressure:
                pressure.add(e.value);
                break;
            case MidiControlType::polyPressure:
                poly.add(e.value);
                break;
            }
        };
        for (const auto &e : c.controls)
        {
            if (e.beat < 0 || e.beat >= c.length || c.beat + e.beat >= region.getEnd())
                continue;
            if (c.beat + e.beat >= region.getStart())
                observe(e);
            else
            {
                const auto key = std::make_tuple(e.channel, e.type, e.number);
                auto i = prior.find(key);
                if (i == prior.end() || e.beat >= i->second.beat)
                    prior[key] = e;
            }
        }
        for (const auto &item : prior)
            observe(item.second);
    }
    String describe(const Track &t, int allowance, const ConductorMap* timing = nullptr, double targetStart = 0.) const
    {
        StringArray channelNames;
        for (int ch : channels)
            channelNames.add(String(ch));
        String out = shortName(t.name) + " (" + String(noteCount) + (noteCount == 1 ? " note" : " notes") +
                     ", range " + pitch(low) + " to " + pitch(high) + ", MIDI channels " +
                     channelNames.joinIntoString(", ") + ").\n";
        StringArray harmony;
        for(size_t first=0;first<sounding.size();)
        {
            const int bar=sounding[first].bar;
            String best;size_t voices=0;
            while(first<sounding.size() && sounding[first].bar==bar)
            {
                const auto& notes=sounding[first++].notes;
                const auto name=chord(notes);
                if(name.isNotEmpty() && notes.size()>voices){best=name;voices=notes.size();}
            }
            if(best.isNotEmpty())harmony.add("bar "+String(bar+1)+" "+best);
        }
        if (!harmony.isEmpty())
            out += "Voicings by bar  |  " + harmony.joinIntoString(", ") + ".\n";
        StringArray controls;
        for (const auto &item : cc)
        {
            String n;
            switch (item.first)
            {
            case 1:
                n = "mod wheel";
                break;
            case 11:
                n = "expression";
                break;
            case 64:
                n = "sustain pedal";
                break;
            case 66:
                n = "sostenuto pedal";
                break;
            case 74:
                n = "timbre (CC74)";
                break;
            default:
                if (item.first >= 120 || controls.size() >= 8)
                    continue;
                n = "CC" + String(item.first);
                break;
            }
            controls.add(n + " " + item.second.range());
        }
        if (bend.hi >= 0)
            controls.add("pitch bend " + bend.range(8192) + " from center (14-bit)");
        if (pressure.hi >= 0)
            controls.add("channel pressure " + pressure.range());
        if (poly.hi >= 0)
            controls.add("key pressure " + poly.range());
        if (!controls.isEmpty())
            out += "Controller ranges  |  " + controls.joinIntoString(", ") + ".\n";
        int shown = 0;
        String body;
        for (const auto &timed : groups)
        {
            auto notes = timed.second.notes;
            std::stable_sort(notes.begin(), notes.end(), [](auto a, auto b) { return a.pitch < b.pitch; });
            StringArray values;
            for (const auto &n : notes)
                values.add(pitch(n.pitch) + "/" + decimal(n.length) + "@" + String(n.velocity) +
                           (n.held ? " held" : ""));
            if (timed.second.voices > int(notes.size()))
                values.add("+" + String(timed.second.voices - int(notes.size())) + " voices");
            const auto beat = timed.first / 960.;
            auto entry = decimal(beat);
            if (timing) entry += " @ " + timeline::clockText(timing->secondsBetween(targetStart, targetStart + beat));
            entry += " [" + values.joinIntoString(" ") + "]";
            if (out.length() + body.length() + entry.length() + 60 > allowance)
                break;
            body += (body.isEmpty() ? "" : "; ") + entry;
            shown += int(notes.size());
        }
        out += "Onsets  |  " + body;
        if (shown < noteCount)
            out += " (excerpt; " + String(shown) + " of " + String(noteCount) + " notes shown)";
        return out + ".";
    }
};
String buildGuide(const Session &s, int trackIndex, int clipIndex, bool loop,const SongSection* named)
{
    const Track *selected = nullptr;
    const Clip *clip = nullptr;
    const ConductorMap clock(s);
    auto region = timeline::bounds(s, true,clock);
    if(named)region=sectionMarkers::range(s,named->id);
    else if (!loop)
    {
        if (!juce::isPositiveAndBelow(trackIndex, int(s.tracks.size())))
            return {};
        selected = &s.tracks[size_t(trackIndex)];
        if (selected->type != "midi" || !juce::isPositiveAndBelow(clipIndex, int(selected->clips.size())))
            return {};
        clip = &selected->clips[size_t(clipIndex)];
        region = {clip->beat, clip->beat + clip->length};
    }
    if (region.isEmpty() || !std::isfinite(s.bpm) || s.bpm <= 0)
        return {};
    std::vector<std::pair<const Track *, VoiceGuide>> parts;
    int extra = 0;
    for (const auto &t : s.tracks)
    {
        if (t.type != "midi" || (loop ? t.mute : &t != selected))
            continue;
        VoiceGuide voice;voice.setBars(region,clock);
        voice.maxGroups = loop ? 24 : 48;
        if (clip)
            voice.add(*clip, region);
        else
            for (const auto &c : t.clips)
                voice.add(c, region);
        if (voice.noteCount == 0)
            continue;
        if (parts.size() < 8)
            parts.emplace_back(&t, std::move(voice));
        else
            ++extra;
    }
    if (parts.empty())
        return {};
    juce::String out = "MIDI score guide for " + shortName(s.name) + " / " +
                       (named?shortName(named->name):loop ? juce::String("loop") : shortName(clip->name)) + ".\n";
    const auto begin=region.getStart(),end=region.getEnd();
    StringArray names;
    for (size_t i=0;i<s.sections.size();++i)
    {
        const auto& section=s.sections[i];
        const double next=i+1<s.sections.size()?s.sections[i+1].beat:clock.barStart(s.bars);
        if (section.beat>=end || next<=begin)continue;
        if (names.size()==8) {names.add(String::fromUTF8("…")); break;}
        names.add(shortName(section.name)+" at beat "+decimal(jmax(0.,section.beat-begin)));
    }
    if(!names.isEmpty())out+="Song sections  |  "+names.joinIntoString(", ")+".\n";
    const auto meter=clock.meterAt(begin);
    out += decimal(clock.tempoAt(begin)) + " BPM, "+String(meter.numerator)+"/"+String(meter.denominator)+", " + decimal(region.getLength()) + " quarter-note beats (" +
           decimal(clock.secondsBetween(begin,end)) +
           " s). Beat 0 is the section start. Note entries give onset [pitch/key-down duration@velocity], "
           "with C4 = MIDI 60.\n";
    std::vector<std::pair<double, String>> changes;
    double cursor = begin;
    for (int n = 0; n < 17 && cursor < end; ++n)
    {
        const auto next = std::min(clock.nextTempoBeat(cursor), end);
        if (clock.isRampingAt(cursor))
            changes.emplace_back(cursor, "ramp " + decimal(clock.tempoAt(cursor)) + " to " +
                                             decimal(clock.tempoBefore(next)) +
                                             " BPM from beat " + decimal(cursor - begin) + " to " +
                                             decimal(next - begin));
        if (next >= end)
            break;
        if (!clock.isRampingAt(cursor))
            changes.emplace_back(next,
                                 decimal(clock.tempoAt(next)) + " BPM at beat " + decimal(next - begin));
        cursor = next;
    }
    cursor = begin;
    for (int n = 0; n < 17; ++n)
    {
        cursor = clock.nextMeterBeat(cursor);
        if (cursor >= end)
            break;
        const auto m = clock.meterAt(cursor);
        changes.emplace_back(cursor, String(m.numerator) + "/" + String(m.denominator) + " at beat " +
                                         decimal(cursor - begin));
    }
    std::stable_sort(changes.begin(), changes.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    if (!changes.empty())
    {
        StringArray timing;
        for (size_t i = 0; i < std::min<size_t>(16, changes.size()); ++i)
            timing.add(changes[i].second);
        out += "Conductor changes  |  " + timing.joinIntoString(", ") +
               (changes.size() > 16 ? " (excerpt).\n" : ".\n");
    }
    const int allowance = (maxScoreCharacters - out.length() - 90) / int(parts.size());
    for (const auto &part : parts)
        out += "\n" + part.second.describe(*part.first, allowance) + "\n";
    if (extra > 0)
        out += "\n" + juce::String(extra) + " further MIDI tracks omitted from this excerpt.";
    return out.trim().substring(0, maxScoreCharacters);
}
} // namespace
juce::String scoreGuide(const Session& s,int track,int clip,bool loop)
{
    return buildGuide(s,track,clip,loop,nullptr);
}
juce::String sectionScoreGuide(const Session& s,const juce::String& id)
{
    const auto found=std::find_if(s.sections.begin(),s.sections.end(),[&](const auto& mark){return mark.id==id;});
    return found==s.sections.end()?juce::String{}:buildGuide(s,-1,-1,true,&*found);
}

Result partScoreGuide(const Session& session, Range<double> target, const String& trackId,
                      const String& clipId, PartScoreDraft& result)
{
    if (auto r = validateConductor(session); r.failed()) return r;
    const ConductorMap clock(session);
    if (target.isEmpty() || !std::isfinite(target.getStart()) || !std::isfinite(target.getEnd()) ||
        target.getStart() < 0. || target.getEnd() > clock.barStart(session.bars))
        return Result::fail("The score needs a valid interval inside the instrument part's project range.");
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& channel) {
        return channel.id == trackId && channel.type == "midi";
    });
    if (track == session.tracks.end()) return Result::fail("Select a MIDI clip from the part's intended guide track.");
    if (clipId.isNotEmpty() && std::none_of(track->clips.begin(), track->clips.end(),
                                         [&](const auto& clip) { return clip.id == clipId; }))
        return Result::fail("The linked MIDI clip is no longer available.");
    VoiceGuide voice;
    voice.setBars(target, clock);
    voice.maxGroups = 192;
    MemoryOutputStream evidence;
    evidence.writeString(trackId);
    evidence.writeString(clipId);
    evidence.writeDouble(target.getStart());
    evidence.writeDouble(target.getEnd());
    evidence.writeDouble(session.bpm);
    evidence.writeString(JSON::toString(conductorSettings(session), true, 17));
    for (const auto& clip : track->clips)
    {
        if ((clipId.isNotEmpty() && clip.id != clipId) || !target.intersects({clip.beat, clip.beat + clip.length}))
            continue;
        voice.add(clip, target);
        evidence.writeString(clip.id);
        evidence.writeDouble(clip.beat);
        evidence.writeDouble(clip.length);
        for (const auto& note : clip.notes)
        {
            if (!std::isfinite(note.beat) || !std::isfinite(note.length) || note.length <= 0.) continue;
            const auto from = clip.beat + std::max(0., note.beat), to = clip.beat + std::min(clip.length, note.beat + note.length);
            if (from >= to || !Range<double>(from, to).intersects(target)) continue;
            evidence.writeInt(note.pitch);
            evidence.writeDouble(note.beat);
            evidence.writeDouble(note.length);
            evidence.writeFloat(note.velocity);
            evidence.writeFloat(note.releaseVelocity);
            evidence.writeInt(note.channel);
            evidence.writeBool(note.pedalCarry);
            evidence.writeDouble(note.soundingLimit);
            evidence.writeBool(note.sostenutoCapture);
        }
        for (const auto& control : clip.controls)
        {
            evidence.writeDouble(control.beat);
            evidence.writeInt(control.channel);
            evidence.writeInt(int(control.type));
            evidence.writeInt(control.number);
            evidence.writeInt(control.value);
        }
    }
    if (voice.noteCount == 0)
        return Result::fail("The selected MIDI has no written notes inside this part's target range.");
    String text = "Use the producer's written pitches, note lengths and rhythmic spacing as direction for this one part. "
                  "Keep the gaps between the written notes, including any pickup or ending space.\n";
    text += "Quarter-note offsets and elapsed time start at target In. The target is " + decimal(target.getLength()) +
            " quarter notes / " + decimal(clock.secondsBetween(target.getStart(), target.getEnd())) +
            " seconds. Note entries show beat @ elapsed [pitch/key-down length@velocity]; C4 is MIDI 60.\n";
    text += voice.describe(*track, maxScoreCharacters - text.length(), &clock, target.getStart());
    result = {text.substring(0, maxScoreCharacters), {trackId, clipId, SHA256(evidence.getData(), evidence.getDataSize()).toHexString()}};
    return Result::ok();
}

namespace
{
struct HarmonyRegion { String id, name; Range<double> beats; };
struct PitchEvent { double beat; int note, delta; };

String pitchClass(int note) { return MidiMessage::getMidiNoteName(note % 12 + 60, true, false, 4); }
String voicing(const std::array<int, 128>& notes)
{
    int bass = -1, classes = 0;
    for (int n = 0; n < int(notes.size()); ++n)
        if (notes[size_t(n)] > 0)
        {
            if (bass < 0) bass = n;
            classes |= 1 << (n % 12);
        }
    if (bass < 0) return {};
    StringArray written, symbols;
    for (int root = 0; root < 12; ++root)
    {
        if ((classes & (1 << root)) == 0) continue;
        written.add(pitchClass(root));
        const int rotation = ((classes >> root) | (classes << (12 - root))) & 4095;
        if (const auto* suffix = chordSuffix(rotation))
        {
            auto symbol = pitchClass(root) + suffix;
            if (root != bass % 12) symbol += "/" + pitchClass(bass);
            symbols.add(symbol);
        }
    }
    const auto pitches = written.joinIntoString(" ");
    if (symbols.isEmpty()) return "Notes " + pitches + " (bass " + pitch(bass) + ")";
    return symbols.joinIntoString(" or ") + " [" + pitches + ", bass " + pitch(bass) + "]";
}

var regionEvidence(const HarmonyRegion& region, const ConductorMap& clock, double first, int changes)
{
    auto data = std::make_unique<DynamicObject>();
    const auto meter = clock.meterAt(region.beats.getStart());
    data->setProperty("sectionId", region.id);
    data->setProperty("name", region.name);
    data->setProperty("startBeat", region.beats.getStart());
    data->setProperty("endBeat", region.beats.getEnd());
    data->setProperty("startSeconds", clock.secondsBetween(first, region.beats.getStart()));
    data->setProperty("endSeconds", clock.secondsBetween(first, region.beats.getEnd()));
    data->setProperty("bpmAtStart", clock.tempoAt(region.beats.getStart()));
    data->setProperty("meterNumerator", meter.numerator);
    data->setProperty("meterDenominator", meter.denominator);
    data->setProperty("changes", changes);
    return var(data.release());
}
} // namespace

Result harmonyGuide(const Session& session, const String& trackId, const String& clipId,
                    const String& sectionId, HarmonyGuide& output)
{
    if (auto r = validateConductor(session); r.failed()) return r;
    if (auto r = sectionMarkers::validate(session); r.failed()) return r;
    const ConductorMap clock(session);
    const bool selected = trackId.isNotEmpty() && clipId.isNotEmpty();
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& t) {
        return selected && t.type == "midi" && t.id == trackId;
    });
    const Clip* clip = nullptr;
    auto window = timeline::bounds(session, false, clock);
    if (selected)
    {
        if (track == session.tracks.end()) return Result::fail("Select a MIDI clip for the harmony guide.");
        const auto item = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& c) { return c.id == clipId; });
        if (item == track->clips.end()) return Result::fail("The selected MIDI clip is unavailable.");
        clip = &*item;
        window = {clip->beat, clip->beat + clip->length};
    }
    std::vector<HarmonyRegion> regions;
    for (size_t i = 0; i < session.sections.size(); ++i)
    {
        const auto& marker = session.sections[i];
        if (sectionId.isNotEmpty() && marker.id != sectionId) continue;
        const auto end = i + 1 < session.sections.size() ? session.sections[i + 1].beat : clock.barStart(session.bars);
        const auto span = window.getIntersectionWith({marker.beat, end});
        if (!span.isEmpty()) regions.push_back({marker.id, shortName(marker.name), span});
    }
    if (clip && (regions.empty() || regions.front().beats.getStart() > window.getStart()))
    {
        const auto end = regions.empty() ? window.getEnd() : regions.front().beats.getStart();
        regions.insert(regions.begin(), {{}, shortName(clip->name), {window.getStart(), end}});
    }
    if (regions.empty()) return Result::fail("Choose a named section inside Song In and Out, or select a MIDI clip.");

    const Range<double> scope(regions.front().beats.getStart(), regions.back().beats.getEnd());
    std::vector<PitchEvent> events;
    Array<var> sources;
    MemoryOutputStream fingerprint;
    fingerprint.writeDouble(session.bpm);
    fingerprint.writeString(JSON::toString(conductorSettings(session), true, 17));
    auto collect = [&](const Track& channel, const Clip& material) {
        const auto previous = events.size();
        for (const auto& n : material.notes)
        {
            if (n.pitch < 0 || n.pitch > 127 || !(n.velocity > 0.) || !(n.length > 0.) ||
                !std::isfinite(n.beat) || !std::isfinite(n.length) || (!selected && n.channel == 10)) continue;
            const double from = std::max(scope.getStart(), material.beat + std::max(0., n.beat));
            const double to = std::min(scope.getEnd(), material.beat + std::min(material.length, n.beat + n.length));
            if (!(from < to)) continue;
            events.push_back({from, n.pitch, 1});
            events.push_back({to, n.pitch, -1});
        }
        if (events.size() == previous) return;
        auto source = std::make_unique<DynamicObject>();
        source->setProperty("trackId", channel.id);
        source->setProperty("clipId", material.id);
        sources.add(var(source.release()));
        fingerprint.writeString(channel.id);
        fingerprint.writeString(material.id);
        for (size_t i = previous; i < events.size(); ++i)
        {
            fingerprint.writeDouble(events[i].beat);
            fingerprint.writeInt(events[i].note);
            fingerprint.writeInt(events[i].delta);
        }
    };
    if (clip) collect(*track, *clip);
    else for (const auto& channel : session.tracks)
        if (channel.type == "midi" && !channel.mute)
            for (const auto& material : channel.clips) collect(channel, material);
    if (events.empty()) return Result::fail("There are no pitched MIDI notes in the chosen range.");
    std::sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });

    const auto time = [&](double beat) { return timeline::clockText(clock.secondsBetween(scope.getStart(), beat)); };
    String text = "Use these written MIDI voicings as harmony direction. Times are elapsed from the start of this guide.\n";
    const auto allowance = std::max(140, (maxHarmonyCharacters - text.length() - 100) / int(regions.size()));
    Array<var> timing;
    std::array<int, 128> active{};
    size_t now = 0;
    auto advance = [&](double beat) {
        while (now < events.size() && events[now].beat <= beat + 1.e-10)
        {
            active[size_t(events[now].note)] += events[now].delta;
            ++now;
        }
    };
    for (const auto& region : regions)
    {
        String lines, previous;
        int changes = 0, omitted = 0;
        double begin = region.beats.getStart();
        auto flush = [&](double end) {
            if (previous.isEmpty() || end <= begin) return;
            ++changes;
            const auto line = time(begin) + " to " + time(end) + "   " + previous + "\n";
            if (lines.isEmpty() || lines.length() + line.length() <= allowance - 95) lines += line;
            else ++omitted;
        };
        for (double beat = region.beats.getStart(); beat < region.beats.getEnd();)
        {
            advance(beat);
            const auto name = voicing(active);
            if (name != previous)
            {
                flush(beat);
                begin = beat;
                previous = name;
            }
            beat = now == events.size() ? region.beats.getEnd() : std::min(region.beats.getEnd(), events[now].beat);
        }
        flush(region.beats.getEnd());
        auto paragraph = "\n" + (region.name.isEmpty() ? String("Selected MIDI") : region.name) + "  " +
                         time(region.beats.getStart()) + " to " + time(region.beats.getEnd()) + "\n" + lines;
        if (changes == 0) paragraph += "No pitched MIDI written here.\n";
        if (omitted > 0) paragraph += String(omitted) + " further voicings omitted for length.\n";
        if (text.length() + paragraph.length() > maxHarmonyCharacters - 70)
        {
            text += "\nFurther sections omitted for length.";
            break;
        }
        text += paragraph;
        timing.add(regionEvidence(region, clock, scope.getStart(), changes));
    }
    auto evidence = std::make_unique<DynamicObject>();
    evidence->setProperty("version", 1);
    evidence->setProperty("scope", selected ? "selected MIDI clip" : sectionId.isEmpty() ? "song sections" : "named section");
    evidence->setProperty("sections", timing);
    evidence->setProperty("sources", sources);
    evidence->setProperty("sourceSHA256", SHA256(fingerprint.getData(), fingerprint.getDataSize()).toHexString());
    output = {text.trim(), var(evidence.release())};
    return Result::ok();
}

var encodeHarmonyGuide(const HarmonyGuide& guide)
{
    auto data = std::make_unique<DynamicObject>();
    data->setProperty("text", guide.text.substring(0, maxHarmonyCharacters));
    if (guide.evidence.isObject()) data->setProperty("evidence", guide.evidence);
    return var(data.release());
}

HarmonyGuide decodeHarmonyGuide(const var& doc)
{
    HarmonyGuide guide;
    if (!doc["text"].isString()) return guide;
    guide.text = doc["text"].toString().substring(0, maxHarmonyCharacters);
    const auto evidence = doc["evidence"];
    const auto hash = evidence["sourceSHA256"].toString();
    if (evidence.isObject() && int(evidence["version"]) == 1 && evidence["sections"].isArray() && evidence["sources"].isArray() &&
        hash.length() == 64 && hash.containsOnly("0123456789abcdef")) guide.evidence = evidence;
    return guide;
}
} // namespace studio::lyria
