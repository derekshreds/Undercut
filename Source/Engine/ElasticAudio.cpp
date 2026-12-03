#include "ElasticAudio.h"
#include "../Model/PublishFile.h"
#include "ElasticStretch.h"
#include "ResamplingKernel.h"
#include "../Model/Comp.h"
#include "../Model/Conductor.h"
#include "../Model/Elastic.h"
#include "../Model/WaveExtent.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <map>
#include <filesystem>
#include <mutex>

namespace studio::elasticAudio
{
namespace
{
using Frame = std::int64_t;
using juce::File;
using juce::Result;
using juce::String;
constexpr Frame maxAssetBytes = Frame(2) * 1024 * 1024 * 1024 - 65536;
constexpr Frame cacheBudget = Frame(4) * 1024 * 1024 * 1024;
constexpr Frame diskReserve = Frame(128) * 1024 * 1024;

struct FileStream final : juce::InputStream
{
    juce::FileInputStream stream;
    const Cancel& cancel;
    bool aborted = false;
    FileStream(const File& f, const Cancel& c) : stream(f), cancel(c) {}
    juce::int64 getTotalLength() override { return stream.getTotalLength(); }
    juce::int64 getPosition() override { return stream.getPosition(); }
    bool setPosition(juce::int64 p) override { return stream.setPosition(p); }
    bool isExhausted() override { return aborted || stream.isExhausted(); }
    int read(void* dest, int bytes) override
    {
        if (cancel && cancel())
        {
            aborted = true;
            return 0;
        }
        return stream.read(dest, bytes);
    }
};
Result hashFile(const File& file, const Cancel& cancel, String& hash, SourceHashes* hashes = nullptr)
{
    if (cancel && cancel())
        return Result::fail("Elastic preparation canceled.");
    const auto bytes = file.getSize();
    const auto modified = file.getLastModificationTime();
    const auto id = file.getFileIdentifier();
    if (hashes)
    {
        const auto found = hashes->files.find(file.getFullPathName());
        if (found != hashes->files.end() && found->second.bytes == bytes &&
            found->second.modified == modified && found->second.id == id)
        {
            hash = found->second.digest;
            return Result::ok();
        }
    }
    FileStream input(file, cancel);
    if (!input.stream.openedOk())
        return Result::fail("Cannot open elastic source: " + file.getFileName());
    const auto length = input.getTotalLength();
    juce::BufferedInputStream buffered(input, 128 * 1024);
    hash = juce::SHA256(buffered, length).toHexString();
    if (input.aborted)
        return Result::fail("Elastic preparation canceled.");
    if (buffered.getPosition() != length || file.getSize() != bytes ||
        file.getLastModificationTime() != modified || file.getFileIdentifier() != id)
        return Result::fail("Elastic media changed or could not be read completely: " + file.getFileName());
    if (hashes)
        hashes->files[file.getFullPathName()] = {bytes, modified, id, hash};
    return Result::ok();
}

struct Media
{
    File file;
    String fingerprint;
    std::unique_ptr<juce::AudioFormatReader> reader;
    std::shared_ptr<ResamplingKernel> kernel;
};
struct SourceWindow
{
    Media* media;
    double start, end, fileOffset, takeStart;
    Frame firstFrame, endFrame;
    juce::Range<double> fadeIn, fadeOut;
};
float fade(double position, juce::Range<double> window, bool rising)
{
    if (!window.contains(position))
        return 1.f;
    const double a = juce::MathConstants<double>::halfPi * (position - window.getStart()) / window.getLength();
    return float(rising ? std::sin(a) : std::cos(a));
}

struct Stack
{
    std::map<String, Media> assets;
    std::vector<SourceWindow> windows;
    juce::AudioBuffer<float> scratch;
    int channels = 1;
    double rate = 0, first = 0, end = 0;
    Result open(const Clip& c, const Session& s, juce::AudioFormatManager& formats, const Cancel& cancel,
                SourceHashes* hashes, bool headersOnly = false)
    {
        auto openFile = [&](const String& name) -> Result
        {
            if (assets.count(name))
                return Result::ok();
            auto& m = assets[name];
            m.file = s.folder.getChildFile(name);
            if (!m.file.isAChildOf(s.folder))
                return Result::fail("Elastic media must be collected inside the project.");
            if (waveExtent::isWavePath(m.file))
                if (auto checked = waveExtent::verify(m.file); checked.failed()) return checked;
            if (!headersOnly)
                if (auto r = hashFile(m.file, cancel, m.fingerprint, hashes); r.failed())
                    return r;
            m.reader.reset(formats.createReaderFor(m.file));
            if (!m.reader || m.reader->lengthInSamples <= 0 || m.reader->numChannels == 0 ||
                !(m.reader->sampleRate >= 4000. && m.reader->sampleRate <= 768000.))
                return Result::fail("Unsupported or missing elastic source: " + name);
            rate = std::max(rate, std::round(m.reader->sampleRate));
            channels = std::max(channels, int(std::min(2u, m.reader->numChannels)));
            return Result::ok();
        };
        if (c.takes.empty())
        {
            if (auto r = openFile(c.file); r.failed())
                return r;
            auto& m = assets.at(c.file);
            end = m.reader->lengthInSamples / m.reader->sampleRate;
            windows.push_back({&m, 0, end, 0, 0, 0, m.reader->lengthInSamples, {}, {}});
        }
        else
        {
            std::vector<double> ends;
            for (const auto& t : c.takes)
            {
                if (auto r = openFile(t.file); r.failed())
                    return r;
                const auto& reader = *assets.at(t.file).reader;
                ends.push_back(t.start + std::max(0., reader.lengthInSamples / reader.sampleRate - t.offset));
            }
            for (const auto& slice : comp::audioSlices(c, ends))
            {
                const auto& t = c.takes[slice.take];
                auto& m = assets.at(t.file);
                auto frame = [&](double pos)
                {
                    return std::clamp<Frame>(Frame(std::ceil(pos * m.reader->sampleRate - 1.e-7)), 0,
                                             m.reader->lengthInSamples);
                };
                windows.push_back({&m, slice.start, slice.end, t.offset, t.start, frame(t.offset),
                                   t.length < 0 ? m.reader->lengthInSamples : frame(t.offset + t.length),
                                   slice.fadeIn, slice.fadeOut});
                first = std::min(first, slice.start);
                end = std::max(end, slice.end);
            }
        }
        return Result::ok();
    }
    void prepareKernels()
    {
        std::map<double, std::shared_ptr<ResamplingKernel>> kernels;
        for (auto& [name, m] : assets)
        {
            auto& k = kernels[m.reader->sampleRate];
            if (!k)
                k = std::make_shared<ResamplingKernel>(m.reader->sampleRate, rate);
            m.kernel = k;
        }
    }
    bool read(double startSeconds, Frame at, int count, float* const* dest)
    {
        for (int ch = 0; ch < channels; ++ch)
            std::fill_n(dest[ch], count, 0.f);
        const auto grid = [&](double sec) { return Frame(std::ceil((sec - startSeconds) * rate - 1.e-7)); };
        const double start = startSeconds + double(at) / rate,
                     stopTime = startSeconds + double(at + count) / rate;
        auto it = std::lower_bound(windows.begin(), windows.end(), start,
                                   [](const auto& w, double sec) { return w.end < sec; });
        for (; it != windows.end() && it->start <= stopTime; ++it)
        {
            const auto& w = *it;
            const Frame a = std::max(at, grid(w.start)), b = std::min(at + count, grid(w.end));
            if (b <= a)
                continue;
            auto& m = *w.media;
            const double sr = m.reader->sampleRate, step = sr / rate;
            const double position = (startSeconds - w.takeStart + w.fileOffset) * sr + double(a) * step;
            const double nearestFrame = std::round(position);
            const bool direct = step == 1. && std::abs(position - nearestFrame) < 1.e-7;
            // Direct reads use integer frames. Size the buffer from that same frame so a
            // source boundary rounded through JSON cannot drop the last sample of a read.
            const double pos = direct ? nearestFrame : position;
            const int left = direct ? 0 : m.kernel->length() / 2 - 1,
                      right = direct ? 0 : m.kernel->length() / 2;
            const Frame base = std::max(w.firstFrame, Frame(std::floor(pos)) - left);
            const Frame stop = std::min(w.endFrame, Frame(std::floor(pos + (b - a - 1) * step)) + right + 1);
            if (stop <= base)
                continue;
            const int n = int(stop - base);
            scratch.setSize(std::min(2, int(m.reader->numChannels)), n, false, false, true);
            if (!m.reader->read(&scratch, 0, n, base, true, m.reader->numChannels > 1))
                return false;
            for (Frame i = a; i < b; ++i)
            {
                const double sample = pos + (i - a) * step, sec = startSeconds + double(i) / rate;
                const float gain = fade(sec, w.fadeIn, true) * fade(sec, w.fadeOut, false);
                for (int ch = 0; ch < channels; ++ch)
                {
                    const auto* raw = scratch.getReadPointer(std::min(ch, scratch.getNumChannels() - 1));
                    const Frame centre = Frame(std::floor(sample));
                    const int here = int(centre - base);
                    const int nearest = int(std::llround(sample) - base);
                    const float v = direct ? (nearest >= 0 && nearest < n ? raw[nearest] : 0.f)
                                           : m.kernel->read(raw, n, here - left, sample - centre);
                    dest[ch][i - at] += gain * v;
                }
            }
        }
        return true;
    }
};

bool isCancelled(const Cancel& c) { return c && c(); }
struct Plan
{
    double originBeat = 0, originSeconds = 0, startSource = 0, endSource = 0;
    Frame inFrames = 0, outFrames = 0;
};
Result makePlan(const Clip& c, const ConductorMap& map, const Stack& src, Plan& p)
{
    const auto& e = c.elastic;
    p.startSource = !e.enabled || e.markers.empty() ? src.first : e.markers.front().sourceSeconds;
    p.endSource = !e.enabled || e.markers.empty() ? src.end : e.markers.back().sourceSeconds;
    p.originBeat = c.beat - e.viewStart;
    double duration = p.endSource - p.startSource;
    if (e.enabled)
    {
        if (e.markers.size() < 2)
            return Result::fail("Elastic warp needs two anchors.");
        const auto first = p.originBeat + e.markers.front().beat, last = p.originBeat + e.markers.back().beat;
        p.originSeconds = map.beatToSeconds(first);
        duration = map.secondsBetween(first, last);
    }
    else
        p.originSeconds = map.beatToSeconds(c.beat) - (c.offset - p.startSource);
    if (!std::isfinite(duration) || duration <= 0. || !(p.endSource > p.startSource))
        return Result::fail("Elastic source or destination window is empty.");
    if (duration * src.rate * src.channels * 4. > double(maxAssetBytes))
        return Result::fail("This elastic render exceeds the 2 GiB per-asset cache limit.");
    p.inFrames = std::max<Frame>(1, std::llround((p.endSource - p.startSource) * src.rate));
    p.outFrames = std::max<Frame>(1, std::llround(duration * src.rate));
    return Result::ok();
}

String cacheName(const Clip& c, const Session& s, const Stack& src, const Plan& p)
{
    juce::MemoryOutputStream key;
    key.writeString("Undercut elastic 2, integral-source reads, pre-resampled pitch, Signalsmith Stretch 1.4.0, Linear 0.6.4");
#if defined(SIGNALSMITH_USE_ACCELERATE)
    key.writeString("Accelerate");
#elif defined(SIGNALSMITH_USE_PFFFT)
    key.writeString("PFFFT");
#else
    key.writeString("portable");
#endif
    key.writeDouble(src.rate);
    key.writeInt(src.channels);
    key.writeDouble(p.startSource);
    key.writeDouble(p.endSource);
    key.writeInt64(p.outFrames);
    key.writeDouble(c.elastic.pitchSemitones);
    key.writeBool(c.elastic.enabled);
    if (c.elastic.enabled)
    {
        key.writeDouble(p.originBeat);
        key.writeDouble(s.bpm);
        key.writeInt(int(s.tempos.size()));
        for (const auto& t : s.tempos)
        {
            key.writeDouble(t.beat);
            key.writeDouble(t.bpm);
            key.writeBool(t.rampToNext);
            if(t.incomingBpm!=0.){key.writeString("incomingBpm");key.writeDouble(t.incomingBpm);}
        }
        key.writeInt(int(c.elastic.markers.size()));
        for (const auto& m : c.elastic.markers)
        {
            key.writeDouble(m.beat);
            key.writeDouble(m.sourceSeconds);
            key.writeDouble(m.tempoRatioToNext);
        }
    }
    key.writeInt(int(src.windows.size()));
    for (const auto& w : src.windows)
    {
        key.writeString(w.media->fingerprint);
        for (double x : {w.start, w.end, w.takeStart, w.fileOffset, w.fadeIn.getStart(), w.fadeIn.getEnd(),
                         w.fadeOut.getStart(), w.fadeOut.getEnd()})
            key.writeDouble(x);
        key.writeInt64(w.firstFrame);
        key.writeInt64(w.endFrame);
    }
    return juce::SHA256(key.getData(), key.getDataSize()).toHexString() + ".wav";
}

Snapshot::SourceStamp stamp(const File& file)
{
    return {file, file.getSize(), file.getLastModificationTime(), file.getFileIdentifier()};
}

bool sameStamp(const Snapshot::SourceStamp& a, const Snapshot::SourceStamp& b)
{
    return a.id == b.id && a.modified == b.modified && a.bytes == b.bytes;
}

// Active mappings keep a stable source even if the project moves. A writer
// never selects a process-local pinned file for ordinary cache eviction.
struct CacheRegistry
{
    struct Mapping
    {
        Snapshot::SourceStamp file;
        std::weak_ptr<juce::MemoryMappedAudioFormatReader> audio;
        bool expired() const noexcept { return audio.expired(); }
    };
    std::mutex guard;
    std::map<String, Mapping> pinned;
    std::map<String, std::weak_ptr<std::timed_mutex>> writers;
    static CacheRegistry& get()
    {
        static CacheRegistry registry;
        return registry;
    }
    template <class Map> static void removeExpired(Map& map)
    {
        for (auto it = map.begin(); it != map.end();)
            if (it->second.expired())
                it = map.erase(it);
            else
                ++it;
    }
    std::shared_ptr<std::timed_mutex> writer(const File& dir)
    {
        std::lock_guard<std::mutex> g(guard);
        removeExpired(writers);
        auto& ref = writers[dir.getFullPathName()];
        auto lock = ref.lock();
        if (!lock)
        {
            lock = std::make_shared<std::timed_mutex>();
            ref = lock;
        }
        return lock;
    }
    bool inUse(const File& file)
    {
        std::lock_guard<std::mutex> g(guard);
        auto it = pinned.find(file.getFullPathName());
        return it != pinned.end() && !it->second.expired();
    }
    void publish(const Snapshot::SourceStamp& file, std::shared_ptr<juce::MemoryMappedAudioFormatReader>& audio)
    {
        std::lock_guard<std::mutex> g(guard);
        removeExpired(pinned);
        auto& entry = pinned[file.file.getFullPathName()];
        if (sameStamp(file, entry.file))
            if (auto prior = entry.audio.lock())
            {
                audio = std::move(prior);
                return;
            }
        entry = {file, audio};
    }
};
Result makeSpace(const File& dir, Frame bytes)
{
    auto files = dir.findChildFiles(File::findFiles, false, "*.wav");
    std::sort(files.begin(), files.end(), [](const File& a, const File& b)
              { return a.getLastModificationTime() < b.getLastModificationTime(); });
    Frame used = 0;
    for (const auto& f : files)
        used += f.getSize();
    for (const auto& f : files)
    {
        if (used + bytes <= cacheBudget && dir.getBytesFreeOnVolume() >= bytes + diskReserve)
            break;
        const auto name = f.getFileNameWithoutExtension();
        if (name.length() != 64 || !name.containsOnly("0123456789abcdef"))
            continue;
        if (CacheRegistry::get().inUse(f))
            continue;
        const auto size = f.getSize();
        if (f.deleteFile())
            used -= size;
    }
    if (used + bytes > cacheBudget || dir.getBytesFreeOnVolume() < bytes + diskReserve)
        return Result::fail("Insufficient space for the elastic audio cache.");
    return Result::ok();
}
template <class Generate>
Result cachePcm(const File& output, double rate, int channels, Frame frames, Asset& result,
                const Cancel& cancel, Generate&& generate)
{
    const auto dir = output.getParentDirectory();
    const auto expectedBytes = frames * channels * 4;
    const auto completePcm = [expectedBytes](const File& file)
    {
        juce::FileInputStream stream(file);
        waveExtent::DataChunk data;
        return stream.openedOk() && waveExtent::locateData(stream, data).wasOk() && data.bytes == expectedBytes;
    };
    auto openPrepared = [&]
    {
        const auto file = stamp(output);
        if (file.bytes < expectedBytes || !completePcm(output))
            return false;
        std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader(
            juce::WavAudioFormat().createMemoryMappedReader(output));
        if (!reader || !reader->mapEntireFile() || reader->lengthInSamples != frames ||
            !reader->usesFloatingPointData || reader->numChannels != unsigned(channels) ||
            reader->sampleRate != rate || !sameStamp(file, stamp(output)))
            return false;
        result.audio = std::move(reader);
        CacheRegistry::get().publish(file, result.audio);
        result.file = output;
        return true;
    };
    if (openPrepared())
        return Result::ok();
    // Serialize publication and eviction for this project, including another
    // process rendering stems from the same session. Cancellation remains responsive.
    auto writerGate = CacheRegistry::get().writer(dir);
    std::unique_lock<std::timed_mutex> threadLock(*writerGate, std::defer_lock);
    while (!threadLock.try_lock_for(std::chrono::milliseconds(40)))
        if (isCancelled(cancel))
            return Result::fail("Elastic preparation canceled.");
    juce::InterProcessLock lock("Undercut Elastic " +
                                juce::String::toHexString(dir.getFullPathName().hashCode64()));
    const auto lockStart = std::chrono::steady_clock::now();
    while (!lock.enter(40))
    {
        if (isCancelled(cancel))
            return Result::fail("Elastic preparation canceled.");
        if (std::chrono::steady_clock::now() - lockStart > std::chrono::seconds(60))
            return Result::fail("Could not acquire the elastic cache writer lock.");
    }
    struct Unlock
    {
        juce::InterProcessLock& lock;
        ~Unlock() { lock.exit(); }
    } unlock{lock};
    if (openPrepared())
        return Result::ok();
    if (auto r = makeSpace(dir, expectedBytes + 4096); r.failed())
        return r;
    studio::StagingFile temp(output);
    auto stream = temp.getFile().createOutputStream();
    if (!stream || !stream->openedOk())
        return Result::fail("Cannot create the elastic cache audio.");
    std::unique_ptr<juce::OutputStream> streamBase = std::move(stream);
    const auto opts = juce::AudioFormatWriterOptions()
                          .withSampleRate(rate)
                          .withNumChannels(channels)
                          .withBitsPerSample(32)
                          .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = juce::WavAudioFormat().createWriterFor(streamBase, opts);
    if (!writer)
        return Result::fail("Cannot write floating-point elastic audio.");
    const auto rendered = generate(*writer);
    writer.reset();
    if (rendered.failed())
        return rendered;
    if (!completePcm(temp.getFile()))
        return Result::fail("Elastic cache render is incomplete.");
    if (isCancelled(cancel))
        return Result::fail("Elastic preparation canceled.");
    if (!temp.overwriteTargetFileWithTemporary())
        return Result::fail("Could not publish the elastic cache audio.");
    return openPrepared() ? Result::ok() : Result::fail("Could not map the prepared elastic audio.");
}

} // namespace

Result sourceBounds(const Session& s, const Clip& c, juce::Range<double>& bounds)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    Stack source;
    if (auto r = source.open(c, s, formats, {}, nullptr, true); r.failed())
        return r;
    if (source.windows.empty())
        return Result::fail("This audio clip has no playable source.");
    bounds = {std::max(0., source.windows.front().start), source.end};
    return Result::ok();
}

bool needsPreparation(const Clip& c, const ConductorMap& map)
{
    if (c.elastic.pitchSemitones != 0.)
        return true;
    if (!c.elastic.enabled)
        return false;
    if (elastic::validate(c).failed())
        return true;
    const auto& e = c.elastic;
    const double anchor = c.beat - e.viewStart;
    const double start = e.markers.front().beat, end = e.markers.back().beat;
    const double base = e.markers.front().sourceSeconds;
    auto same = [&](double material)
    {
        return std::abs(elastic::mapSourceAt(e, material) - base -
                        map.secondsBetween(anchor + start, anchor + material)) < 1.e-9;
    };
    double last = start;
    size_t i = 1;
    while (last < end)
    {
        const double nextConductor = map.nextTempoBeat(anchor + last) - anchor;
        double next = e.markers[i].beat;
        if (nextConductor > last + 1.e-10)
            next = std::min(next, nextConductor);
        if (!same((last + next) * .5) || !same(next))
            return true;
        if (next == e.markers[i].beat)
            ++i;
        last = next;
    }
    return false;
}

namespace
{
Result prepareCached(const Session& s, const ConductorMap& map, const Clip& c, Asset& result, const Cancel& cancel,
                     SourceHashes* hashes, const File& cacheDirectory)
{
    result = {};
    if (auto r = elastic::validate(c); r.failed())
        return r;
    if (!needsPreparation(c, map))
        return Result::ok();
    if (isCancelled(cancel))
        return Result::fail("Elastic preparation canceled.");
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    Stack src;
    if (auto r = src.open(c, s, formats, cancel, hashes); r.failed())
        return r;
    Plan p;
    if (auto r = makePlan(c, map, src, p); r.failed())
        return r;
    auto dir = cacheDirectory == File{} ? s.folder.getChildFile("Cache/Elastic/v1") : cacheDirectory;
    if (cacheDirectory != File{} && dir.isSymbolicLink())
        return Result::fail("The temporary elastic cache is a link.");
    if (dir.createDirectory().failed() || !dir.hasWriteAccess())
    {
        if (cacheDirectory != File{}) return Result::fail("Could not open the temporary elastic cache.");
        std::error_code error;
        auto tempDir = std::filesystem::temp_directory_path(error);
        if (error)
            return Result::fail("Cannot locate a temporary elastic cache.");
        dir = File(String::fromUTF8(tempDir.u8string().c_str())).getChildFile("Undercut/Elastic/v1");
        if (auto r = dir.createDirectory(); r.failed())
            return r;
    }
    const auto output = dir.getChildFile(cacheName(c, s, src, p));
    result.originSeconds = p.originSeconds;
    const auto made = cachePcm(
        output, src.rate, src.channels, p.outFrames, result, cancel,
        [&](juce::AudioFormatWriter& writer) -> Result
        {
            src.prepareKernels();
            auto curve = [&](double frame)
            {
                if (!c.elastic.enabled)
                    return frame;
                const auto material = map.secondsToBeat(p.originSeconds + frame / src.rate) - p.originBeat;
                return (elastic::mapSourceAt(c.elastic, material) - p.startSource) * src.rate;
            };
            std::vector<Frame> boundaries;
            if (c.elastic.enabled)
            {
                auto mark = [&](double beat)
                { boundaries.push_back(std::llround((map.beatToSeconds(beat) - p.originSeconds) * src.rate)); };
                for (const auto& point : c.elastic.markers)
                    mark(p.originBeat + point.beat);
                for (const auto& t : s.tempos)
                    mark(t.beat);
                std::sort(boundaries.begin(), boundaries.end());
            }
            const auto err = stretch::render(
                src.rate, src.channels, p.inFrames, p.outFrames, c.elastic.pitchSemitones, curve,
                [&](Frame at, int n, float* const* dest) { return src.read(p.startSource, at, n, dest); },
                [&](const float* const* data, int n)
                { return writer.writeFromFloatArrays(data, src.channels, n); },
                [&] { return isCancelled(cancel); }, boundaries);
            if (!err.empty())
                return Result::fail(err);
            for (const auto& [name, m] : src.assets)
            {
                String fingerprint;
                if (auto r = hashFile(m.file, cancel, fingerprint); r.failed())
                    return r;
                if (fingerprint != m.fingerprint)
                    return Result::fail("Source changed during elastic preparation: " + name);
            }
            return Result::ok();
        });
    if (made.wasOk())
    {
        result.source = result.audio;
        result.sourceFile = result.file;
    }
    return made;
}
} // namespace

Result prepare(const Session& s, const ConductorMap& map, const Clip& c, Asset& result, const Cancel& cancel,
               SourceHashes* hashes)
{
    return prepareCached(s, map, c, result, cancel, hashes, {});
}

Result prepareTransient(const Session& s, const ConductorMap& map, const Clip& c, Asset& result,
                        const File& cacheDirectory, const Cancel& cancel, SourceHashes* hashes)
{
    if (cacheDirectory == File{}) return Result::fail("Choose a temporary elastic cache directory.");
    return prepareCached(s, map, c, result, cancel, hashes, cacheDirectory);
}

Result prepareRate(Asset& asset, double rate, const Cancel& cancel)
{
    if (!asset.source || rate == 0 || rate == asset.audio->sampleRate)
        return Result::ok();
    if (!(rate >= 4000. && rate <= 768000.))
        return Result::fail("Unsupported elastic playback sample rate.");
    const auto original = asset.source;
    asset.audio = asset.source;
    asset.file = asset.sourceFile;
    if (original->sampleRate == rate || rate != std::round(rate))
        return Result::ok();
    const double step = original->sampleRate / rate;
    const int channels = int(original->numChannels);
    const Frame frames = Frame(std::ceil(original->lengthInSamples / step - 1.e-9));
    // Very large assets retain the mapped canonical source and the normal
    // bounded playback SRC when another full-rate cache would exceed quota.
    if (frames <= 0 || frames > maxAssetBytes / (channels * 4))
        return Result::ok();
    juce::MemoryOutputStream key;
    key.writeString("Undercut elastic-rate PCM 1");
    key.writeString(asset.sourceFile.getFileName());
    key.writeDouble(rate);
    const auto file =
        asset.sourceFile.getSiblingFile(juce::SHA256(key.getData(), key.getDataSize()).toHexString() + ".wav");
    auto result =
        cachePcm(file, rate, channels, frames, asset, cancel,
                 [&](juce::AudioFormatWriter& writer)
                 {
                     ResamplingKernel kernel(original->sampleRate, rate);
                     const int left = kernel.length() / 2 - 1, right = kernel.length() / 2;
                     juce::AudioBuffer<float> out(channels, 1024), input;
                     for (Frame at = 0; at < frames;)
                     {
                         if (isCancelled(cancel))
                             return Result::fail("Elastic preparation canceled.");
                         const int n = int(std::min<Frame>(1024, frames - at));
                         const Frame first = std::max<Frame>(0, Frame(std::floor(at * step)) - left);
                         const Frame last = std::min<Frame>(original->lengthInSamples,
                                                            Frame(std::floor((at + n - 1) * step)) + right + 1);
                         const int count = int(last - first);
                         input.setSize(channels, count, false, false, true);
                         if (!original->read(&input, 0, count, first, true, channels > 1))
                             return Result::fail("Could not read elastic PCM for rate conversion.");
                         for (int ch = 0; ch < channels; ++ch)
                             for (int i = 0; i < n; ++i)
                             {
                                 const double position = (at + i) * step;
                                 const Frame whole = Frame(std::floor(position));
                                 out.setSample(ch, i,
                                               kernel.read(input.getReadPointer(ch), count,
                                                           int(whole - first) - left, position - whole));
                             }
                         if (!writer.writeFromAudioSampleBuffer(out, 0, n))
                             return Result::fail("Could not write playback-rate elastic PCM.");
                         at += n;
                     }
                     return Result::ok();
                 });
    if (result.failed() && result.getErrorMessage() == "Insufficient space for the elastic audio cache.")
        return Result::ok();
    return result;
}

namespace
{
String visibleRecipe(const Session& s, const Clip& c)
{
    juce::MemoryOutputStream key;
    key.writeString(s.folder.getFullPathName());
    key.writeString(c.file);
    key.writeDouble(c.beat);
    key.writeDouble(c.offset);
    key.writeDouble(c.compOrigin);
    key.writeDouble(c.crossfadeMs);
    key.writeDouble(c.elastic.viewStart);
    key.writeDouble(c.elastic.pitchSemitones);
    key.writeBool(c.elastic.enabled);
    key.writeInt(int(c.elastic.markers.size()));
    for (const auto& m : c.elastic.markers)
    {
        key.writeDouble(m.beat);
        key.writeDouble(m.sourceSeconds);
        key.writeDouble(m.tempoRatioToNext);
    }
    key.writeInt(int(c.takes.size()));
    for (const auto& t : c.takes)
    {
        key.writeString(t.id);
        key.writeString(t.file);
        key.writeDouble(t.start);
        key.writeDouble(t.offset);
        key.writeDouble(t.length);
    }
    key.writeInt(int(c.compRanges.size()));
    for (const auto& r : c.compRanges)
    {
        key.writeString(r.takeId);
        key.writeDouble(r.start);
        key.writeDouble(r.end);
    }
    key.writeDouble(s.bpm);
    key.writeInt(int(s.tempos.size()));
    for (const auto& t : s.tempos)
    {
        key.writeDouble(t.beat);
        key.writeDouble(t.bpm);
        key.writeBool(t.rampToNext);
            if(t.incomingBpm!=0.){key.writeString("incomingBpm");key.writeDouble(t.incomingBpm);}
    }
    return juce::SHA256(key.getData(), key.getDataSize()).toHexString();
}
} // namespace

const Asset* Snapshot::find(const Session& s, const Clip& c) const
{
    const auto it = entries.find(c.id);
    if (it == entries.end() || it->second.recipe != visibleRecipe(s, c) || !it->second.asset.audio)
        return nullptr;
    for (const auto& src : it->second.sources)
    {
        if (!sameStamp(src, stamp(src.file)))
            return nullptr;
    }
    return &it->second.asset;
}

void Snapshot::remember(const Session& s, const Clip& c, const Asset& asset)
{
    Entry entry{visibleRecipe(s, c), asset, {}};
    if (c.takes.empty())
        entry.sources.push_back(stamp(s.folder.getChildFile(c.file)));
    else
        for (const auto& t : c.takes)
            entry.sources.push_back(stamp(s.folder.getChildFile(t.file)));
    entry.sources.push_back(stamp(asset.sourceFile));
    if (asset.file != asset.sourceFile)
        entry.sources.push_back(stamp(asset.file));
    entries[c.id] = std::move(entry);
}

Result stage(const Session& s, const Cancel& cancel, Snapshot* snapshot, double deviceRate, const File& cacheDirectory)
{
    const ConductorMap map(s);
    SourceHashes hashes;
    for (const auto& track : s.tracks)
        if (track.type == "audio")
            for (const auto& c : track.clips)
            {
                if (!needsPreparation(c, map))
                    continue;
                Asset asset;
                if (auto r = prepareCached(s, map, c, asset, cancel, &hashes, cacheDirectory); r.failed())
                    return r;
                if (auto r = prepareRate(asset, deviceRate, cancel); r.failed())
                    return r;
                if (snapshot)
                    snapshot->remember(s, c, asset);
                if (s.renderRate != deviceRate && s.renderRate != asset.audio->sampleRate)
                    if (auto r = prepareRate(asset, s.renderRate, cancel); r.failed())
                        return r;
            }
    return Result::ok();
}

Result stage(const Session& s, const Cancel& cancel, Snapshot* snapshot, double deviceRate)
{
    return stage(s, cancel, snapshot, deviceRate, {});
}
} // namespace studio::elasticAudio
