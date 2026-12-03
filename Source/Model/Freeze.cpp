#include "Freeze.h"
#include "FreezeContent.h"
#include "Conductor.h"
#include "InstrumentOutputs.h"
#include "WaveExtent.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <filesystem>
#include <map>
#include <set>
#include <tuple>

namespace studio::freeze
{
namespace
{
using namespace juce;
using Frame = std::int64_t;
bool leaf(const Track &t)
{
    return t.type == "audio" || t.type == "midi";
}
bool hex(const String &s, int length)
{
    return s.length() == length && s.containsOnly("0123456789abcdef");
}
String rootName(const TrackFreeze &f)
{
    return "Sources/Freezes/" + f.id + "/";
}
bool safeRelative(const String &s)
{
    if (s.isEmpty() || s.startsWithChar('/') || s.startsWithChar('~') || s.containsAnyOf("\\:<>|\"*?") ||
        s.endsWithChar('/') || s.contains("//"))
        return false;
    auto parts = StringArray::fromTokens(s, "/", "");
    for (auto part : parts)
    {
        if (part == "." || part == ".." || part.endsWithChar('.') || part.endsWithChar(' '))
            return false;
        const auto base = part.upToFirstOccurrenceOf(".", false, false).toUpperCase();
        if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
            (base.length() == 4 && (base.startsWith("COM") || base.startsWith("LPT")) &&
             String("123456789").containsChar(base[3])))
            return false;
        for (auto c : part)
            if (c < 32)
                return false;
    }
    return true;
}
Result resolve(const File &project, const String &relative, File &result)
{
    if (project == File{} || !safeRelative(relative))
        return Result::fail("Invalid project-relative freeze path.");
    namespace fs = std::filesystem;
    std::error_code error;
    auto base = fs::weakly_canonical(fs::u8path(project.getFullPathName().toRawUTF8()), error);
    if (error)
        return Result::fail("Cannot resolve the project folder.");
    auto physical = base;
    for (const auto &component : fs::u8path(relative.toRawUTF8()))
    {
        physical /= component;
        auto type = fs::symlink_status(physical, error);
        if (error == std::errc::no_such_file_or_directory)
            error.clear();
        if (error || fs::is_symlink(type))
            return Result::fail("Freeze assets must stay inside the project, without symbolic links.");
    }
    auto expanded = fs::weakly_canonical(physical, error);
    if (error || expanded != physical)
        return Result::fail("A freeze asset resolves outside its declared project location.");
    result = project.getChildFile(relative);
    return Result::ok();
}
Result structure(const TrackFreeze &f, bool sealed)
{
    const bool alias = f.keyFile == f.mainFile;
    if (!hex(f.id, 32) || f.mainFile != rootName(f) + "Main.wav" ||
        f.keyFile != (f.insertIds.empty() ? f.mainFile : rootName(f) + "Key.wav"))
        return Result::fail("Invalid freeze ID or immutable audio paths.");
    if (f.sampleRate < 4000 || f.sampleRate > 768000 || f.startFrame < 0 || f.frames <= 0 ||
        f.frames > std::numeric_limits<Frame>::max() / 8 ||
        f.startFrame > std::numeric_limits<Frame>::max() - f.frames)
        return Result::fail("Invalid frozen sample rate or frame extent.");
    if (!hex(f.sourceFingerprint, 64) || (sealed && (!hex(f.mainSha256, 64) || !hex(f.keySha256, 64) ||
                                                     (alias && f.keySha256 != f.mainSha256))))
        return Result::fail("Invalid freeze provenance or audio checksum.");
    auto validLead=[&](int frames,const String& hash)
    {return frames>=0 && frames<=268435456 && (frames==0 ? hash.isEmpty() : !sealed || hex(hash,64));};
    if(!validLead(f.mainLatencyFrames,f.mainLeadSha256) || !validLead(f.keyLatencyFrames,f.keyLeadSha256) ||
       f.keyLatencyFrames>f.mainLatencyFrames || (alias && (f.keyLatencyFrames!=f.mainLatencyFrames ||
          (sealed && f.keyLeadSha256!=f.mainLeadSha256))))return Result::fail("Invalid freeze clock or lead-in checksum.");
    std::set<int> outputBuses;
    if(f.outputs.size()>instrumentOutputs::maxAuxiliaryOutputs || (!f.outputs.empty() && f.instrumentId.isEmpty()))
        return Result::fail("Invalid instrument output list in freeze.");
    for(const auto& out:f.outputs)
    {
        if(out.bus<1 || out.bus>instrumentOutputs::maxBusIndex || !outputBuses.insert(out.bus).second || out.name.length()>512 ||
           (out.channels!=1 && out.channels!=2) || (sealed && !hex(out.sha256,64)) ||
           !validLead(f.keyLatencyFrames,out.leadSha256))
            return Result::fail("Invalid instrument output print.");
    }
    std::set<String> ids;
    if (f.instrumentId.isNotEmpty())
        ids.emplace(f.instrumentId);
    for (const auto &id : f.insertIds)
        if (id.isEmpty() || !ids.emplace(id).second)
            return Result::fail("Missing or repeated frozen device instance ID.");
    std::set<String> media;
    for (const auto &source : f.sources)
        if (!safeRelative(source.file) || !hex(source.sha256, 64) || source.bytes <= 0 ||
            !media.emplace(source.file).second)
            return Result::fail("Invalid or repeated freeze source provenance.");
    return Result::ok();
}
String digest(const var &description)
{
    const auto data =
        JSON::toString(description, true); // Same canonical decimal precision as the session file.
    return SHA256(data.toRawUTF8(), data.getNumBytesAsUTF8()).toHexString();
}
struct Inputs
{
    const Session &s;
    int target;
    std::set<String> media;
    std::map<String, int> indices;
    std::map<std::tuple<int, int, bool>, String> memo;
    std::set<std::tuple<int, int, bool>> visiting;
    bool valid = true;
    Inputs(const Session &session, int channel) : s(session), target(channel)
    {
        for (size_t i = 0; i < s.tracks.size(); ++i)
            indices[s.tracks[i].id] = int(i);
    }
    String stage(int i, int count, bool afterFader = false)
    {
        const auto key = std::make_tuple(i, count, afterFader);
        if (auto it = memo.find(key); it != memo.end())
            return it->second;
        if (!visiting.insert(key).second)
        {
            valid = false;
            return {};
        }
        const auto &t = s.tracks[(size_t)i];
        const bool cached = i != target && bool(t.freeze);
        Array<var> data{t.id, t.type};
        int first = 0;
        if (cached)
        {
            const auto &f = *t.freeze;
            // An upstream dry tap reads Key.wav; an actual channel feed starts at its printed prefix.
            const bool dry = count < 0;
            const auto &name = dry ? f.keyFile : f.mainFile;
            data.add(name);
            data.add(dry ? f.keySha256 : f.mainSha256);
            data.add(f.sampleRate);
            data.add(int64(f.startFrame));
            data.add(int64(f.frames));
            media.insert(name);
            const int latency = dry ? f.keyLatencyFrames : f.mainLatencyFrames;
            if(latency>0)
            {
                data.add(latency);
                data.add(dry ? f.keyLeadSha256 : f.mainLeadSha256);
                media.insert(rootName(f)+leadName(f,dry));
            }
            first = (int)f.insertIds.size();
        }
        else if (leaf(t))
        {
            data.add(detail::clips(t));
            if (t.type == "midi")
            {
                data.add(t.instrument);
                std::set<int> activeBuses;
                for(const auto& child:s.tracks)
                    if(child.type=="instrumentOutput" && child.instrumentSourceId==t.id)
                        activeBuses.insert(child.instrumentBus);
                if(!activeBuses.empty())
                {
                    Array<var> layout;
                    for(int bus:activeBuses)layout.add(bus);
                    data.add("instrument output layout");data.add(layout);
                }
                addDevice(data, t.instrumentPlugin, t);
            }
            else
                for (auto &c : t.clips)
                {
                    if (c.file.isNotEmpty())
                        media.insert(c.file);
                    for (const auto &take : c.takes)
                        media.insert(take.file);
                }
        }
        else if(t.type=="instrumentOutput")
        {
            const auto owner=indices.find(t.instrumentSourceId);
            if(owner==indices.end()){valid=false;return {};}
            const auto& parent=s.tracks[size_t(owner->second)];
            data.add(parent.id);data.add(t.instrumentBus);
            if(parent.freeze && owner->second!=target)
            {
                auto& frozen=*parent.freeze;
                auto out=std::find_if(frozen.outputs.begin(),frozen.outputs.end(),[&](const auto& o){return o.bus==t.instrumentBus;});
                if(out==frozen.outputs.end()){valid=false;return {};}
                data.add(out->sha256);data.add(out->leadSha256);data.add(frozen.sampleRate);
                data.add(int64(frozen.frames));data.add(int64(frozen.startFrame));data.add(frozen.keyLatencyFrames);
                media.insert(rootName(frozen)+outputName(out->bus,false));
                if(frozen.keyLatencyFrames)media.insert(rootName(frozen)+outputName(out->bus,true));
            }
            else data.add(stage(owner->second,-1));
        }
        else
        {
            // The dry tap on a return/group is its summed *input*, before that bus's own FX or mixer.
            Array<var> inputs;
            for (size_t j = 0; j < s.tracks.size(); ++j)
            {
                const auto &feeder = s.tracks[j];
                if (feeder.outputId == t.id)
                    inputs.add(var(Array<var>{feeder.id, "primary", feeder.mute,
                                              stage(int(j), (int)feeder.inserts.size(), true)}));
                for (const auto &send : feeder.sends)
                    if (send.enabled && send.targetId == t.id)
                    {
                        Array<var> route{
                            feeder.id, "send", send.preFader, send.gain, detail::curve(send.automation),
                            feeder.mute, stage(int(j), (int)feeder.inserts.size(), !send.preFader)};
                        if (send.balance != 0.f || !send.balanceAutomation.empty())
                        {
                            route.add(send.balance);
                            route.add(detail::curve(send.balanceAutomation));
                        }
                        inputs.add(var(std::move(route)));
                    }
            }
            // Solo routing can change bus contributions even when the soloed track is outside this bus.
            Array<var> solo;
            for (const auto &other : s.tracks)
                if (other.solo)
                    solo.add(other.id);
            data.add(solo);
            data.add(inputs);
        }
        for (int n = first; n < count; ++n)
            addDevice(data, t.inserts[(size_t)n], t);
        if (afterFader)
        {
            data.add(t.gain);
            data.add(t.pan);
            data.add(detail::curve(t.automation));
            if (!t.panAutomation.empty())
            {
                Array<var> pan;
                pan.add("pan-automation");
                pan.add(detail::curve(t.panAutomation));
                data.add(var(pan));
            }
            for (const auto &fx : t.postFx)
                addDevice(data, fx, t);
        }
        visiting.erase(key);
        return memo[key] = digest(data);
    }
    void addDevice(Array<var> &data, const PluginSlot &fx, const Track &t)
    {
        data.add(detail::device(fx, t));
        if (fx.bypass || fx.sidechainTrackId.isEmpty())
            return;
        auto it = indices.find(fx.sidechainTrackId);
        if (it == indices.end())
        {
            data.add("missing key");
            return;
        }
        data.add(stage(it->second, -1));
    }
    String fingerprint(int inserts)
    {
        if (target < 0 || target >= int(s.tracks.size()) || !leaf(s.tracks[(size_t)target]) || inserts < 0 ||
            inserts > int(s.tracks[(size_t)target].inserts.size()))
            return {};
        Array<var> doc{"Undercut freeze inputs 1", s.bpm, conductorSettings(s), stage(target, inserts)};
        return valid ? digest(doc) : String{};
    }
};
class CheckedInput final : public InputStream
{
  public:
    CheckedInput(const File &file, const Cancel &fn) : stream(file), cancel(fn) {}
    int64 getTotalLength() override
    {
        return stream.getTotalLength();
    }
    int64 getPosition() override
    {
        return stream.getPosition();
    }
    bool setPosition(int64 p) override
    {
        return stream.setPosition(p);
    }
    bool isExhausted() override
    {
        return aborted || stream.isExhausted();
    }
    int read(void *dest, int bytes) override
    {
        if (cancel && cancel())
        {
            aborted = true;
            return 0;
        }
        return stream.read(dest, bytes);
    }
    FileInputStream stream;
    const Cancel &cancel;
    bool aborted = false;
};
Result fileHash(const File &file, String &hash, Frame &size, const Cancel &cancel)
{
    const auto fileId = file.getFileIdentifier();
    const auto modified = file.getLastModificationTime();
    CheckedInput in(file, cancel);
    if (!in.stream.openedOk() || (size = in.getTotalLength()) <= 0)
        return Result::fail("Cannot read " + file.getFileName() + ".");
    BufferedInputStream buffered(in, 65536);
    hash = SHA256(buffered, size).toHexString();
    if (in.aborted || (cancel && cancel()))
        return Result::fail("Freeze verification canceled.");
    if (buffered.getPosition() != size || file.getSize() != size || fileId != file.getFileIdentifier() ||
        modified != file.getLastModificationTime())
        return Result::fail("Incomplete or changing freeze media: " + file.getFileName());
    return Result::ok();
}
// WAV readers can trust the data chunk length in a truncated file. Verify the actual physical extent.
Result wavExtent(const File &file, const TrackFreeze &f, const Cancel &cancel)
{
    WavAudioFormat format;
    auto stream = file.createInputStream();
    if (!stream)
        return Result::fail("Could not open " + file.getFileName());
    std::unique_ptr<AudioFormatReader> r(format.createReaderFor(stream.release(), true));
    if (!r || !r->usesFloatingPointData || r->bitsPerSample != 32 || r->numChannels != 2 ||
        r->sampleRate != f.sampleRate || r->lengthInSamples != f.frames)
        return Result::fail("Expected a matching stereo 32-bit float freeze WAV: " + file.getFileName());
    FileInputStream in(file);
    waveExtent::DataChunk data;
    if (waveExtent::locateData(in, data).failed() || !in.setPosition(data.offset))
        return Result::fail("Incomplete freeze WAV: " + file.getFileName());
    if (data.bytes != f.frames * 8)
        return Result::fail("Freeze WAV has the wrong data size.");
    // Over-unity float is valid headroom. A non-finite sample is unsafe anywhere in a printed strip.
    std::array<uint8, 64 * 1024> block;
    for (Frame remaining = data.bytes; remaining > 0;)
    {
        if (cancel && cancel())
            return Result::fail("Freeze verification canceled.");
        const int count = int(std::min(remaining, Frame(block.size())));
        if (in.read(block.data(), count) != count)
            return Result::fail("Truncated freeze audio.");
        for (int j = 0; j < count; j += 4)
            if ((ByteOrder::littleEndianInt(block.data() + j) & 0x7f800000u) == 0x7f800000u)
                return Result::fail("Frozen audio contains a non-finite sample.");
        remaining -= count;
    }
    return Result::ok();
}
Result asset(const File &project, const TrackFreeze &f, bool key, String &sha, const Cancel &cancel, bool staged=false)
{
    File file;
    if (auto r = staged ? resolve(project,key && f.keyFile!=f.mainFile ? "Key.wav" : "Main.wav",file) : resolveFile(project, f, key, file); r.failed())
        return r;
    if (!file.existsAsFile())
        return Result::fail("Missing freeze audio: " + (key ? f.keyFile : f.mainFile));
    if (auto r = wavExtent(file, f, cancel); r.failed())
        return r;
    Frame size = 0;
    return fileHash(file, sha, size, cancel);
}
bool integer(const var &data)
{
    return data.isInt() || data.isInt64();
}
} // namespace
bool prefixMatches(const Track &t) noexcept
{
    if (!t.freeze)
        return true;
    const auto &f = *t.freeze;
    if (!leaf(t) || f.insertIds.size() > t.inserts.size() ||
        (t.type == "midi" ? (f.instrumentId.isEmpty() || t.instrumentPlugin.instanceId != f.instrumentId)
                          : f.instrumentId.isNotEmpty()))
        return false;
    for (size_t i = 0; i < f.insertIds.size(); ++i)
        if (t.inserts[i].instanceId != f.insertIds[i])
            return false;
    auto collides = [&](const PluginSlot &live)
    {
        return (f.instrumentId.isNotEmpty() && live.instanceId == f.instrumentId) ||
               std::find(f.insertIds.begin(), f.insertIds.end(), live.instanceId) != f.insertIds.end();
    };
    for (size_t i = f.insertIds.size(); i < t.inserts.size(); ++i)
        if (collides(t.inserts[i]))
            return false;
    for (const auto &slot : t.postFx)
        if (collides(slot))
            return false;
    return true;
}
bool ownsSlot(const Track &t, int slot) noexcept
{
    return t.freeze &&
           ((slot == -1 && t.type == "midi") || (slot >= 0 && size_t(slot) < t.freeze->insertIds.size()));
}
void thaw(Track &t) noexcept
{
    t.freeze.reset();
}
Result thaw(Session &s, int index)
{
    if (!isPositiveAndBelow(index, int(s.tracks.size())))
        return Result::fail("Choose a track to unfreeze.");
    auto &t = s.tracks[(size_t)index];
    auto saved = std::move(t.freeze);
    t.freeze.reset();
    std::vector<int> order;
    if (auto r = channelRenderOrder(s, order); r.failed())
    {
        t.freeze = std::move(saved);
        return r;
    }
    return Result::ok();
}
String fingerprint(const Session &s, int i, int n)
{
    return Inputs(s, i).fingerprint(n);
}
bool isStale(const Session &s, int i)
{
    if (!isPositiveAndBelow(i, int(s.tracks.size())) || !s.tracks[(size_t)i].freeze)
        return false;
    auto &t = s.tracks[(size_t)i];
    return !prefixMatches(t) ||
           t.freeze->sourceFingerprint != fingerprint(s, i, int(t.freeze->insertIds.size()));
}
Result makeState(const Session &s, int i, int n, int hz, Frame start, Frame frames, TrackFreeze &out,
                 const Cancel &cancel)
{
    if (cancel && cancel())
        return Result::fail("Freeze canceled.");
    Inputs refs(s, i);
    TrackFreeze f;
    f.sourceFingerprint = refs.fingerprint(n);
    if (f.sourceFingerprint.isEmpty())
        return Result::fail("Choose an audio or MIDI source and a valid insert boundary.");
    f.id = Uuid().toString();
    auto &t = s.tracks[(size_t)i];
    f.sampleRate = hz;
    f.startFrame = start;
    f.frames = frames;
    f.mainFile = rootName(f) + "Main.wav";
    f.keyFile = n ? rootName(f) + "Key.wav" : f.mainFile;
    if (t.type == "midi")
    {
        f.instrumentId = t.instrumentPlugin.instanceId;
        for(const auto& child:s.tracks)
            if(child.type=="instrumentOutput" && child.instrumentSourceId==t.id)
                f.outputs.push_back({child.instrumentBus,"Output "+String(child.instrumentBus),{},{},2});
        std::sort(f.outputs.begin(),f.outputs.end(),[](const auto& a,const auto& b){return a.bus<b.bus;});
    }
    for (int k = 0; k < n; ++k)
        f.insertIds.push_back(t.inserts[(size_t)k].instanceId);
    if (auto r = structure(f, false); r.failed())
        return r;
    for (auto &name : refs.media)
    {
        File file;
        FreezeSource src;
        src.file = name;
        if (auto r = resolve(s.folder, name, file); r.failed())
            return r;
        if (auto r = fileHash(file, src.sha256, src.bytes, cancel); r.failed())
            return r;
        f.sources.push_back(std::move(src));
    }
    out = std::move(f);
    return Result::ok();
}
Result checkSources(const File &project, const TrackFreeze &f, const Cancel &cancel)
{
    if (cancel && cancel())
        return Result::fail("Freeze verification canceled.");
    if (auto r = structure(f, false); r.failed())
        return r;
    for (const auto &src : f.sources)
    {
        File file;
        if (auto r = resolve(project, src.file, file); r.failed())
            return r;
        if (file.getSize() != src.bytes)
            return Result::fail("The original freeze source is missing or changed: " + src.file);
        String hash;
        Frame size = 0;
        if (auto r = fileHash(file, hash, size, cancel); r.failed())
            return r;
        if (hash != src.sha256)
            return Result::fail("The original freeze source has changed: " + src.file);
    }
    return Result::ok();
}
Result resolveFile(const File &project, const TrackFreeze &f, bool key, File &path)
{
    if (auto r = structure(f, false); r.failed())
        return r;
    return resolve(project, key ? f.keyFile : f.mainFile, path);
}
String outputName(int bus,bool lead)
{
    return "Output "+String(bus)+(lead?" lead.wav":".wav");
}
Result resolveOutput(const File& project,const TrackFreeze& f,int bus,bool lead,File& path)
{
    if(auto r=structure(f,false);r.failed())return r;
    if(std::none_of(f.outputs.begin(),f.outputs.end(),[&](const auto& out){return out.bus==bus;}))
        return Result::fail("The requested output is absent from the freeze receipt.");
    return resolve(project,rootName(f)+outputName(bus,lead),path);
}
String leadName(const TrackFreeze& f, bool key)
{
    return key && f.keyFile != f.mainFile ? "Key lead.wav" : "Main lead.wav";
}
Result resolveLead(const File& project, const TrackFreeze& f, bool key, File& path)
{
    if (auto r = structure(f, false); r.failed())
        return r;
    return resolve(project, rootName(f) + leadName(f, key), path);
}
static Result seal(const File& project, TrackFreeze& f, const Cancel& cancel, bool staged)
{
    if (auto r = structure(f, false); r.failed())
        return r;
    String main, key;
    if (auto r = asset(project, f, false, main, cancel, staged); r.failed())
        return r;
    if (f.keyFile == f.mainFile)
        key = main;
    else if (auto r = asset(project, f, true, key, cancel, staged); r.failed())
        return r;
    auto lead = [&](bool isKey, int length, String& digest)
    {
        if (!length)
            return Result::ok();
        File file;
        auto location =
            staged ? resolve(project, leadName(f, isKey), file) : resolveLead(project, f, isKey, file);
        if (location.failed())
            return location;
        auto extent = f;
        extent.frames = length;
        if (auto r = wavExtent(file, extent, cancel); r.failed())
            return r;
        Frame bytes = 0;
        return fileHash(file, digest, bytes, cancel);
    };
    String mainLead, keyLead;
    if (auto r = lead(false, f.mainLatencyFrames, mainLead); r.failed())
        return r;
    if (f.keyFile == f.mainFile)
        keyLead = mainLead;
    else if (auto r = lead(true, f.keyLatencyFrames, keyLead); r.failed())
        return r;
    auto outputs=f.outputs;
    for(auto& output:outputs)
    {
        auto check=[&](bool isLead,String& hash) -> Result
        {
            File file;
            auto r=staged?resolve(project,outputName(output.bus,isLead),file):resolveOutput(project,f,output.bus,isLead,file);
            if(r.failed())return r;
            auto extent=f;
            if(isLead)extent.frames=f.keyLatencyFrames;
            if(auto format=wavExtent(file,extent,cancel);format.failed())return format;
            Frame bytes=0;return fileHash(file,hash,bytes,cancel);
        };
        if(auto r=check(false,output.sha256);r.failed())return r;
        if(f.keyLatencyFrames)
            if(auto r=check(true,output.leadSha256);r.failed())return r;
    }
    f.outputs=std::move(outputs);
    f.mainLeadSha256 = mainLead;
    f.keyLeadSha256 = keyLead;
    f.mainSha256 = main;
    f.keySha256 = key;
    return Result::ok();
}
Result sealStaged(const File& stagingFolder, TrackFreeze& f, const Cancel& cancel)
{
    if (!stagingFolder.isDirectory() || stagingFolder.isSymbolicLink())
        return Result::fail("Invalid freeze staging directory.");
    return seal(stagingFolder, f, cancel, true);
}
Result sealMedia(const File& project, TrackFreeze& f, const Cancel& cancel)
{
    return seal(project, f, cancel, false);
}
Result verifyMedia(const File& project, const TrackFreeze& f, const Cancel& cancel)
{
    if (auto r = structure(f, true); r.failed())
        return r;
    auto check = f;
    if (auto r = sealMedia(project, check, cancel); r.failed())
        return r;
    if (check.mainSha256 != f.mainSha256 || check.keySha256 != f.keySha256 ||
        check.mainLeadSha256 != f.mainLeadSha256 || check.keyLeadSha256 != f.keyLeadSha256)
        return Result::fail("Frozen audio differs from its recorded checksum.");
    for(size_t i=0;i<f.outputs.size();++i)
        if(check.outputs[i].sha256!=f.outputs[i].sha256 || check.outputs[i].leadSha256!=f.outputs[i].leadSha256)
            return Result::fail("Frozen instrument output "+String(f.outputs[i].bus)+" differs from its recorded checksum.");
    return Result::ok();
}
Result validateDescriptor(const TrackFreeze &f)
{
    return structure(f, true);
}
Result validate(const Track &t)
{
    if (!t.freeze)
        return Result::ok();
    if (!prefixMatches(t))
        return Result::fail(
            "The frozen instrument or insert order no longer matches this track. Thaw before reordering it.");
    return validateDescriptor(*t.freeze);
}
var encode(const TrackFreeze &f)
{
    auto o = std::make_unique<DynamicObject>();
    auto set = [&](Identifier k, var v) { o->setProperty(k, std::move(v)); };
    set("id", f.id);
    set("stage", f.insertIds.empty() ? "source" : "throughInsert");
    set("mainFile", f.mainFile);
    set("keyFile", f.keyFile);
    set("mainSha256", f.mainSha256);
    set("keySha256", f.keySha256);
    if(f.mainLatencyFrames || f.keyLatencyFrames)
    {
        set("mainLatencyFrames",f.mainLatencyFrames);set("keyLatencyFrames",f.keyLatencyFrames);
        set("mainLeadSha256",f.mainLeadSha256);set("keyLeadSha256",f.keyLeadSha256);
    }
    set("sampleRate", f.sampleRate);
    set("startFrame", int64(f.startFrame));
    set("frames", int64(f.frames));
    set("sourceFingerprint", f.sourceFingerprint);
    set("instrumentId", f.instrumentId);
    Array<var> ids, media;
    for (const auto &id : f.insertIds)
        ids.add(id);
    set("insertIds", ids);
    for (const auto &s : f.sources)
    {
        auto src = std::make_unique<DynamicObject>();
        src->setProperty("file", s.file);
        src->setProperty("bytes", int64(s.bytes));
        src->setProperty("sha256", s.sha256);
        media.add(var(src.release()));
    }
    set("sources", media);
    if(!f.outputs.empty())
    {
        Array<var> outputs;
        for(const auto& print:f.outputs)
        {
            DynamicObject::Ptr item=new DynamicObject;
            item->setProperty("bus",print.bus);item->setProperty("name",print.name);
            item->setProperty("channels",print.channels);item->setProperty("sha256",print.sha256);
            if(print.leadSha256.isNotEmpty())item->setProperty("leadSha256",print.leadSha256);
            outputs.add(var(item.get()));
        }
        set("outputs",outputs);
    }
    return var(o.release());
}
Result decode(const var &data, TrackFreeze &output)
{
    if (!data.isObject() || !integer(data["sampleRate"]) || !integer(data["startFrame"]) ||
        !integer(data["frames"]) || !data["insertIds"].isArray() || !data["sources"].isArray())
        return Result::fail("Malformed freeze record.");
    for (auto key : {"id", "stage", "mainFile", "keyFile", "mainSha256", "keySha256", "sourceFingerprint",
                     "instrumentId"})
        if (!data[key].isString())
            return Result::fail("Missing freeze field: " + String(key));
    TrackFreeze f;
    if(data.hasProperty("mainLatencyFrames") || data.hasProperty("keyLatencyFrames") ||
       data.hasProperty("mainLeadSha256") || data.hasProperty("keyLeadSha256"))
    {
        if(!integer(data["mainLatencyFrames"]) || !integer(data["keyLatencyFrames"]) ||
           !data["mainLeadSha256"].isString() || !data["keyLeadSha256"].isString() ||
           int64(data["mainLatencyFrames"])<0 || int64(data["mainLatencyFrames"])>268435456 ||
           int64(data["keyLatencyFrames"])<0 || int64(data["keyLatencyFrames"])>268435456)
            return Result::fail("Malformed freeze clock provenance.");
        f.mainLatencyFrames=int(data["mainLatencyFrames"]);f.keyLatencyFrames=int(data["keyLatencyFrames"]);
        f.mainLeadSha256=data["mainLeadSha256"].toString();f.keyLeadSha256=data["keyLeadSha256"].toString();
    }
    f.id = data["id"].toString();
    f.mainFile = data["mainFile"].toString();
    f.keyFile = data["keyFile"].toString();
    f.mainSha256 = data["mainSha256"].toString();
    f.keySha256 = data["keySha256"].toString();
    const auto rate = int64(data["sampleRate"]);
    if (rate < 4000 || rate > 768000)
        return Result::fail("Invalid frozen sample rate.");
    f.sampleRate = int(rate);
    f.startFrame = int64(data["startFrame"]);
    f.frames = int64(data["frames"]);
    f.instrumentId = data["instrumentId"].toString();
    if(data.hasProperty("outputs"))
    {
        auto* list=data["outputs"].getArray();
        if(!list || list->size()>instrumentOutputs::maxAuxiliaryOutputs)return Result::fail("Malformed frozen instrument outputs.");
        for(const auto& item:*list)
        {
            if(!item.isObject() || !item["name"].isString() || !integer(item["bus"]) ||
               !integer(item["channels"]) || !item["sha256"].isString() ||
               (item.hasProperty("leadSha256")&&!item["leadSha256"].isString()) ||
               int64(item["bus"])<1 || int64(item["bus"])>instrumentOutputs::maxBusIndex ||
               (int64(item["channels"])!=1 && int64(item["channels"])!=2))
                return Result::fail("Malformed frozen instrument output.");
            f.outputs.push_back({int(item["bus"]),item["name"].toString(),item["sha256"].toString(),
                                 item["leadSha256"].toString(),int(item["channels"])});
        }
    }
    f.sourceFingerprint = data["sourceFingerprint"].toString();
    for (const auto &id : *data["insertIds"].getArray())
    {
        if (!id.isString())
            return Result::fail("Invalid freeze device ID.");
        f.insertIds.push_back(id.toString());
    }
    if (data["stage"].toString() != (f.insertIds.empty() ? "source" : "throughInsert"))
        return Result::fail("Inconsistent freeze stage.");
    for (const auto &s : *data["sources"].getArray())
    {
        if (!s.isObject() || !s["file"].isString() || !s["sha256"].isString() || !integer(s["bytes"]))
            return Result::fail("Invalid freeze source provenance.");
        f.sources.push_back({s["file"].toString(), s["sha256"].toString(), int64(s["bytes"])});
    }
    if (auto r = validateDescriptor(f); r.failed())
        return r;
    output = std::move(f);
    return Result::ok();
}
Result decode(const var &data, Track &t)
{
    TrackFreeze f;
    if (auto r = decode(data, f); r.failed())
        return r;
    auto prior = std::move(t.freeze);
    t.freeze = std::move(f);
    if (auto r = validate(t); r.failed())
    {
        t.freeze = std::move(prior);
        return r;
    }
    return Result::ok();
}
} // namespace studio::freeze
