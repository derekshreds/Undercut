#include "MidiCycle.h"
#include "Conductor.h"
#include "MidiComp.h"
#include "MidiConductor.h"
#include "MidiExpression.h"
#include "PublishFile.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <set>

namespace studio
{
namespace
{
using namespace juce;
using Frame = std::int64_t;
constexpr int ppq = 15360;
constexpr int packetMagic = 0x314b504d, footerMagic = 0x444e454d;
constexpr Frame maximumJournalBytes = 32 * 1024 * 1024;
struct Event
{
    Frame at = 0;
    std::array<unsigned char, 3> bytes{};
};
File journalFor(const File& midi) { return midi.withFileExtension(".midcycle.data"); }
File midiFor(const File& file)
{
    auto name = file.getFileName();
    if (name.endsWithIgnoreCase(".midcycle.json"))
        return file.getSiblingFile(name.dropLastCharacters(14) + ".mid");
    return file;
}
Result failure(const String& text) { return Result::fail("MIDI cycle: " + text); }
bool accepts(const unsigned char* msg, int len) noexcept
{
    if (len < 2 || len > 3 || (msg[0] & 0x80) == 0 || msg[1] >= 128 || (len == 3 && msg[2] >= 128))
        return false;
    switch (msg[0] >> 4)
    {
    case 8:
    case 9:
    case 10:
    case 11:
    case 14:
        return len == 3;
    case 12:
    case 13:
        return len == 2;
    default:
        return false;
    }
}
int messageSize(unsigned char status) { return (status >> 4) == 12 || (status >> 4) == 13 ? 2 : 3; }
String hashFile(const File& f)
{
    FileInputStream in(f);
    if (!in.openedOk())
        return {};
    BufferedInputStream buffered(in, 65536);
    return SHA256(buffered, in.getTotalLength()).toHexString();
}
uint32_t checksum(const void* data, size_t bytes)
{
    uint32_t value = 2166136261u;
    for (auto* p = static_cast<const unsigned char*>(data); bytes--;)
    {
        value ^= *p++;
        value *= 16777619u;
    }
    return value;
}
struct Ownership
{
    static std::mutex& mutex()
    {
        static std::mutex m;
        return m;
    }
    static std::set<String>& active()
    {
        static std::set<String> a;
        return a;
    }
    std::unique_ptr<InterProcessLock> external;
    String name;
    Result claim(const File& file)
    {
        const auto path = file.getFullPathName();
        std::lock_guard<std::mutex> lock(mutex());
        if (active().count(path))
            return failure("this capture is open in a recorder.");
        auto token =
            std::make_unique<InterProcessLock>("Undercut-midi-cycle-" + String::toHexString(path.hashCode64()));
        if (!token->enter(0))
            return failure("another process is using this capture.");
        active().insert(path);
        external = std::move(token);
        name = path;
        return Result::ok();
    }
    ~Ownership()
    {
        if (name.isNotEmpty())
        {
            std::lock_guard<std::mutex> lock(mutex());
            external->exit();
            active().erase(name);
        }
    }
};
struct Clock
{
    MidiCycleCapture& capture;
    ConductorMap map;
    Clock(MidiCycleCapture& c, const Session& s) : capture(c), map(s) {}
    Frame period() const { return capture.loopOut - capture.loopIn; }
    double score(Frame frame) const
    {
        if (frame == capture.loopIn)
            return capture.loopStartBeat;
        if (frame == capture.loopOut)
            return capture.loopEndBeat;
        return std::clamp(map.frameToBeat(frame, capture.sampleRate), capture.loopStartBeat,
                          capture.loopEndBeat);
    }
    double unfolded(Frame elapsed) const
    {
        const auto& c = capture;
        if (elapsed == 0)
            return 0.;
        const auto cursor = c.startFrame - c.loopIn + elapsed;
        return (cursor / period()) * (c.loopEndBeat - c.loopStartBeat) + score(c.loopIn + cursor % period()) -
               c.startBeat;
    }
};
Result validateClock(const MidiCycleCapture& c, const Session& session)
{
    if (auto r = validateConductor(session); r.failed())
        return r;
    if (c.id.length() != 32 || !c.id.containsOnly("0123456789abcdef") || c.trackId.isEmpty() ||
        !(c.sampleRate >= 4000. && c.sampleRate <= 768000.) || !std::isfinite(c.startBeat) ||
        !(c.loopStartBeat >= 0 && c.loopEndBeat > c.loopStartBeat && c.loopEndBeat <= maxProjectQuarterNotes) ||
        !(c.startBeat >= c.loopStartBeat && c.startBeat < c.loopEndBeat) || c.loopIn < 0 ||
        c.loopOut <= c.loopIn || c.startFrame < c.loopIn || c.startFrame >= c.loopOut)
        return failure("invalid capture bounds.");
    const ConductorMap map(session);
    if (std::abs(map.beatToFrame(c.loopStartBeat, c.sampleRate) - c.loopIn) > 1 ||
        std::abs(map.beatToFrame(c.loopEndBeat, c.sampleRate) - c.loopOut) > 1 ||
        std::abs(map.beatToFrame(c.startBeat, c.sampleRate) - c.startFrame) > 1)
        return failure("receipt clock and loop positions disagree.");
    return Result::ok();
}
Frame frameLimit(const MidiCycleCapture& c)
{
    return std::min<Frame>(Frame(c.sampleRate * MidiCycleRecorder::maxSeconds),
                           (c.loopOut - c.loopIn) * MidiCycleRecorder::maxPasses - (c.startFrame - c.loopIn));
}
String uuidFor(const String& id, int pass)
{
    auto s = id + ":" + String(pass);
    return SHA256(s.toRawUTF8(), s.getNumBytesAsUTF8()).toHexString().substring(0, 32);
}
var descriptor(const MidiCycleCapture& c, const Session& timing, bool closed, int events,
               bool closeSostenuto = true)
{
    auto obj = std::make_unique<DynamicObject>();
    auto put = [&](const Identifier& key, var value) { obj->setProperty(key, std::move(value)); };
    put("format", "Undercut MIDI cycle");
    put("version", 1);
    put("id", c.id);
    put("trackId", c.trackId);
    put("midi", c.midiFile.getFileName());
    put("sampleRate", c.sampleRate);
    put("startFrame", int64(c.startFrame));
    put("loopInFrame", int64(c.loopIn));
    put("loopOutFrame", int64(c.loopOut));
    put("startBeat", c.startBeat);
    put("loopStartBeat", c.loopStartBeat);
    put("loopEndBeat", c.loopEndBeat);
    put("bpm", timing.bpm);
    put("bars", timing.bars);
    put("conductor", conductorSettings(timing));
    put("finished", closed);
    put("closeSostenutoAtEnd", closeSostenuto);
    put("recovered", c.recovered);
    put("frames", int64(c.frames));
    put("events", events);
    put("warning", c.warning);
    if (closed)
    {
        put("midiSha256", hashFile(c.midiFile));
        put("journalSha256", hashFile(journalFor(c.midiFile)));
    }
    return var(obj.release());
}
Result receipt(const MidiCycleCapture& c, const Session& timing, bool closed, int events,
               bool closeSostenuto = true)
{
    TemporaryFile tmp(c.receipt);
    const auto record = descriptor(c, timing, closed, events, closeSostenuto);
    if (closed &&
        (record["midiSha256"].toString().length() != 64 || record["journalSha256"].toString().length() != 64))
        return failure("could not hash the original MIDI and journal.");
    if (!tmp.getFile().replaceWithText(JSON::toString(record) + "\n"))
        return failure("could not write the capture receipt.");
    if (closed)
    {
        if (JSON::parse(c.receipt)["id"].toString() != c.id)
            return failure("the pending receipt changed.");
        if (!tmp.overwriteTargetFileWithTemporary())
            return failure("could not finalize the capture receipt.");
    }
    else if (!publishNewFile(tmp.getFile(), c.receipt))
        return failure("capture receipt already exists or cannot be published.");
    return Result::ok();
}
struct Pass
{
    Frame begin = 0, end = 0, at = 0;
};
std::vector<Pass> intervals(const MidiCycleCapture& c)
{
    std::vector<Pass> result;
    for (Frame elapsed = 0, start = c.startFrame; elapsed < c.frames; start = c.loopIn)
    {
        const auto n = std::min(c.frames - elapsed, c.loopOut - start);
        result.push_back({elapsed, elapsed + n, start});
        elapsed += n;
    }
    return result;
}
struct Performance
{
    Clip clip;
    std::array<std::array<std::deque<size_t>, 128>, 16> held;
    std::array<bool, 16> used{}, sostenuto{};
};
void closeNote(Performance& performance, int ch, int key, double beat, float release, double minimum)
{
    auto& queue = performance.held[size_t(ch)][size_t(key)];
    if (queue.empty())
        return;
    auto& n = performance.clip.notes[queue.front()];
    queue.pop_front();
    n.length = std::max(minimum, beat - n.beat);
    n.releaseVelocity = release;
}
Result materialize(MidiCycleCapture& capture, const Session& timing, const Event* events, size_t count,
                   bool createSmf, int firstPass = 1, int lastPass = 0, bool* smfReady = nullptr,
                   bool closeSostenuto = true)
{
    if (capture.frames <= 0 || capture.frames > frameLimit(capture))
        return failure("no usable captured frames or capture exceeds limits.");
    Clock clock(capture, timing);
    Performance performance;
    auto& whole = performance.clip;
    whole.name = "Original MIDI recording";
    whole.length = clock.unfolded(capture.frames);
    whole.midiTicksPerQuarter = ppq;
    const auto windows = intervals(capture);
    std::vector<MidiMessage> smf;
    if (createSmf)
    {
        // Standard tempo and meter metadata repeat at each captured loop wrap.
        // Cache the three possible fragments (opening, full pass, closing).
        std::map<std::pair<Frame, Frame>, std::vector<MidiMessage>> clocks;
        for (const auto& pass : windows)
        {
            const auto first = Frame(std::llround(clock.score(pass.at) * ppq));
            const auto last = Frame(std::llround(clock.score(pass.at + pass.end - pass.begin) * ppq));
            const auto key = std::make_pair(first, last);
            if (!clocks.count(key))
            {
                MidiMessageSequence seq;
                midiClock::write(seq, timing, first, std::max(first + 1, last), ppq);
                auto& messages = clocks[key];
                for (auto* event : seq)
                    if (event->message.isTempoMetaEvent() || event->message.isTimeSignatureMetaEvent())
                        messages.push_back(event->message);
            }
            for (auto m : clocks.at(key))
            {
                m.addToTimeStamp(std::llround(clock.unfolded(pass.begin) * ppq));
                if (smf.size() >= 1048576)
                    return failure(
                        "the SMF tempo map exceeds its bounded size; the exact journal was retained.");
                smf.push_back(m);
            }
        }
    }
    for (size_t i = 0; i < count; ++i)
    {
        auto& e = events[i];
        MidiMessage m(e.bytes.data(), messageSize(e.bytes[0]));
        const int ch = m.getChannel() - 1;
        const double beat = clock.unfolded(e.at);
        performance.used[size_t(ch)] = true;
        if (createSmf)
        {
            m.setTimeStamp(std::llround(beat * ppq));
            smf.push_back(m);
        }
        const double minLength = std::max(1.e-12, clock.unfolded(e.at + 1) - beat);
        if (m.isNoteOn())
        {
            auto& q = performance.held[size_t(ch)][size_t(m.getNoteNumber())];
            q.push_back(whole.notes.size());
            whole.notes.push_back({m.getNoteNumber(), beat, minLength, m.getFloatVelocity(), ch + 1, 0.f});
        }
        else if (m.isNoteOff())
            closeNote(performance, ch, m.getNoteNumber(), beat, m.getFloatVelocity(), minLength);
        else if (auto ctrl = readMidiControl(m, beat))
        {
            whole.controls.push_back(*ctrl);
            if (m.isController() && m.getControllerNumber() == 66)
                performance.sostenuto[size_t(ch)] = m.getControllerValue() >= 64;
            if (m.isController() && m.getControllerNumber() == 121)
                performance.sostenuto[size_t(ch)] = false;
            if (m.isAllNotesOff() || m.isAllSoundOff())
                for (int key = 0; key < 128; ++key)
                    while (!performance.held[size_t(ch)][size_t(key)].empty())
                        closeNote(performance, ch, key, beat, 0, minLength);
        }
    }
    const Frame lastTick = std::max<Frame>(1, std::llround(whole.length * ppq));
    for (int ch = 0; ch < 16; ++ch)
        if (performance.used[size_t(ch)])
        {
            for (int key = 0; key < 128; ++key)
                while (!performance.held[size_t(ch)][size_t(key)].empty())
                {
                    closeNote(performance, ch, key, whole.length, 0, 1.e-12);
                    if (createSmf)
                        smf.push_back(MidiMessage::noteOff(ch + 1, key).withTimeStamp(double(lastTick)));
                }
            if (createSmf)
                smf.push_back(MidiMessage::controllerEvent(ch + 1, 64, 0).withTimeStamp(double(lastTick)));
            if (createSmf && closeSostenuto && performance.sostenuto[size_t(ch)])
                smf.push_back(MidiMessage::controllerEvent(ch + 1, 66, 0).withTimeStamp(double(lastTick)));
        }
    if (createSmf)
    {
        std::stable_sort(smf.begin(), smf.end(),
                         [](const auto& a, const auto& b) { return a.getTimeStamp() < b.getTimeStamp(); });
        MidiMessageSequence sequence;
        auto name = capture.midiFile.getFileNameWithoutExtension();
        sequence.addEvent(MidiMessage::textMetaEvent(3, name));
        Frame lastWritten = 0;
        auto add = [&](const MidiMessage& m)
        {
            const auto tick = Frame(m.getTimeStamp());
            while (tick - lastWritten > 0x0fffffffu)
            {
                lastWritten += 0x0fffffff;
                sequence.addEvent(MidiMessage::textMetaEvent(1, "").withTimeStamp(double(lastWritten)));
            }
            sequence.addEvent(m);
            lastWritten = tick;
        };
        for (const auto& m : smf)
            add(m);
        add(MidiMessage::endOfTrack().withTimeStamp(double(lastTick)));
        MidiFile file;
        file.setTicksPerQuarterNote(ppq);
        file.addTrack(sequence);
        TemporaryFile staging(capture.midiFile);
        auto output = staging.getFile().createOutputStream();
        if (!output || !file.writeTo(*output, 0))
            return failure("could not encode the original MIDI performance.");
        output->flush();
        const auto status = output->getStatus();
        output.reset();
        if (status.failed())
            return status;
        if (capture.midiFile.exists())
        {
            if (hashFile(staging.getFile()) != hashFile(capture.midiFile))
                return failure("the destination MIDI file already contains different data.");
        }
        else if (!publishNewFile(staging.getFile(), capture.midiFile))
            return failure("could not publish the original MIDI performance.");
        if (smfReady)
            *smfReady = true;
    }
    std::vector<Range<double>> cuts;
    cuts.reserve(windows.size());
    capture.totalPasses = int(windows.size());
    if (lastPass == 0)
        lastPass = capture.totalPasses;
    if (firstPass < 1 || lastPass < firstPass || lastPass > capture.totalPasses)
        return failure("invalid recovery pass range.");
    for (int n = firstPass - 1; n < lastPass; ++n)
    {
        auto p = windows[size_t(n)];
        cuts.emplace_back(clock.unfolded(p.begin), clock.unfolded(p.end));
    }
    std::vector<Clip> pieces;
    if (auto r = midiComp::slicePerformance(whole, cuts, pieces); r.failed())
        return r;
    capture.takes.clear();
    capture.takes.reserve(windows.size());
    for (size_t i = 0; i < cuts.size(); ++i)
    {
        const int number = firstPass + int(i);
        const auto& p = windows[size_t(number - 1)];
        auto& part = pieces[i];
        MidiTake t;
        t.id = uuidFor(capture.id, number);
        t.name = "Pass " + String(number);
        t.sourcePass = number;
        t.start = clock.score(p.at) - capture.loopStartBeat;
        t.length = clock.score(p.at + p.end - p.begin) - clock.score(p.at);
        t.notes = std::move(part.notes);
        t.controls = std::move(part.controls);
        t.ticksPerQuarter = ppq;
        t.sourceTrack = 0;
        t.sourceStartBeat = cuts[i].getStart();
        capture.takes.push_back(std::move(t));
    }
    return Result::ok();
}
} // namespace

File midiCycleReceipt(const File& midi) { return midi.withFileExtension(".midcycle.json"); }

struct MidiCycleRecorder::Impl final : juce::Thread
{
    MidiCycleCapture cap;
    Session timing;
    File project;
    Ownership ownership;
    std::unique_ptr<Event[]> storage{new Event[maxEvents]};
    int count = 0, written = 0;
    Frame elapsed = 0, checkpoint = 0, limit = 0;
    std::atomic<int> publishedCount{0}, reason{0};
    std::atomic<Frame> publishedFrames{0};
    std::atomic<unsigned> sequence{0};
    std::atomic<bool> ioError{false};
    std::unique_ptr<FileOutputStream> journal;
    Impl(const Session& s, const String& track, const File& path)
        : Thread("Undercut MIDI cycle journal"), project(s.folder)
    {
        cap.midiFile = path;
        cap.receipt = midiCycleReceipt(path);
        cap.trackId = track;
        cap.id = Uuid().toString();
        timing.bpm = s.bpm;
        timing.initialNumerator = s.initialNumerator;
        timing.initialDenominator = s.initialDenominator;
        timing.tempos = s.tempos;
        timing.meters = s.meters;
        timing.bars = s.bars;
    }
    ~Impl() override
    {
        stopThread(-1);
        if (journal && !ioError.load())
            save();
    }
    void save()
    {
        int total;
        Frame frames;
        unsigned before;
        do
        {
            before = sequence.load(std::memory_order_acquire);
            total = publishedCount.load();
            frames = publishedFrames.load();
        } while ((before & 1u) || sequence.load(std::memory_order_acquire) != before);
        if (total == written && frames == checkpoint)
            return;
        while (written < total || checkpoint < frames)
        {
            const int n = std::min(4096, total - written);
            const Frame through = written + n == total ? frames : storage[written + n - 1].at + 1;
            MemoryOutputStream packet;
            packet.writeInt(n);
            packet.writeInt64(through);
            for (int i = 0; i < n; ++i)
            {
                const auto& e = storage[written + i];
                packet.writeInt64(e.at);
                packet.write(e.bytes.data(), 3);
            }
            bool good = journal->writeInt(packetMagic) &&
                        journal->write(packet.getData(), packet.getDataSize()) &&
                        journal->writeInt(int(checksum(packet.getData(), packet.getDataSize()))) &&
                        journal->writeInt(footerMagic);
            if (!good)
            {
                ioError = true;
                return;
            }
            written += n;
            checkpoint = through;
        }
        journal->flush();
        if (journal->getStatus().failed())
            ioError = true;
    }
    void run() override
    {
        while (!threadShouldExit() && !ioError.load())
        {
            wait(200);
            if (!threadShouldExit())
                save();
        }
    }
    void push(const MidiBuffer& input, int frames) noexcept
    {
        if (reason.load() || ioError.load() || frames <= 0)
            return;
        Frame until = std::min(elapsed + frames, limit);
        for (const auto event : input)
        {
            const Frame f = elapsed + std::clamp(event.samplePosition, 0, frames - 1);
            if (f >= until)
                break;
            if (!accepts(event.data, event.numBytes))
                continue;
            if (count == maxEvents)
            {
                reason.store(1);
                until = f + 1;
                break;
            }
            auto& dst = storage[count++];
            dst.at = f;
            dst.bytes = {event.data[0], event.data[1], event.numBytes == 3 ? event.data[2] : (unsigned char)0};
        }
        elapsed = until;
        if (elapsed == limit)
            reason.store(2);
        sequence.fetch_add(1, std::memory_order_acq_rel);
        publishedCount.store(count);
        publishedFrames.store(elapsed);
        sequence.fetch_add(1, std::memory_order_release);
    }
    String problem() const
    {
        if (ioError.load())
            return "The MIDI journal could not be written. Its last complete checkpoint can be recovered.";
        if (reason.load() == 1)
            return "The MIDI cycle capture reached its 262,144-event limit. The recorded prefix was retained.";
        if (reason.load() == 3)
            return "MIDI input capture was interrupted by an audio device change. The recorded prefix was "
                   "retained.";
        if (reason.load() == 2)
            return "The MIDI cycle capture reached its two-hour or 4,096-pass limit. The recorded prefix was "
                   "retained.";
        return {};
    }
};
MidiCycleRecorder::MidiCycleRecorder(const Session& s, const String& id, const File& file)
    : data(std::make_unique<Impl>(s, id, file))
{
}
MidiCycleRecorder::~MidiCycleRecorder() = default;
Result MidiCycleRecorder::reserveFiles()
{
    auto& d = *data;
    const auto f = d.cap.midiFile;
    if (!f.hasFileExtension("mid") || (!f.isAChildOf(d.project.getChildFile("Sources/Recordings")) &&
                                       !f.isAChildOf(d.project.getChildFile("Sources/MIDI"))))
        return failure("choose a new project MIDI recording path.");
    if (f.getFileName() != File::createLegalFileName(f.getFileName()) || f.getFileName().containsAnyOf("/\\:"))
        return failure("choose a portable MIDI recording filename.");
    for (auto parent = f.getParentDirectory(); parent != d.project; parent = parent.getParentDirectory())
        if (parent.isSymbolicLink() || parent == parent.getParentDirectory())
            return failure("the recording folder must stay physically inside the project.");
    if (auto r = f.getParentDirectory().createDirectory(); r.failed())
        return r;
    if (auto r = d.ownership.claim(d.cap.receipt); r.failed())
        return r;
    if (f.exists() || d.cap.receipt.exists() || journalFor(f).exists())
        return failure("the recording destination already exists.");
    return Result::ok();
}
void MidiCycleRecorder::setClock(double rate, Frame start, Frame in, Frame out, double startBeat,
                                 double loopStart, double loopEnd)
{
    auto& d = *data;
    auto& c = d.cap;
    c.sampleRate = rate;
    c.startFrame = start;
    c.loopIn = in;
    c.loopOut = out;
    c.startBeat = startBeat;
    c.loopStartBeat = loopStart;
    c.loopEndBeat = loopEnd;
    d.limit = frameLimit(c);
}
Result MidiCycleRecorder::openJournal()
{
    auto& d = *data;
    auto& c = d.cap;
    if (auto r = validateClock(c, d.timing); r.failed())
        return r;
    auto path = journalFor(c.midiFile);
    TemporaryFile staging(path);
    {
        auto file = staging.getFile().createOutputStream();
        if (!file || !file->write("UNDCMCY1", 8) || !file->write(c.id.toRawUTF8(), 32))
            return failure("could not reserve the performance journal.");
        file->flush();
        if (file->getStatus().failed())
            return file->getStatus();
    }
    if (!publishNewFile(staging.getFile(), path))
        return failure("could not publish performance journal header.");
    d.journal = path.createOutputStream();
    if (!d.journal || !d.journal->openedOk())
    {
        path.deleteFile();
        return failure("could not open the performance journal.");
    }
    if (auto r = receipt(c, d.timing, false, 0); r.failed())
    {
        d.journal.reset();
        path.deleteFile();
        return r;
    }
    if (!d.startThread())
    {
        d.journal.reset();
        path.deleteFile();
        c.receipt.deleteFile();
        return failure("could not start the MIDI checkpoint worker.");
    }
    return Result::ok();
}
void MidiCycleRecorder::push(const MidiBuffer& b, int n) noexcept { data->push(b, n); }
void MidiCycleRecorder::interrupted() noexcept
{
    int expected = 0;
    data->reason.compare_exchange_strong(expected, 3);
}
Frame MidiCycleRecorder::currentPass() const noexcept
{
    auto& d = *data;
    auto frames = d.publishedFrames.load();
    if ((d.reason.load() || d.ioError.load()) && frames > 0)
        --frames;
    return 1 + (d.cap.startFrame - d.cap.loopIn + frames) / (d.cap.loopOut - d.cap.loopIn);
}
String MidiCycleRecorder::problem() const { return data->problem(); }
Result MidiCycleRecorder::finish(MidiCycleCapture& out, bool discardIfEmpty)
{
    auto& d = *data;
    d.stopThread(-1);
    if (discardIfEmpty && d.publishedFrames.load() == 0)
    {
        d.journal.reset();
        if (!journalFor(d.cap.midiFile).deleteFile() || !d.cap.receipt.deleteFile())
            return failure("could not discard the unused count-in files.");
        out = {};
        return Result::ok();
    }
    if (!d.ioError.load())
        d.save();
    d.journal.reset();
    auto c = d.cap;
    c.frames = d.publishedFrames.load();
    c.warning = d.problem();
    if (d.ioError.load())
        return failure(c.warning);
    bool smfReady = false;
    if (auto r = materialize(c, d.timing, d.storage.get(), size_t(d.count), true, 1, 0, &smfReady); r.failed())
    {
        // The original SMF is published before take expansion. Preserve a sealed
        // receipt if a very dense folder must later be recovered in smaller groups.
        if (smfReady)
        {
            c.warning = r.getErrorMessage();
            c.finished = true;
            if (auto rr = receipt(c, d.timing, true, d.count); rr.failed())
                return rr;
            out = c;
        }
        return r;
    }
    c.finished = true;
    if (auto r = receipt(c, d.timing, true, d.count); r.failed())
        return r;
    out = std::move(c);
    return Result::ok();
}

Result readMidiCycle(const File& selected, MidiCycleCapture& out, int firstPass, int lastPass)
{
    MidiCycleCapture c;
    c.midiFile = midiFor(selected);
    c.receipt = midiCycleReceipt(c.midiFile);
    if (!c.midiFile.hasFileExtension("mid") || c.receipt.getSize() > 16 * 1024 * 1024)
        return failure("invalid MIDI cycle receipt path or size.");
    Ownership lock;
    if (auto r = lock.claim(c.receipt); r.failed())
        return r;
    auto v = JSON::parse(c.receipt);
    if (selected.getFileName().endsWithIgnoreCase(".midcycle.json"))
    {
        const auto name = v["midi"].toString();
        if (name.isEmpty() || name.containsAnyOf("/\\:") || name != File::createLegalFileName(name))
            return failure("invalid relative MIDI filename in receipt.");
        c.midiFile = selected.getSiblingFile(name);
        if (midiCycleReceipt(c.midiFile) != selected)
            return failure("receipt and MIDI filename do not match.");
    }
    auto integer = [](const var& value) { return value.isInt() || value.isInt64(); };
    for (const auto* key : {"startFrame", "loopInFrame", "loopOutFrame", "frames", "events", "version"})
        if (!integer(v[key]))
            return failure("the receipt contains an invalid integer.");
    if (!v["finished"].isBool())
        return failure("the receipt has no completion state.");
    if (!v.isObject() || v["format"].toString() != "Undercut MIDI cycle" || int(v["version"]) != 1 ||
        v["midi"].toString() != c.midiFile.getFileName())
        return failure("the receipt does not describe this MIDI file.");
    c.id = v["id"].toString();
    c.trackId = v["trackId"].toString();
    c.sampleRate = double(v["sampleRate"]);
    c.startFrame = int64(v["startFrame"]);
    c.loopIn = int64(v["loopInFrame"]);
    c.loopOut = int64(v["loopOutFrame"]);
    c.startBeat = double(v["startBeat"]);
    c.loopStartBeat = double(v["loopStartBeat"]);
    c.loopEndBeat = double(v["loopEndBeat"]);
    c.finished = bool(v["finished"]);
    c.recovered = bool(v.getProperty("recovered", false));
    c.warning = v["warning"].toString();
    Session timing;
    timing.bpm = double(v["bpm"]);
    timing.bars = int(v.getProperty("bars", 8));
    if (auto r = readConductorSettings(v["conductor"], timing); r.failed())
        return r;
    if (auto r = validateClock(c, timing); r.failed())
        return r;
    const auto path = journalFor(c.midiFile);
    const Frame bytes = path.getSize();
    if (bytes < 40 || bytes > maximumJournalBytes)
        return failure("missing or oversized MIDI journal.");
    if (c.finished && (v["journalSha256"].toString() != hashFile(path) ||
                       (c.midiFile.exists() && v["midiSha256"].toString() != hashFile(c.midiFile))))
        return failure("capture checksum mismatch.");
    MemoryBlock data;
    if (!path.loadFileAsData(data))
        return failure("cannot read the MIDI journal.");
    MemoryInputStream in(data, false);
    char header[40]{};
    if (in.read(header, 40) != 40 || std::memcmp(header, "UNDCMCY1", 8) ||
        String::fromUTF8(header + 8, 32) != c.id)
        return failure("journal identity mismatch.");
    std::vector<Event> events;
    const bool partialAllowed = !c.finished || c.recovered;
    while (in.getPosition() < bytes)
    {
        if (bytes - in.getPosition() < 16)
        {
            if (partialAllowed)
                break;
            return failure("truncated journal header");
        }
        if (in.readInt() != packetMagic)
            return failure("invalid journal packet.");
        const auto begin = in.getPosition();
        const int n = in.readInt();
        const auto through = in.readInt64();
        if (n < 0 || n > 4096 || size_t(n) + events.size() > MidiCycleRecorder::maxEvents ||
            through < c.frames || through > frameLimit(c))
            return failure("invalid MIDI checkpoint bounds.");
        if (bytes - in.getPosition() < Frame(n) * 11 + 8)
        {
            if (partialAllowed)
                break;
            return failure("truncated MIDI events.");
        }
        const auto length = size_t(12 + n * 11);
        const auto digest = checksum(static_cast<const unsigned char*>(data.getData()) + begin, length);
        for (int i = 0; i < n; ++i)
        {
            Event e;
            e.at = in.readInt64();
            in.read(e.bytes.data(), 3);
            if (e.at < 0 || e.at >= through || (!events.empty() && e.at < events.back().at) ||
                !accepts(e.bytes.data(), messageSize(e.bytes[0])))
                return failure("invalid or unordered captured MIDI event.");
            events.push_back(e);
        }
        if (uint32_t(in.readInt()) != digest || in.readInt() != footerMagic)
            return failure("damaged MIDI checkpoint.");
        c.frames = through;
    }
    if (c.finished && (c.frames != int64(v["frames"]) || int(v["events"]) != int(events.size())))
        return failure("receipt and journal extents disagree.");
    const bool closeSostenuto = bool(v.getProperty("closeSostenutoAtEnd", false));
    if (auto r = materialize(c, timing, events.data(), events.size(), !c.finished || !c.midiFile.existsAsFile(),
                             firstPass, lastPass, nullptr, closeSostenuto);
        r.failed())
        return r;
    if (c.finished && hashFile(c.midiFile) != v["midiSha256"].toString())
        return failure("reconstructed MIDI checksum differs from the original.");
    if (!c.finished)
    {
        c.warning = "Recovered MIDI through the last complete recording checkpoint.";
        c.finished = true;
        c.recovered = true;
        if (auto r = receipt(c, timing, true, int(events.size()), closeSostenuto); r.failed())
            return r;
    }
    out = std::move(c);
    return Result::ok();
}

namespace
{
Result collectedMidi(const Session& s, const MidiCycleCapture& c, String& relative)
{
    auto target = c.midiFile;
    if (!target.isAChildOf(s.folder.getChildFile("Sources/Recordings")) &&
        !target.isAChildOf(s.folder.getChildFile("Sources/MIDI")))
    {
        auto root = s.folder.getChildFile("Sources/Recordings");
        if (auto r = root.createDirectory(); r.failed())
            return r;
        auto dest = root.getChildFile("Recovered " + c.id);
        const std::array<File, 3> files{c.midiFile, c.receipt, journalFor(c.midiFile)};
        if (!dest.exists())
        {
            auto pending = root.getChildFile(".collect-" + Uuid().toString());
            if (auto r = pending.createDirectory(); r.failed())
                return r;
            struct Clean
            {
                File f;
                ~Clean() { f.deleteRecursively(); }
            } clean{pending};
            for (const auto& src : files)
                if (!src.copyFileTo(pending.getChildFile(src.getFileName())))
                    return failure("could not collect the original MIDI recording.");
            if (!publishNewFile(pending, dest))
                return failure("could not publish the recovered MIDI sources.");
        }
        for (const auto& src : files)
            if (hashFile(src) != hashFile(dest.getChildFile(src.getFileName())))
                return failure("existing recovered sources do not match this capture.");
        target = dest.getChildFile(c.midiFile.getFileName());
    }
    relative = target.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    return Result::ok();
}
} // namespace

Result placeMidiCycle(Session& s, int index, const MidiCycleCapture& c, int& clipIndex, bool* changed)
{
    if (changed)
        *changed = false;
    if (!isPositiveAndBelow(index, int(s.tracks.size())) || s.tracks[size_t(index)].type != "midi" ||
        s.tracks[size_t(index)].freeze)
        return failure("select an available MIDI track.");
    if (c.takes.empty() || c.takes.size() > MidiCycleRecorder::maxPasses ||
        !(c.loopStartBeat >= 0 && c.loopEndBeat > c.loopStartBeat))
        return failure("no valid MIDI passes to place.");
    auto& t = s.tracks[size_t(index)];
    std::set<String> ids;
    for (const auto& take : c.takes)
        ids.insert(take.id);
    for (size_t i = 0; i < t.clips.size(); ++i)
    {
        size_t matches = 0;
        for (const auto& take : t.clips[i].midiComp.takes)
            if (ids.count(take.id))
                ++matches;
        if (matches == ids.size())
        {
            clipIndex = int(i);
            return Result::ok();
        }
        if (matches)
            return failure("some passes from this capture already exist in an edited folder.");
    }
    const double a = c.loopStartBeat, b = c.loopEndBeat;
    std::vector<size_t> overlap;
    for (size_t i = 0; i < t.clips.size(); ++i)
        if (t.clips[i].beat < b && t.clips[i].beat + t.clips[i].length > a)
            overlap.push_back(i);
    const bool containing = overlap.size() == 1 && t.clips[overlap.front()].beat <= a &&
                            t.clips[overlap.front()].beat + t.clips[overlap.front()].length >= b;
    Clip folder;
    if (containing)
        folder = t.clips[overlap.front()];
    else
    {
        folder.beat = a;
        folder.length = b - a;
        folder.name = "MIDI cycle takes";
        if (!overlap.empty())
        {
            // The track scheduler resolves controller ownership across clips and
            // restores a lane when its owning clip ends. Concatenating authored
            // clip events would extend CC/pedal values across that boundary.
            MidiTimeline prior;
            prior.build(t.clips);
            folder.notes = prior.notesInRange(a, b);
            folder.controls = prior.controlsBefore(a, false);
            for (const auto& event : prior.events())
            {
                if (event.beat >= b)
                    break;
                if (event.beat < a)
                    continue;
                if (auto ctrl = readMidiControl(event.message, event.beat - a))
                {
                    // The scheduler emits a comp re-latch after its previously
                    // captured voices and before ordinary incoming note-ons.
                    ctrl->restoreSostenuto = ctrl->type == MidiControlType::cc && ctrl->number == 66 &&
                                             ctrl->value >= 64 && event.order == 5;
                    folder.controls.push_back(*ctrl);
                }
            }
        }
    }
    if (auto r = midiComp::create(folder, overlap.empty() ? "Silence" : "Prior arrangement"); r.failed())
        return r;
    String relative;
    if (auto r = collectedMidi(s, c, relative); r.failed())
        return r;
    const double local = a - folder.beat;
    int lastFull = -1;
    // Append in one batch; rebuilding the entire folder per pass would be quadratic.
    for (size_t i = 0; i < c.takes.size(); ++i)
    {
        auto take = c.takes[i];
        take.file = relative;
        if (take.start < -1.e-9 || take.start + take.length > b - a + 1.e-8 || take.length <= 0)
            return failure("a pass falls outside the loop.");
        if (std::abs(take.start) < 1.e-9 && std::abs(take.length - (b - a)) < 1.e-8)
            lastFull = int(i);
        take.start += folder.midiComp.viewStart + local;
        folder.midiComp.takes.push_back(std::move(take));
    }
    if (auto r = midiComp::rebuild(folder); r.failed())
        return r;
    if (lastFull >= 0)
    {
        if (auto r = midiComp::selectRange(folder, c.takes[size_t(lastFull)].id, local, local + b - a);
            r.failed())
            return r;
    }
    else
        for (const auto& p : c.takes)
            if (auto r = midiComp::selectRange(folder, p.id, local + p.start, local + p.start + p.length);
                r.failed())
                return r;
    auto result = t.clips;
    int selected = -1;
    if (containing)
    {
        selected = int(overlap.front());
        result[overlap.front()] = std::move(folder);
    }
    else
    {
        result.clear();
        for (const auto& old : t.clips)
        {
            if (old.beat >= b || old.beat + old.length <= a)
            {
                result.push_back(old);
                continue;
            }
            if (old.beat < a)
            {
                Clip left;
                if (auto r = midiComp::slice(old, 0, a - old.beat, left); r.failed())
                    return r;
                result.push_back(std::move(left));
            }
            if (old.beat + old.length > b)
            {
                Clip right;
                if (auto r = midiComp::slice(old, b - old.beat, old.length, right); r.failed())
                    return r;
                right.id = Uuid().toString();
                result.push_back(std::move(right));
            }
        }
        selected = int(result.size());
        result.push_back(std::move(folder));
    }
    if (auto r = saveWorkingVersion(s, "Before MIDI cycle recording"); r.failed())
        return r;
    t.clips.swap(result);
    s.bars = std::max(s.bars, ConductorMap(s).barsForEnd(b));
    clipIndex = selected;
    if (changed)
        *changed = true;
    return Result::ok();
}
} // namespace studio
