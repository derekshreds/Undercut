#include "MidiFiles.h"
#include "MidiComp.h"
#include "SectionMidi.h"
#include "MidiTakeFiles.h"
#include <juce_cryptography/juce_cryptography.h>
#include "MidiExpression.h"
#include "MidiConductor.h"
#include "Timeline.h"
#include "PublishFile.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <deque>
#include <map>
#include <set>

namespace studio
{
namespace
{
constexpr int exportResolution = 960;
juce::Result storeOriginal(const juce::File &project, const juce::File &source, juce::String &relative)
{
    const auto folder = project.getChildFile("Sources/MIDI");
    if (auto result = folder.createDirectory(); result.failed())
        return result;
    const auto destination =
        source.isAChildOf(folder)
            ? source
            : folder.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension());
    if (source != destination)
    {
        juce::TemporaryFile temporary(destination);
        if (!source.copyFileTo(temporary.getFile()) || !publishNewFile(temporary.getFile(), destination))
            return juce::Result::fail("Could not copy the original MIDI file into the project.");
    }
    relative = destination.getRelativePathFrom(project).replaceCharacter('\\', '/');
    return juce::Result::ok();
}
} // namespace

static juce::Result decodePerformances(const Session &session, const juce::File &source, const juce::MidiFile &file,
                                    double startBeat,bool allowEmpty,std::vector<Track>& imported,
                                    double& lastBeat,std::vector<int>* fileTrackIds=nullptr)
{
    const ConductorMap map(session);
    const auto division = file.getTimeFormat();
    const auto tickSeconds = midiClock::secondsPerSmpteTick(division);
    if (division == 0 || (division < 0 && tickSeconds <= 0))
        return juce::Result::fail("Unsupported MIDI time division.");
    const double scale = division > 0 ? 1. / division : 0.;
    auto beatAtTick = [&](double tick) {
        return division > 0 ? tick * scale : map.beatAfterSeconds(startBeat, tick * tickSeconds) - startBeat;
    };
    if (!std::isfinite(startBeat))
        return juce::Result::fail("Invalid MIDI insertion position.");
    startBeat = std::max(0.0, startBeat);
    lastBeat = startBeat;
    for (int i = 0; i < file.getNumTracks(); ++i)
    {
        const auto &sequence = *file.getTrack(i);
        std::array<std::array<std::vector<size_t>, 128>, 16> held;
        Clip clip;
        clip.beat = startBeat;
        clip.midiTicksPerQuarter = std::max(0, (int)file.getTimeFormat());
        clip.length = 1. / exportResolution;
        juce::String title;
        for (const auto *event : sequence)
        {
            const auto &m = event->message;
            const auto beat = std::max(0., beatAtTick(m.getTimeStamp()));
            clip.length = std::max(clip.length, beat);
            if (m.isTrackNameEvent() && title.isEmpty())
                title = m.getTextFromTextMetaEvent().trim();
            const int ch = m.getChannel();
            if (ch < 1 || ch > 16)
                continue;
            if (m.isNoteOn())
            {
                held[(size_t)ch - 1][(size_t)m.getNoteNumber()].push_back(clip.notes.size());
                clip.notes.push_back({m.getNoteNumber(), beat, 0., m.getFloatVelocity(), ch});
            }
            else if (m.isNoteOff())
            {
                auto &playing = held[(size_t)ch - 1][(size_t)m.getNoteNumber()];
                if (!playing.empty())
                {
                    auto &n = clip.notes[playing.front()];
                    n.length = std::max(division > 0 ? scale : beatAtTick(m.getTimeStamp() + 1) - beat,
                                        beat - n.beat);
                    n.releaseVelocity = m.getFloatVelocity();
                    playing.erase(playing.begin());
                }
            }
            else if (auto control = readMidiControl(m, beat))
            {
                clip.controls.push_back(*control);
                if (m.isAllSoundOff() || m.isAllNotesOff())
                    for (auto &group : held[(size_t)ch - 1])
                    {
                        for (auto i : group)
                            clip.notes[i].length =
                                std::max(division > 0 ? scale : beatAtTick(m.getTimeStamp() + 1) - beat,
                                         beat - clip.notes[i].beat);
                        group.clear();
                    }
            }
        }
        if (clip.notes.empty() && clip.controls.empty())
            continue;
        for (auto &note : clip.notes)
        {
            if (note.length <= 0)
                note.length =
                    std::max(division > 0 ? scale
                                          : map.beatAfterSeconds(startBeat + clip.length, tickSeconds) -
                                                startBeat - clip.length,
                             clip.length - note.beat);
            clip.length = std::max(clip.length, note.beat + note.length);
        }
        if (title.isEmpty())
        {
            title = source.getFileNameWithoutExtension();
            if (file.getNumTracks() > 1)
                title += " " + juce::String(i + 1);
        }
        clip.name = title;
        auto track = makeTrack("midi", title, (int)(session.tracks.size() + imported.size()));
        lastBeat = std::max(lastBeat, clip.beat + clip.length);
        track.clips.push_back(std::move(clip));
        imported.push_back(std::move(track));
        if(fileTrackIds)fileTrackIds->push_back(i);
    }
    if (imported.empty() && !allowEmpty)
        return juce::Result::fail("This MIDI file contains no supported performance events.");
    if (lastBeat > map.barStart(maxProjectBars))
        return juce::Result::fail("This import exceeds the session length limit.");
    return juce::Result::ok();
}
static juce::Result importPerformance(Session &session,const juce::File& source,const juce::MidiFile& file,
                                      double startBeat,bool allowEmpty)
{
    std::vector<Track> imported;double lastBeat=0;
    if(auto r=decodePerformances(session,source,file,startBeat,allowEmpty,imported,lastBeat);r.failed())return r;
    const ConductorMap map(session);
    juce::String relative;
    if (auto result = storeOriginal(session.folder, source, relative); result.failed())
        return result;
    for (auto &track : imported)
    {
        track.clips.front().file = relative;
        session.tracks.push_back(std::move(track));
    }
    session.bars = std::max(session.bars, map.barsForEnd(lastBeat));
    return juce::Result::ok();
}

juce::Result collectMidiTakeFile(const Session& session,const juce::File& source,double clipBeat,std::vector<MidiTake>& out)
{
    using namespace juce;
    if(!source.existsAsFile())return Result::fail("Choose a MIDI performance to collect.");
    const auto sources=session.folder.getChildFile("Sources"),midi=sources.getChildFile("MIDI"),takes=midi.getChildFile("Takes");
    if(sources.isSymbolicLink()||midi.isSymbolicLink()||takes.isSymbolicLink())return Result::fail("Choose a project-local MIDI source folder.");
    if(auto r=takes.createDirectory();r.failed())return r;
    TemporaryFile pending(takes.getChildFile("take.mid"));
    if(!source.copyFileTo(pending.getFile()))return Result::fail("Could not collect the MIDI file.");
    MidiFile midiFile;
    {
        FileInputStream stream(pending.getFile());
        if(!stream.openedOk()||!midiFile.readFrom(stream,false))return Result::fail("Could not read the MIDI performance.");
    }
    std::vector<Track> parsed;std::vector<int> indices;double end=0;
    if(auto r=decodePerformances(session,source,midiFile,clipBeat,false,parsed,end,&indices);r.failed())return r;
    const auto hash=SHA256(pending.getFile()).toHexString();
    const auto stem=File::createLegalFileName(source.getFileNameWithoutExtension()).substring(0,70);
    const bool alreadyCollected=source.getParentDirectory()==takes && !source.isSymbolicLink() &&
        source.getFileNameWithoutExtension().endsWith(" - "+hash.substring(0,16));
    const auto dest=alreadyCollected?source:takes.getChildFile(stem+" - "+hash.substring(0,16)+".mid");
    if(!dest.exists() && !publishNewFile(pending.getFile(),dest) && !dest.existsAsFile())
        return Result::fail("Could not publish the original MIDI performance.");
    if(dest.isSymbolicLink() || !dest.existsAsFile() || SHA256(dest).toHexString()!=hash)
        return Result::fail("A different file already occupies this MIDI take path.");
    std::vector<MidiTake> next;
    for(size_t i=0;i<parsed.size();++i)
    {
        auto& c=parsed[i].clips.front();MidiTake t;t.name=c.name;t.length=c.length;t.file=dest.getRelativePathFrom(session.folder).replaceCharacter('\\','/');
        t.notes=std::move(c.notes);t.controls=std::move(c.controls);t.ticksPerQuarter=c.midiTicksPerQuarter;t.sourceTrack=indices[i];
        next.push_back(std::move(t));
    }
    out=std::move(next);return Result::ok();
}
juce::Result importMidi(Session &s, const juce::File &source, double startBeat)
{
    juce::FileInputStream input(source);
    juce::MidiFile file;
    if (!input.openedOk() || !file.readFrom(input, false))
        return juce::Result::fail("Cannot read MIDI file " + source.getFileName() + ".");
    return importPerformance(s, source, file, startBeat, false);
}

juce::Result prepareMidiFileImport(const Session& session, const juce::File& source, double beat, MidiFileImport& ready)
{
    using namespace juce;
    MidiFileImport input;
    input.source = source;
    if (!std::isfinite(beat) || beat < 0. || !source.loadFileAsData(input.bytes))
        return Result::fail("Cannot read MIDI file " + source.getFileName() + ".");
    MemoryInputStream stream(input.bytes, false);
    MidiFile file;
    if (!file.readFrom(stream, false))
        return Result::fail("Cannot read MIDI file " + source.getFileName() + ".");
    double end = beat;
    if (auto parsed = decodePerformances(session, source, file, beat, false, input.parts, end); parsed.failed())
        return parsed;
    ready = std::move(input);
    return Result::ok();
}

juce::Result placeMidiFileImport(Session& session, MidiFileImport&& input, const juce::String& destination,
                                 std::optional<int> part, MidiFilePlacement& placed)
{
    using namespace juce;
    const auto target = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& track) {
        return track.id == destination && track.type == "midi" && !track.freeze;
    });
    const bool newTracks = destination.isEmpty();
    if (input.parts.empty() || input.bytes.getSize() == 0 ||
        (!newTracks && (target == session.tracks.end() || !part || !isPositiveAndBelow(*part, int(input.parts.size())))))
        return Result::fail("Choose a MIDI performance and an editable instrument track.");
    auto& first = input.parts[size_t(newTracks ? 0 : *part)].clips.front();
    const ConductorMap clock(session);
    const auto maximum = clock.barStart(maxProjectBars);
    const auto endOf = [](const Clip& clip) { return clip.beat + clip.length; };
    double end = endOf(first);
    if (newTracks)
        for (const auto& track : input.parts) end = std::max(end, endOf(track.clips.front()));
    if (first.beat < 0. || !std::isfinite(end) || end > maximum)
        return Result::fail("The imported MIDI exceeds the project length limit.");
    if (!newTracks && std::any_of(target->clips.begin(), target->clips.end(), [&](const auto& clip) {
            constexpr double boundary = 1.e-10;
            return clip.beat < end - boundary && first.beat < endOf(clip) - boundary;
        })) return Result::fail("Choose a gap large enough for the MIDI performance.");

    const auto sources = session.folder.getChildFile("Sources");
    const auto midi = sources.getChildFile("MIDI");
    if (sources.isSymbolicLink() || midi.isSymbolicLink())
        return Result::fail("Choose a project with a local MIDI source folder.");
    if (auto ready = midi.createDirectory(); ready.failed()) return ready;
    const auto hash = SHA256(input.bytes).toHexString();
    auto archive = input.source;
    MidiFilePlacement result;
    if (archive.getParentDirectory() != midi || archive.isSymbolicLink() || !archive.existsAsFile() ||
        SHA256(archive).toHexString() != hash)
    {
        archive = midi.getNonexistentChildFile(input.source.getFileNameWithoutExtension(), input.source.getFileExtension());
        TemporaryFile temporary(archive);
        if (!temporary.getFile().replaceWithData(input.bytes.getData(), input.bytes.getSize()) ||
            !publishNewFile(temporary.getFile(), archive))
            return Result::fail("Could not collect the original MIDI file.");
        result.collected = archive;
        result.collectedSHA256 = hash;
    }
    const auto relative = archive.getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
    result.track = newTracks ? int(session.tracks.size()) : int(target - session.tracks.begin());
    result.clip = newTracks ? 0 : int(target->clips.size());
    if (newTracks)
        for (auto& track : input.parts)
        {
            track.clips.front().file = relative;
            session.tracks.push_back(std::move(track));
        }
    else
    {
        first.file = relative;
        target->clips.push_back(std::move(first));
    }
    session.bars = std::max(session.bars, clock.barsForEnd(end));
    placed = std::move(result);
    return Result::ok();
}

juce::Result discardMidiFileImports(const std::vector<MidiFilePlacement>& placed)
{
    using namespace juce;
    bool removed = true;
    for (const auto& entry : placed)
        if (entry.collected != File{} && (!entry.collected.existsAsFile() || entry.collected.isSymbolicLink() ||
            SHA256(entry.collected).toHexString() != entry.collectedSHA256 || !entry.collected.deleteFile()))
            removed = false;
    return removed ? Result::ok() : Result::fail("Could not remove a newly collected MIDI file after placement failed.");
}

static juce::Result importFileClock(Session &s, const juce::File &source, bool withPerformance)
{
    juce::FileInputStream input(source);
    juce::MidiFile file;
    int type = 0;
    if (!input.openedOk() || !file.readFrom(input, false, &type))
        return juce::Result::fail("Cannot read MIDI conductor.");
    if (type == 2 && file.getNumTracks() > 1)
        return juce::Result::fail("Type 2 MIDI contains separate songs. Import its performances "
                                  "independently of the project conductor.");
    Session next = s;
    if (auto r = midiClock::read(file, next, !withPerformance); r.failed())
        return r;
    if (auto r = sectionMidi::read(file,next); r.failed()) return r;
    reprojectTimeLockedClips(next, ConductorMap(s));
    const ConductorMap map(next);
    double end = 0;
    for (const auto &track : next.tracks)
        for (const auto &c : track.clips)
            end = std::max(end, c.beat + c.length);
    const auto tick = file.getLastTimestamp();
    end = std::max(end, file.getTimeFormat() > 0
                            ? tick / file.getTimeFormat()
                            : map.secondsToBeat(tick * midiClock::secondsPerSmpteTick(file.getTimeFormat())));
    if (!std::isfinite(end) || end > map.barStart(maxProjectBars))
        return juce::Result::fail("The imported score exceeds the project length limit.");
    next.bars = std::max(next.bars, map.barsForEnd(end));
    if (withPerformance)
    {
        juce::MidiMessageSequence tempoEvents, meterEvents;
        file.findAllTempoEvents(tempoEvents);
        file.findAllTimeSigEvents(meterEvents);
        if (auto r = importPerformance(next, source, file, 0.,
                                       !next.sections.empty() || tempoEvents.getNumEvents() > 0 || meterEvents.getNumEvents() > 0);
            r.failed())
            return r;
    }
    else
    {
        juce::String path;
        if (auto r = storeOriginal(next.folder, source, path); r.failed())
            return r;
    }
    s = std::move(next);
    return juce::Result::ok();
}
juce::Result importMidiProject(Session &s, const juce::File &f)
{
    return importFileClock(s, f, true);
}
juce::Result importMidiConductor(Session &s, const juce::File &f)
{
    return importFileClock(s, f, false);
}
juce::Result makeMidiProject(const juce::File &source, const juce::File &folder, Session &output)
{
    if (folder == juce::File{} || folder.exists())
        return juce::Result::fail("Choose a new project directory.");
    if (auto r = folder.getParentDirectory().createDirectory(); r.failed())
        return r;
    const auto staging = folder.getSiblingFile(".pending-midi-" + juce::Uuid().toString());
    if (auto r = staging.createDirectory(); r.failed())
        return r;
    juce::ScopeGuard cleanup{[&] {
        if (staging.isDirectory())
            staging.deleteRecursively();
    }};
    Session s;
    s.folder = staging;
    s.name = source.getFileNameWithoutExtension();
    s.bars = 1;
    if (auto r = importMidiProject(s, source); r.failed())
        return r;
    if (auto r = saveSession(s); r.failed())
        return r;
    if (!publishNewFile(staging, folder))
        return juce::Result::fail("Could not publish the new MIDI project.");
    s.folder = folder;
    output = std::move(s);
    return juce::Result::ok();
}
namespace
{
juce::Result publishMidi(const juce::MidiFile &file, int type, const juce::File &destination, bool newFile)
{
    if (newFile && (destination == juce::File{} || destination.exists() || destination.isSymbolicLink()))
        return juce::Result::fail("Choose a new MIDI filename.");
    juce::TemporaryFile temporary(destination);
    {
        auto output = temporary.getFile().createOutputStream();
        if (!output || !file.writeTo(*output, type))
            return juce::Result::fail("Could not write MIDI.");
        output->flush();
        if (output->getStatus().failed())
            return output->getStatus();
    }
    const bool published = newFile ? publishNewFile(temporary.getFile(), destination)
                                   : temporary.overwriteTargetFileWithTemporary();
    return published ? juce::Result::ok()
                     : juce::Result::fail("Could not publish " + destination.getFileName());
}
juce::Result writeFile(const juce::MidiMessageSequence &sequence, int ppq, const juce::File &destination)
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote(ppq);
    file.addTrack(sequence);
    return publishMidi(file, 0, destination, false);
}
int divisionCap(double duration)
{
    // SMF stores both the PPQN and the per-event delta in bounded integer fields.
    return std::max(1, int(std::min(32767., std::floor(0x0fffffff / std::max(1., duration)))));
}
void includeTrackResolution(const Track &track, double origin, double end, int cap, int &resolution,
                            std::vector<double> &positions, bool finestFallback = false)
{
    auto include = [&](int ticks)
    {
        const int requested = ticks > 0 ? std::min(ticks, 32767) : exportResolution;
        const int common = std::lcm(resolution, requested);
        // If exact representation is impossible, the multitrack file uses the finest available
        // joint clock; a single-track SMF retains its established native-division policy.
        resolution =
            common <= cap ? common : (finestFallback ? cap : std::min(cap, std::max(resolution, requested)));
    };
    for (const auto &clip : track.clips)
    {
        if (clip.beat + clip.length <= origin || clip.beat >= end)
            continue;
        if (clip.beat + clip.length < end)
            positions.push_back(clip.beat + clip.length);
        if (!clip.midiComp.takes.empty())
        {
            std::set<juce::String> audible;
            for (const auto &range : midiComp::visibleRanges(clip))
            {
                const double start = clip.beat + range.start, stop = clip.beat + range.end;
                if (range.takeId.isNotEmpty() && stop > origin && start < end)
                {
                    audible.insert(range.takeId);
                    if (start > origin)
                        positions.push_back(start);
                    if (stop < end)
                        positions.push_back(stop);
                }
            }
            if (!audible.empty())
            {
                for (const auto &take : clip.midiComp.takes)
                    if (audible.count(take.id))
                    {
                        include(take.ticksPerQuarter);
                        positions.push_back(clip.beat + take.start - clip.midiComp.viewStart);
                    }
                continue;
            }
        }
        include(clip.midiTicksPerQuarter);
        positions.push_back(clip.beat);
    }
}
void includePositions(const std::vector<double> &positions, int cap, int &resolution)
{
    for (const double beat : positions)
    {
        const int maxMultiplier = cap / resolution;
        if (maxMultiplier < 2)
            break;
        const double tick = beat * resolution;
        const double tolerance = std::max(1.e-9, 16. * std::numeric_limits<double>::epsilon() * std::abs(tick));
        double remainder = std::abs(tick - std::round(tick));
        if (remainder <= tolerance || !std::isfinite(remainder))
            continue;
        // Find the smallest exact multiplier for this fractional tick through its continued
        // fraction. Keep every included source grid if the edit falls between representable ticks.
        int previous = 0, current = 1;
        while (remainder > 0.)
        {
            const double reciprocal = 1. / remainder;
            if (reciprocal >= (maxMultiplier - previous) / current + 1.)
                break;
            const int coefficient = static_cast<int>(reciprocal);
            const int multiplier = coefficient * current + previous;
            const double placed = tick * multiplier;
            if (std::abs(placed - std::round(placed)) <= multiplier * tolerance)
            {
                resolution *= multiplier;
                break;
            }
            previous = current;
            current = multiplier;
            remainder = reciprocal - coefficient;
        }
    }
}
void writeClock(juce::MidiMessageSequence &track, const Session &s, std::int64_t first, std::int64_t last,
                int ppq)
{
    track.addEvent(juce::MidiMessage::textMetaEvent(3, "Conductor"));
    midiClock::write(track, s, first, last, ppq);
    track.addEvent(juce::MidiMessage::endOfTrack(), double(last - first));
}
bool writePerformance(juce::MidiMessageSequence &sequence, const Track &track, int resolution,
                      juce::Range<double> bounds, std::int64_t first, std::int64_t last, bool crop)
{
    MidiTimeline timeline;
    timeline.build(track.clips);
    // Determine which events are inside the selection before rounding to MIDI ticks.
    // The same high-resolution boundary drives the chased and released notes and controllers.
    constexpr double precision = 1.e9;
    const auto start = std::llround(bounds.getStart() * precision);
    const auto end = std::llround(bounds.getEnd() * precision);
    bool content = false;
    std::map<std::pair<int, int>, std::deque<std::int64_t>> noteStarts;
    auto add = [&](juce::MidiMessage m, std::int64_t tick)
    {
        if (m.isNoteOnOrOff())
        {
            auto &active = noteStarts[{m.getChannel(), m.getNoteNumber()}];
            if (m.isNoteOn())
            {
                tick = std::min(tick, last - 1);
                active.push_back(tick);
            }
            else if (!active.empty())
            {
                tick = std::min(last, std::max(tick, active.front() + 1));
                active.pop_front();
            }
        }
        m.setTimeStamp((double)(tick - first));
        sequence.addEvent(m);
        content = true;
    };
    juce::MidiBuffer boundary;
    if (start > 0)
    {
        timeline.chase(boundary, start, precision);
        for (auto info : boundary)
            add(info.getMessage(), first);
    }
    for (const auto &e : timeline.events())
    {
        const auto position = std::llround(e.beat * precision);
        if (position < start || position > end || (crop && position == end))
            continue;
        auto tick = (std::int64_t)std::llround(e.beat * resolution);
        if (crop)
            tick = std::min(tick, last - 1);
        add(e.message, tick);
    }
    if (crop)
    {
        boundary.clear();
        timeline.finish(boundary, end, precision);
        for (auto info : boundary)
            add(info.getMessage(), last);
    }
    sequence.addEvent(juce::MidiMessage::endOfTrack(), double(last - first));
    return content;
}
} // namespace
juce::Result exportMidiConductor(const Session &s, const juce::File &output,
                                 std::optional<juce::Range<double>> selected)
{
    if (auto r = validateConductor(s); r.failed())
        return r;
    const auto range = selected.value_or(timeline::bounds(s, false));
    if (range.isEmpty() || range.getStart() < 0 || !std::isfinite(range.getLength()))
        return juce::Result::fail("Invalid conductor export range.");
    const int cap = divisionCap(range.getLength());
    const int ppq = midiClock::resolutionFor(s, range.getStart(), range.getEnd(), std::min(960, cap), cap);
    const auto first = std::llround(range.getStart() * ppq), last = std::llround(range.getEnd() * ppq);
    if (last <= first)
        return juce::Result::fail("The conductor range is shorter than one tick.");
    juce::MidiMessageSequence seq;
    writeClock(seq, s, first, last, ppq);
    return writeFile(seq, ppq, output);
}
juce::Result exportMidi(const Session &session, int trackIndex, const juce::File &destination,
                        std::optional<juce::Range<double>> range)
{
    if (!juce::isPositiveAndBelow(trackIndex, static_cast<int>(session.tracks.size())) ||
        session.tracks[static_cast<size_t>(trackIndex)].type != "midi")
        return juce::Result::fail("Select a MIDI instrument track to export.");
    const auto &track = session.tracks[static_cast<size_t>(trackIndex)];
    juce::MidiMessageSequence sequence;
    sequence.addEvent(juce::MidiMessage::textMetaEvent(3, track.name));
    const double maxSessionBeats = ConductorMap(session).barStart(maxProjectBars);
    const double origin = range ? range->getStart() : 0.;
    const double endBeat = range ? range->getEnd() : maxSessionBeats;
    if (!(endBeat > origin) || origin < 0 || endBeat > maxSessionBeats || !std::isfinite(origin) ||
        !std::isfinite(endBeat))
        return juce::Result::fail("Choose a valid MIDI export range.");
    double end = endBeat;
    if (!range)
    {
        end = 0;
        for (const auto &clip : track.clips)
            end = std::max(end, clip.beat + clip.length);
    }
    // Keep imported subdivisions (e.g. 1024 or 1920 PPQN), bounded by both SMF division and
    // the four-byte delta field. A newly authored clip uses the original 960 PPQN grid.
    const int cap = divisionCap(end - origin);
    int resolution = 1;
    std::vector<double> positions{origin, end};
    includeTrackResolution(track, origin, end, cap, resolution, positions);
    includePositions(positions, cap, resolution);
    resolution = midiClock::resolutionFor(session, origin, end, std::max(1, resolution), std::max(1, cap));
    const auto first = (std::int64_t)std::llround(origin * resolution);
    const auto last = (std::int64_t)std::llround(end * resolution);
    if (last <= first)
        return juce::Result::fail("The MIDI range is shorter than one tick.");
    midiClock::write(sequence, session, first, last, resolution);
    if (!writePerformance(sequence, track, resolution, {origin, end}, first, last, range.has_value()))
        return juce::Result::fail("The selected MIDI range contains no performance events.");
    return writeFile(sequence, resolution, destination);
}
juce::Result exportMidiArrangement(const Session &s, const juce::File &destination,
                                   std::optional<juce::Range<double>> selected)
{
    using namespace juce;
    if (destination == File{} || destination.exists() || destination.isSymbolicLink())
        return Result::fail("Choose a new MIDI filename.");
    if (auto r = validateConductor(s); r.failed())
        return r;
    const auto bounds = selected.value_or(timeline::bounds(s, false));
    const double from = bounds.getStart(), to = bounds.getEnd();
    if (!std::isfinite(from) || !std::isfinite(to) || from < 0 || to <= from ||
        to > ConductorMap(s).barStart(maxProjectBars))
        return Result::fail("Choose a valid arrangement export range.");
    const int cap = divisionCap(to - from);
    int ppq = 1;
    std::vector<double> positions{from, to};
    size_t tracks = 0;
    for (const auto &t : s.tracks)
    {
        if (t.type != "midi")
            continue;
        ++tracks;
        includeTrackResolution(t, from, to, cap, ppq, positions, true);
    }
    if (!tracks || tracks > 65534)
        return Result::fail("The arrangement needs between 1 and 65,534 MIDI tracks.");
    if (ppq == 1)
        ppq = std::min(cap, exportResolution);
    includePositions(positions, cap, ppq);
    ppq = midiClock::resolutionFor(s, from, to, ppq, cap);
    const auto first = std::llround(from * ppq), last = std::llround(to * ppq);
    if (last <= first || last - first > 0x0fffffff)
        return Result::fail("The arrangement is outside the supported MIDI tick range.");
    MidiFile file;
    file.setTicksPerQuarterNote(ppq);
    MidiMessageSequence clock;
    writeClock(clock, s, first, last, ppq);
    file.addTrack(clock);
    for (const auto &t : s.tracks)
    {
        if (t.type != "midi")
            continue;
        MidiMessageSequence sequence;
        sequence.addEvent(MidiMessage::textMetaEvent(3, t.name));
        writePerformance(sequence, t, ppq, bounds, first, last, true);
        file.addTrack(sequence);
    }
    return publishMidi(file, 1, destination, true);
}
} // namespace studio
