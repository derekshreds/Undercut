#include "../Model/Conductor.h"
#include "ScoreGuide.h"
#include "../Engine/ElasticAudio.h"
#include "../Engine/Render.h"
#include "../Model/SectionMarkers.h"
#include "Lyria.h"
#include "StableAudio.h"
#include "../Model/Elastic.h"
#include "../Model/ClipGain.h"
#include "../Model/Comp.h"
#include "../Model/FreezeContent.h"
#include "../Model/MidiComp.h"
#include "../Model/BeatMapping.h"
#include "../Model/Groove.h"
#include "../Model/ProjectMedia.h"
#include "../Model/PartFit.h"
#include "../Model/PublishFile.h"
#include "../Model/SamplerStateFiles.h"
#include "../Model/Timeline.h"
#include "../Transfer/Package.h"
#include "Meridian.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <thread>
#include <tuple>
#include <utility>

namespace studio::lyria
{
using namespace juce;
namespace
{
constexpr auto model = "lyria-3.5";
constexpr auto endpoint = "https://generativelanguage.googleapis.com/v1beta/interactions";
constexpr auto apiRevision = "2026-05-20";
constexpr int64 maximumResponse = 192LL * 1024 * 1024;
constexpr int errorLimit = 48 * 1024;
constexpr int maxArrangementMs = 300000;
var obj()
{
    return new DynamicObject();
}
void set(var &target, const Identifier &name, var value)
{
    target.getDynamicObject()->setProperty(name, std::move(value));
}
String text(const var &target, const Identifier &name)
{
    return target.getProperty(name, {}).toString();
}
constexpr auto stableProvider = "stableAudio";
constexpr auto localProvider = "localAudio";
constexpr auto localModel = "imported-audio";
const char* providerLabel(GenerationProvider provider)
{
    switch (provider)
    {
    case GenerationProvider::lyria: return "lyria";
    case GenerationProvider::stableAudio: return stableProvider;
    case GenerationProvider::localAudio: return localProvider;
    }
    return "";
}
bool validAudioReference(const AudioReference&);
bool sampleSource(const Brief& brief)
{
    return brief.provider == GenerationProvider::stableAudio &&
           (brief.instrumentSource == InstrumentSource::loop || brief.instrumentSource == InstrumentSource::oneShot);
}
bool lyriaSource(const Brief& brief)
{
    return brief.provider == GenerationProvider::lyria && brief.instrumentSource == InstrumentSource::part &&
           !brief.audioReference;
}
bool knownSourceFields(const var& value)
{
    const auto provider = value.getProperty("provider", "lyria");
    const auto source = value.getProperty("instrumentSource", "part");
    if (!provider.isString() || !source.isString()) return false;
    std::optional<AudioReference> reference;
    if (decodeAudioReference(value, reference).failed()) return false;
    return ((provider.toString() == "lyria" || provider.toString() == localProvider) &&
            source.toString() == "part" && !reference) ||
           (provider.toString() == stableProvider &&
            (source.toString() == "loop" || source.toString() == "oneShot"));
}
bool knownTakeModel(const var& value)
{
    if (!value.isObject() || !knownSourceFields(value["brief"])) return false;
    const auto provider = value.getProperty("provider", "lyria");
    const auto briefProvider = value["brief"].getProperty("provider", "lyria");
    if (!provider.isString() || provider != briefProvider) return false;
    const auto name = text(value, "model");
    if (provider.toString() == "lyria") return name == model;
    if (provider.toString() == localProvider)
    {
        const auto sha = text(value["audioDelivery"], "sha256");
        return name == localModel && text(value, "format") == portableTakeFormat && int(value["version"]) == 1 &&
               text(value, "sourceStatus") == "ready" && sha.length() == 64 && sha.containsOnly("0123456789abcdef") &&
               text(value, "requestId") == "local-" + sha && !value.hasProperty("remoteJobId") &&
               !value["brief"].hasProperty("instrumentPart") && !value["brief"].hasProperty("alternateOrigin");
    }
    return provider.toString() == stableProvider && value["model"].isString() &&
           name.isNotEmpty() && name != model && name.length() <= 160;
}
const char* outputMimeType(OutputFormat format)
{
    return format == OutputFormat::mp3 ? "audio/mp3" : "audio/wav";
}
bool validPartFitClip(const PartFitClipRange& clip)
{
    const auto id = [](const String& text) {
        return text.isNotEmpty() && text.length() <= 128 && projectMedia::portablePath(text) && !text.containsChar('/');
    };
    return id(clip.trackId) && id(clip.clipId);
}
bool validPartTiming(const InstrumentPartTarget& part, double minimumSeconds, double maximumSeconds)
{
    const auto& span = part.timing;
    return (!part.fitClip || (part.scope == InstrumentPartScope::loop && validPartFitClip(*part.fitClip))) &&
           int(part.scope) >= int(InstrumentPartScope::song) && int(part.scope) <= int(InstrumentPartScope::section) &&
           ((part.scope == InstrumentPartScope::section) == span.id.isNotEmpty()) &&
           span.id.length() <= 128 && !span.id.containsAnyOf("\r\n\t") &&
           span.name.isNotEmpty() && span.name.length() <= 160 && !span.name.containsAnyOf("\r\n\t") &&
           std::isfinite(span.startBeat) && std::isfinite(span.endBeat) && span.startBeat >= 0. &&
           span.endBeat > span.startBeat && span.endBeat <= maxProjectQuarterNotes &&
           std::isfinite(span.seconds) && span.seconds > 0. && span.seconds >= minimumSeconds && span.seconds <= maximumSeconds &&
           std::isfinite(span.bpm) && span.bpm >= minimumTempo && span.bpm <= maximumTempo &&
           std::isfinite(part.endBpm) && part.endBpm >= minimumTempo && part.endBpm <= maximumTempo &&
           part.bars > 0 && part.bars <= maxProjectBars;
}
bool validInstrumentPart(const InstrumentPartTarget& part, double minimumSeconds = 1.)
{
    return int(part.role) >= int(InstrumentRole::bass) && int(part.role) <= int(InstrumentRole::texture) &&
           validPartTiming(part, minimumSeconds, 300.);
}
String roleNotes(InstrumentRole role)
{
    switch (role)
    {
    case InstrumentRole::bass: return "Work mainly around E1 to E3. Use a tight mono-friendly low end, purposeful rests and note lengths that leave room for the kick.";
    case InstrumentRole::drums: return "Use a cohesive drum kit, a consistent pulse and restrained fills at phrase changes. Keep enough transient detail for the arrangement.";
    case InstrumentRole::percussion: return "Use sparse, syncopated upper percussion with deliberate rests. Leave room for the kick, snare and bass.";
    case InstrumentRole::chords: return "Keep the chord voicings mainly around C3 to C5. Use economical voice leading and leave the sub range available for bass.";
    case InstrumentRole::lead: return "Use a clear melodic register around C4 to C6. Develop a motif with controlled variation, breaths and room for other parts.";
    case InstrumentRole::texture: return "Use a single evolving texture. Keep low frequencies clear and leave space for the rhythmic and melodic foreground.";
    case InstrumentRole::importedAudio: return {};
    }
    return {};
}
String arrangementPrompt(const std::vector<ArrangementCue>& arrangement)
{
    StringArray lines;
    for (const auto& cue : arrangement)
    {
        auto line = arrangementCueRange(cue) + " " + cue.name;
        if (cue.startBpm > 0.)
        {
            line += " (" + String(cue.startBpm, 3) + " quarter-note BPM";
            if (std::abs(cue.startBpm - cue.endBpm) > 1.e-9)
                line += " to " + String(cue.endBpm, 3);
            line += ")";
        }
        if (cue.harmony.root >= 0)
            line += " | Section key: " + partRootName(cue.harmony.root) + " " + partModeName(cue.harmony.mode);
        const auto chords = cue.harmony.chords.trim();
        if (chords.isNotEmpty())
            line += " | Chord progression: " + chords;
        const auto instruction = cue.direction.replaceCharacters("\r\n\t", "   ").trim();
        if (instruction.isNotEmpty())
            line += ": " + instruction;
        lines.add(std::move(line));
    }
    return lines.joinIntoString("\n");
}
var encodeAudioReference(const AudioReference& reference)
{
    auto row = obj();
    set(row, "path", reference.relativePath);
    set(row, "sha256", reference.sha256);
    set(row, "bytes", reference.bytes);
    set(row, "seconds", reference.seconds);
    set(row, "strength", reference.strength);
    if (reference.label.isNotEmpty()) set(row, "label", reference.label);
    if (reference.origin)
    {
        const auto& origin = *reference.origin;
        auto captured = obj();
        set(captured, "version", 1);
        set(captured, "trackId", origin.trackId);
        set(captured, "clipId", origin.clipId);
        set(captured, "sourceSHA256", origin.sourceSHA256);
        set(captured, "startBeat", origin.beats.getStart());
        set(captured, "endBeat", origin.beats.getEnd());
        if (origin.kind == AudioReferenceOriginKind::instrument) set(captured, "kind", "instrument");
        set(row, "origin", std::move(captured));
    }
    return row;
}
var encode(const Brief &b)
{
    auto v = obj();
    set(v, "title", b.title);
    set(v, "direction", b.direction);
    if(b.scoreGuide.isNotEmpty())set(v,"scoreGuide",b.scoreGuide.substring(0,maxScoreCharacters));
    if (b.partScore && b.instrumentPart && b.scoreGuide.isNotEmpty())
    {
        auto origin = obj();
        set(origin, "trackId", b.partScore->trackId);
        set(origin, "clipId", b.partScore->clipId);
        set(origin, "sourceSHA256", b.partScore->sourceSHA256);
        set(v, "partScoreSource", std::move(origin));
    }
    if (b.rhythmGuide.text.isNotEmpty()) set(v, "rhythmGuide", encodeRhythmGuide(b.rhythmGuide));
    if (b.harmonyGuide.text.isNotEmpty()) set(v, "harmonyGuide", encodeHarmonyGuide(b.harmonyGuide));
    set(v, "lyrics", b.lyrics);
    set(v, "key", b.key);
    set(v, "bpm", b.bpm);
    set(v, "seconds", b.seconds);
    set(v, "instrumental", b.instrumental);
    set(v, "outputFormat", outputMimeType(b.outputFormat));
    if (b.provider != GenerationProvider::lyria)
        set(v, "provider", providerLabel(b.provider));
    if (b.instrumentSource != InstrumentSource::part)
        set(v, "instrumentSource", b.instrumentSource == InstrumentSource::loop ? "loop" : "oneShot");
    if(b.section)
    {
        const auto& s=*b.section;auto local=obj();
        set(local,"id",s.id);set(local,"name",s.name);set(local,"startBeat",s.startBeat);set(local,"endBeat",s.endBeat);
        set(local,"seconds",s.seconds);set(local,"bpm",s.bpm);set(v,"section",local);
    }
    if (b.instrumentPart && validInstrumentPart(*b.instrumentPart))
    {
        const auto& part = *b.instrumentPart;
        const auto& span = part.timing;
        auto local = obj();
        set(local, "role", int(part.role));
        set(local, "scope", int(part.scope));
        set(local, "sectionId", span.id);
        set(local, "name", span.name);
        set(local, "startBeat", span.startBeat);
        set(local, "endBeat", span.endBeat);
        set(local, "seconds", span.seconds);
        set(local, "bpm", span.bpm);
        set(local, "endBpm", part.endBpm);
        set(local, "bars", part.bars);
        set(local, "wholeBars", part.wholeBars);
        set(local, "variableTempo", part.variableTempo);
        if (part.fitClip)
        {
            auto clip = obj();
            set(clip, "trackId", part.fitClip->trackId);
            set(clip, "clipId", part.fitClip->clipId);
            set(local, "clip", std::move(clip));
        }
        set(v, "instrumentPart", std::move(local));
    }
    if (!b.arrangement.empty())
    {
        Array<var> rows;
        for (const auto& cue : b.arrangement)
        {
            auto row = obj();
            set(row, "sectionId", cue.sectionId);
            set(row, "name", cue.name);
            set(row, "direction", cue.direction);
            set(row, "startMs", cue.startMs);
            set(row, "endMs", cue.endMs);
            if (cue.startBpm > 0.)
            {
                set(row, "startBpm", cue.startBpm);
                set(row, "endBpm", cue.endBpm);
            }
            if (!cue.harmony.empty())
            {
                auto harmony = obj();
                set(harmony, "root", cue.harmony.root);
                set(harmony, "mode", int(cue.harmony.mode));
                set(harmony, "chords", cue.harmony.chords);
                set(row, "harmony", std::move(harmony));
            }
            rows.add(std::move(row));
        }
        set(v, "arrangement", std::move(rows));
    }
    if (!b.images.empty())
    {
        Array<var> rows;
        for (const auto& image : b.images)
        {
            auto row = obj();
            set(row, "name", image.name);
            set(row, "sha256", image.sha256);
            set(row, "mime", imageReferenceMime);
            set(row, "bytes", image.bytes);
            set(row, "width", image.width);
            set(row, "height", image.height);
            rows.add(std::move(row));
        }
        set(v, "images", std::move(rows));
    }
    if (b.audioReference) set(v, "audioReference", encodeAudioReference(*b.audioReference));
    if (b.alternate)
    {
        const auto& parent = *b.alternate;
        auto row = obj();
        set(row, "takeId", parent.takeId);
        set(row, "requestId", parent.requestId);
        set(row, "title", parent.title);
        set(row, "audio", parent.audioName);
        set(row, "sha256", parent.sha256);
        if (parent.takeRecordSHA256.isNotEmpty()) set(row, "takeRecordSHA256", parent.takeRecordSHA256);
        set(row, "bytes", parent.bytes);
        set(row, "sourceFrames", parent.sourceFrames);
        set(row, "sampleRate", parent.sampleRate);
        set(row, "firstFrame", parent.frames.getStart());
        set(row, "endFrame", parent.frames.getEnd());
        set(v, "alternateOrigin", std::move(row));
    }
    return v;
}
Brief decode(const var &v)
{
    Brief b;
    b.title = text(v, "title");
    b.direction = text(v, "direction");
    b.scoreGuide=text(v,"scoreGuide").substring(0,maxScoreCharacters);
    b.rhythmGuide = decodeRhythmGuide(v["rhythmGuide"]);
    b.harmonyGuide = decodeHarmonyGuide(v["harmonyGuide"]);
    b.lyrics = text(v, "lyrics");
    b.key = text(v, "key");
    b.bpm = (double)v.getProperty("bpm", 120.);
    b.seconds = (int)v.getProperty("seconds", 90);
    b.instrumental = (bool)v.getProperty("instrumental", true);
    if (text(v, "provider") == stableProvider)
        b.provider = GenerationProvider::stableAudio;
    else if (text(v, "provider") == localProvider)
        b.provider = GenerationProvider::localAudio;
    const auto sourceKind = text(v, "instrumentSource");
    if (sourceKind == "loop") b.instrumentSource = InstrumentSource::loop;
    if (sourceKind == "oneShot") b.instrumentSource = InstrumentSource::oneShot;
    // Older briefs requested Lyria's default MP3 output.
    b.outputFormat = text(v, "outputFormat") == outputMimeType(OutputFormat::wav)
        ? OutputFormat::wav : OutputFormat::mp3;
    const auto local=v.getProperty("section",{});
    const auto number=[](const var& value){return value.isDouble() || value.isInt64() || value.isInt();};
    if(local.isObject() && local["id"].isString() && local["name"].isString() && number(local["startBeat"]) &&
       number(local["endBeat"]) && number(local["seconds"]) && number(local["bpm"]))
    {
        SectionTarget s{text(local,"id"),text(local,"name"),double(local["startBeat"]),double(local["endBeat"]),double(local["seconds"]),double(local["bpm"])};
        if(s.id.isNotEmpty() && s.id.length()<=128 && s.name.isNotEmpty() && s.name.length()<=160 &&
           !s.id.containsAnyOf("\n\r\t") && !s.name.containsAnyOf("\n\r\t") &&
           std::isfinite(s.startBeat) && std::isfinite(s.endBeat) && s.startBeat>=0. && s.endBeat>s.startBeat && s.endBeat<=maxProjectQuarterNotes &&
           std::isfinite(s.seconds) && s.seconds>0. && std::isfinite(s.bpm) && s.bpm>=minimumTempo && s.bpm<=maximumTempo)
            b.section=std::move(s);
    }
    const auto part = v.getProperty("instrumentPart", {});
    if (part.isObject() && part["role"].isInt() && part["scope"].isInt() && part["sectionId"].isString() &&
        part["name"].isString() && number(part["startBeat"]) && number(part["endBeat"]) && number(part["seconds"]) &&
        number(part["bpm"]) && number(part["endBpm"]) && part["bars"].isInt() && part["wholeBars"].isBool() &&
        part["variableTempo"].isBool())
    {
        InstrumentPartTarget target{InstrumentRole(int(part["role"])), InstrumentPartScope(int(part["scope"])),
            {text(part, "sectionId"), text(part, "name"), double(part["startBeat"]), double(part["endBeat"]),
             double(part["seconds"]), double(part["bpm"])},
            int(part["bars"]), double(part["endBpm"]), bool(part["wholeBars"]), bool(part["variableTempo"])};
        if (part.hasProperty("clip"))
        {
            const auto clip = part["clip"];
            target.fitClip = PartFitClipRange{text(clip, "trackId"), text(clip, "clipId")};
        }
        if (validInstrumentPart(target)) b.instrumentPart = std::move(target);
    }
    const auto guide = v.getProperty("arrangement", {});
    const auto partScore = v.getProperty("partScoreSource", {});
    if (b.instrumentPart && b.scoreGuide.isNotEmpty() && partScore.isObject())
    {
        PartScoreSource source{text(partScore, "trackId"), text(partScore, "clipId"), text(partScore, "sourceSHA256")};
        if (source.trackId.isNotEmpty() && source.trackId.length() <= 128 && source.clipId.length() <= 128 &&
            !source.trackId.containsAnyOf("\r\n\t") && !source.clipId.containsAnyOf("\r\n\t") &&
            source.sourceSHA256.length() == 64 && source.sourceSHA256.containsOnly("0123456789abcdef"))
            b.partScore = std::move(source);
    }
    if (const auto* rows = guide.getArray(); rows && size_t(rows->size()) <= sectionMarkers::maxSections)
    {
        for (const auto& row : *rows)
        {
            const auto from = row["startMs"], to = row["endMs"];
            if (!row.isObject() || !row["sectionId"].isString() || !row["name"].isString() ||
                !row["direction"].isString() || !from.isInt() || !to.isInt())
            {
                b.arrangement.clear();
                break;
            }
            const bool tempo = row.hasProperty("startBpm") || row.hasProperty("endBpm");
            if (tempo && (!number(row["startBpm"]) || !number(row["endBpm"])))
            {
                b.arrangement.clear();
                break;
            }
            b.arrangement.push_back({text(row, "sectionId"), text(row, "name"), text(row, "direction"),
                                     int(from), int(to), tempo ? double(row["startBpm"]) : 0.,
                                     tempo ? double(row["endBpm"]) : 0.});
            const auto harmony = row.getProperty("harmony", {});
            if (harmony.isObject() && harmony["root"].isInt() && harmony["mode"].isInt() && harmony["chords"].isString())
            {
                PartHarmony approved{int(harmony["root"]), PartMode(int(harmony["mode"])), text(harmony, "chords")};
                if (b.instrumentPart && approved.root >= -1 && approved.root < 12 &&
                    partModeName(approved.mode).isNotEmpty() && approved.chords.length() <= maxPartChordsCharacters &&
                    !approved.chords.containsAnyOf("\r\n\t"))
                    b.arrangement.back().harmony = std::move(approved);
            }
        }
        if (validateArrangement(b).failed())
            b.arrangement.clear();
    }
    if (decodeImageReferences(v, b.images).failed())
        b.images.emplace_back(); // Keep a visible invalid row so recall cannot silently submit text only.
    if (decodeAudioReference(v, b.audioReference).failed()) b.audioReference.emplace();
    decodeAlternateOrigin(v, b.alternate);
    return b;
}
File libraryRoot(const File &project)
{
    return project.getChildFile("Sources/Generations");
}
Result atomicJson(const File& path, const var& json);

bool decodeSourceInfo(const File& source, ExcerptSource& info)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(source));
    if (!reader || !std::isfinite(reader->sampleRate) || reader->sampleRate <= 0
        || reader->numChannels < 1 || reader->lengthInSamples <= 0)
        return false;
    const int frames = static_cast<int>(std::min<int64>(reader->lengthInSamples, 2048));
    AudioBuffer<float> probe(static_cast<int>(std::min<unsigned>(reader->numChannels, 2)), frames);
    if (!reader->read(&probe, 0, frames, 0, true, true)) return false;
    info.sampleRate = reader->sampleRate;
    info.frames = reader->lengthInSamples;
    info.channels = int(reader->numChannels);
    return true;
}

double decodedDuration(const File& source)
{
    ExcerptSource info;
    return decodeSourceInfo(source, info) ? double(info.frames) / info.sampleRate : 0.;
}

bool takeDigest(const String&);

bool decodeDeliveryCheckpoint(const File& directory, const File& source, const var& metadata, ExcerptSource& decoded)
{
    const auto project = directory.getParentDirectory().getParentDirectory().getParentDirectory();
    const auto expectedDirectory = libraryRoot(project).getChildFile(directory.getFileName());
    const auto delivery = metadata["audioDelivery"];
    const auto& size = delivery["bytes"];
    const auto bytes = int64(size);
    const auto hash = text(delivery, "sha256");
    const auto relative = [&](const File& file) { return file.getRelativePathFrom(project).replaceCharacter('\\', '/'); };
    File verifiedSource, verifiedRecord;
    if (text(metadata, "model") != model || directory != expectedDirectory ||
        !(size.isInt() || size.isInt64()) || bytes <= 0 || bytes > maximumResponse || !takeDigest(hash) ||
        projectMedia::resolvePath(project, relative(source), verifiedSource).failed() ||
        projectMedia::resolvePath(project, relative(directory.getChildFile("take.json")), verifiedRecord).failed() ||
        verifiedSource != source || !verifiedRecord.existsAsFile() || source.getSize() != bytes)
        return false;
    const auto modified = source.getLastModificationTime();
    const auto id = source.getFileIdentifier();
    FileInputStream input(source);
    if (!input.openedOk() || input.getTotalLength() != bytes || SHA256(input, bytes).toHexString() != hash ||
        input.getPosition() != bytes || !decodeSourceInfo(source, decoded))
        return false;
    return source.getSize() == bytes && modified == source.getLastModificationTime() &&
           id == source.getFileIdentifier() && !source.isSymbolicLink();
}

void recordDecodedGeometry(var& delivery, const ExcerptSource& decoded)
{
    set(delivery, "frames", decoded.frames);
    set(delivery, "sampleRate", decoded.sampleRate);
    set(delivery, "channels", decoded.channels);
    set(delivery, "seconds", double(decoded.frames) / decoded.sampleRate);
}

std::optional<InstrumentRole> portablePartRole(const var& record, const Brief& brief)
{
    if (brief.provider != GenerationProvider::stableAudio || brief.instrumentSource != InstrumentSource::loop ||
        text(record, "format") != portableTakeFormat || int(record["version"]) != 1)
        return {};
    const auto provenance = record["portableOrigin"];
    const auto audio = text(provenance, "audioSHA256");
    if (!takeDigest(audio) || audio != text(record["audioDelivery"], "sha256") ||
        !takeDigest(text(provenance, "recordSHA256")))
        return {};
    const auto roleName = text(provenance, "instrumentRole");
    for (const auto role : {InstrumentRole::bass, InstrumentRole::drums, InstrumentRole::percussion,
                            InstrumentRole::chords, InstrumentRole::lead, InstrumentRole::texture})
        if (roleName == instrumentRoleName(role)) return role;
    return {};
}

bool loadTake(const File &directory, Take &t, var* record = nullptr)
{
    auto v = JSON::parse(directory.getChildFile("take.json"));
    if (!knownTakeModel(v))
        return false;
    auto filename = text(v, "audio");
    if (filename != "source.wav" && filename != "source.mp3")
        return false;
    t.directory = directory;
    t.audio = directory.getChildFile(filename);
    t.brief = decode(v.getProperty("brief", {}));
    t.brief.portablePartRole = portablePartRole(v, t.brief);
    if (t.brief.provider == GenerationProvider::localAudio &&
        (int64(v["audioDelivery"]["bytes"]) != t.audio.getSize() || t.audio.isSymbolicLink()))
        return false;
    t.returnedText = text(v, "returnedText");
    t.created = text(v, "created");
    t.duration = (double)v.getProperty("duration", 0.);
    const auto root = directory.getParentDirectory();
    const auto project = root.getParentDirectory().getParentDirectory();
    const auto checkpoint = v["deliveryCheckpoint"];
    const auto awaitingDecoder = text(v, "sourceStatus") == "awaiting_decoder";
    if (!checkpoint.isVoid() && (!checkpoint.isInt() || int(checkpoint) != 1 || !awaitingDecoder))
        return false;
    if (awaitingDecoder && t.audio.existsAsFile())
    {
        ExcerptSource decoded;
        const bool playable = checkpoint.isVoid() ? decodeSourceInfo(t.audio, decoded)
                                                   : decodeDeliveryCheckpoint(directory, t.audio, v, decoded);
        if (!playable) return false;
        t.duration = double(decoded.frames) / decoded.sampleRate;
        // A newly available decoder makes the original bytes immediately playable.
        // Only metadata is updated; a read-only project can still audition the take.
        if (auto delivery = v["audioDelivery"]; delivery.isObject())
            recordDecodedGeometry(delivery, decoded);
        set(v, "duration", t.duration);
        set(v, "sourceStatus", "ready");
        set(v, "decodedAt", Time::getCurrentTime().toISO8601(true));
        v.getDynamicObject()->removeProperty("deliveryCheckpoint");
        // Portable projects pin the original checkpoint bytes in their media
        // index. Finish decoding in memory there so those projects can be packed again.
        if (checkpoint.isVoid() || !project.getChildFile(projectMedia::indexName).existsAsFile())
            atomicJson(directory.getChildFile("take.json"), v);
    }
    t.rejected = static_cast<bool>(v.getProperty("rejected", false));
    if (root == libraryRoot(project))
        readTakeRejection(project, directory.getChildFile(takeRejectionFilename), t.rejected);
    t.requestId = text(v, "requestId");
    t.outputOrdinal = jmax(1, int(v.getProperty("outputOrdinal", 1)));
    t.outputCount = jmax(t.outputOrdinal, int(v.getProperty("outputCount", 1)));
    if (!t.audio.existsAsFile() || !std::isfinite(t.duration) || t.duration <= 0.)
        return false;
    if (record) *record = std::move(v);
    return true;
}
struct Scratch
{
    File folder;
    ~Scratch()
    {
        if (folder != File())
            folder.deleteRecursively();
    }
};
Result bad(String s)
{
    return Result::fail(s);
}

String scrub(String value, const String &key)
{
    if (key.isNotEmpty())
        value = value.replace(key, "[redacted]");
    // Google also issues keys with this prefix. Mask any additional key quoted by a service error.
    for (int from = 0;;)
    {
        const int start = value.indexOf(from, "AIza");
        if (start < 0)
            break;
        int end = start + 4;
        while (end < value.length())
        {
            auto c = value[end];
            if (!CharacterFunctions::isLetterOrDigit(c) && c != '-' && c != '_')
                break;
            ++end;
        }
        if (end - start >= 20)
        {
            value = value.replaceSection(start, end - start, "[redacted]");
            from = start + 10;
        }
        else
            from = end;
    }
    return value;
}

String safeLine(const String &src, const String &key, int length)
{
    return scrub(src, key).replaceCharacters("\r\n\t", "   ").trim().substring(0, length);
}

Brief cleanBrief(Brief b, const String &key)
{
    b.title = scrub(b.title, key);
    b.direction = scrub(b.direction, key);
    b.scoreGuide=scrub(b.scoreGuide,key).substring(0,maxScoreCharacters);
    if (b.partScore)
    {
        b.partScore->trackId = safeLine(b.partScore->trackId, key, 128);
        b.partScore->clipId = safeLine(b.partScore->clipId, key, 128);
    }
    b.rhythmGuide.text = scrub(b.rhythmGuide.text, key).substring(0, maxRhythmCharacters);
    b.harmonyGuide.text = scrub(b.harmonyGuide.text, key).substring(0, maxHarmonyCharacters);
    if (b.harmonyGuide.evidence.isObject())
    {
        b.harmonyGuide.evidence = b.harmonyGuide.evidence.clone();
        const auto sections = b.harmonyGuide.evidence["sections"];
        if (const auto* rows = sections.getArray())
            for (auto row : *rows)
                if (row.isObject()) set(row, "name", safeLine(row["name"].toString(), key, 80));
    }
    b.lyrics = scrub(b.lyrics, key);
    b.key = scrub(b.key, key);
    if(b.section){b.section->id=scrub(b.section->id,key);b.section->name=scrub(b.section->name,key);}
    if (b.instrumentPart)
    {
        auto& target = b.instrumentPart->timing;
        target.id = safeLine(target.id, key, 128);
        target.name = safeLine(target.name, key, 160);
        if (auto& clip = b.instrumentPart->fitClip)
        {
            clip->trackId = safeLine(clip->trackId, key, 128);
            clip->clipId = safeLine(clip->clipId, key, 128);
        }
        b.instrumental = true;
        b.lyrics.clear();
    }
    for (auto& cue : b.arrangement)
    {
        cue.sectionId = safeLine(cue.sectionId, key, 128);
        cue.name = safeLine(cue.name, key, 160);
        cue.direction = scrub(cue.direction, key).substring(0, maxCueDirectionCharacters);
        cue.harmony.chords = safeLine(cue.harmony.chords, key, maxPartChordsCharacters);
    }
    for (auto& image : b.images) image.name = safeLine(image.name, key, 120);
    if (b.audioReference) b.audioReference->label = safeLine(b.audioReference->label, key, 120);
    if (b.alternate) b.alternate->title = safeLine(b.alternate->title, key, 120);
    return b;
}

Result atomicJson(const File &path, const var &json)
{
    TemporaryFile tmp(path);
    if (!tmp.getFile().replaceWithText(JSON::toString(json,false,17), false, false, "\n") ||
        !tmp.overwriteTargetFileWithTemporary())
        return bad("Could not save " + path.getFileName() + " in the project.");
    return Result::ok();
}

var errorDetails(const var &payload, int httpStatus, const String &key)
{
    auto result = obj();
    set(result, "httpStatus", httpStatus);
    const auto e = payload.getProperty("error", {});
    auto rawCode = text(e, "status");
    if (rawCode.isEmpty())
        rawCode = text(e, "code");
    const auto code = safeLine(rawCode, key, 110);
    auto message =
        safeLine(e.isObject() ? text(e, "message") : (e.isString() ? e.toString() : String()), key, 300);
    if (message.isEmpty())
        message = safeLine(text(payload, "failure_reason"), key, 300);
    if (code.isNotEmpty())
        set(result, "status", code);
    if (message.isNotEmpty())
        set(result, "message", message);
    Array<var> fields;
    if (auto *details = e.getProperty("details", {}).getArray())
        for (const auto &detail : *details)
            if (auto *violations = detail.getProperty("fieldViolations", {}).getArray())
                for (const auto &item : *violations)
                {
                    if (fields.size() >= 3)
                        break;
                    const auto field = safeLine(text(item, "field"), key, 90);
                    const auto why = safeLine(text(item, "description"), key, 190);
                    if (field.isEmpty() && why.isEmpty())
                        continue;
                    auto entry = obj();
                    set(entry, "field", field);
                    set(entry, "description", why);
                    fields.add(entry);
                }
    if (!fields.isEmpty())
        set(result, "fields", fields);
    return result;
}
} // namespace
Result matchNamedSection(const Session& session,const String& sectionId,Brief& brief)
{
    if (!brief.arrangement.empty())
        return bad("Remove the timed arrangement guide before matching a single section.");
    const auto marker=std::find_if(session.sections.begin(),session.sections.end(),[&](const auto& m){return m.id==sectionId;});
    if(marker==session.sections.end())return Result::fail("The selected song section no longer exists in this arrangement.");
    const auto bounds=sectionMarkers::range(session,sectionId);
    const ConductorMap clock(session);
    const auto seconds=clock.secondsBetween(bounds.getStart(),bounds.getEnd()),bpm=clock.tempoAt(bounds.getStart());
    if(bounds.isEmpty() || !std::isfinite(seconds) || seconds<=0.)return Result::fail("This section has no usable duration.");
    brief.section=SectionTarget{sectionId,marker->name,bounds.getStart(),bounds.getEnd(),seconds,bpm};
    brief.seconds=roundToInt(std::clamp(seconds,1.,300.));brief.bpm=bpm;
    return Result::ok();
}
Result matchedSectionBounds(const Session& session,const Brief& brief,Range<double>& result)
{
    if(!brief.section)return Result::fail("This take has no saved song-section target.");
    const auto span=sectionMarkers::range(session,brief.section->id);
    if(span.isEmpty())return Result::fail("The matched section '"+brief.section->name+"' no longer exists in this arrangement.");
    result=span;return Result::ok();
}
Result timedSongBounds(const Session& session, const Brief& brief, Range<double>& result)
{
    if (brief.instrumentPart && brief.instrumentPart->scope != InstrumentPartScope::song)
        return bad("Use Fit part to place this performance in its reviewed target range.");
    if (brief.arrangement.empty())
        return bad("This take has no saved timed arrangement.");
    if (auto valid = validateArrangement(brief); valid.failed())
        return valid;
    result = timeline::bounds(session, false);
    return Result::ok();
}
bool InstrumentPartTarget::operator==(const InstrumentPartTarget& other) const
{
    const auto& a = timing;
    const auto& b = other.timing;
    const auto near = [](double x, double y) { return std::abs(x - y) <= 1.e-9; };
    return role == other.role && scope == other.scope && fitClip == other.fitClip && a.id == b.id && a.name == b.name &&
           near(a.startBeat, b.startBeat) && near(a.endBeat, b.endBeat) && near(a.seconds, b.seconds) &&
           near(a.bpm, b.bpm) && near(endBpm, other.endBpm) && bars == other.bars &&
           wholeBars == other.wholeBars && variableTempo == other.variableTempo;
}
String instrumentRoleName(InstrumentRole role)
{
    switch (role)
    {
    case InstrumentRole::bass: return "Bassline";
    case InstrumentRole::drums: return "Drum part";
    case InstrumentRole::percussion: return "Percussion part";
    case InstrumentRole::chords: return "Chord part";
    case InstrumentRole::lead: return "Lead part";
    case InstrumentRole::texture: return "Texture";
    case InstrumentRole::importedAudio: return "Imported audio";
    }
    return {};
}
std::optional<InstrumentRole> reviewedFitRole(const Brief& brief)
{
    if (brief.instrumentPart) return brief.instrumentPart->role;
    if (brief.provider == GenerationProvider::localAudio) return InstrumentRole::importedAudio;
    if (brief.provider == GenerationProvider::stableAudio && brief.instrumentSource == InstrumentSource::loop)
        return brief.portablePartRole;
    return {};
}
String partRootName(int root)
{
    static constexpr std::array<const char*, 12> roots{"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    return isPositiveAndBelow(root, int(roots.size())) ? roots[size_t(root)] : "";
}
String partModeName(PartMode mode)
{
    static constexpr std::array<const char*, 9> modes{"major", "minor", "harmonic minor", "melodic minor", "Dorian",
                                                   "Phrygian", "Lydian", "Mixolydian", "Locrian"};
    return isPositiveAndBelow(int(mode), int(modes.size())) ? modes[size_t(mode)] : "";
}
namespace
{
void describePartSpan(const Session& session, const ConductorMap& clock, Range<double> span, InstrumentPartTarget& part)
{
    const auto start = span.getStart(), end = span.getEnd();
    auto& timing = part.timing;
    timing.startBeat = start;
    timing.endBeat = end;
    timing.seconds = clock.secondsBetween(start, end);
    timing.bpm = clock.tempoAt(start);
    part.endBpm = clock.tempoBefore(end);
    const auto firstBar = clock.barAt(start), lastBar = clock.barsForEnd(end);
    part.bars = lastBar - firstBar;
    part.wholeBars = std::abs(clock.barStart(firstBar) - start) < 1.e-9 &&
                     std::abs(clock.barStart(lastBar) - end) < 1.e-9;
    part.variableTempo = std::abs(part.endBpm - timing.bpm) > 1.e-9 ||
        std::any_of(session.tempos.begin(), session.tempos.end(), [&](const auto& point) {
            return point.beat > start && point.beat < end &&
                   (std::abs(point.bpm - timing.bpm) > 1.e-9 ||
                    (point.incomingBpm > 0. && std::abs(point.incomingBpm - timing.bpm) > 1.e-9));
        });
}
} // namespace

Result describeInstrumentPart(const Session& session, InstrumentRole role, InstrumentPartScope scope,
                              const String& sectionId, InstrumentPartTarget& result)
{
    const ConductorMap clock(session);
    InstrumentPartTarget part;
    part.role = role;
    part.scope = scope;
    Range<double> span;
    if (scope == InstrumentPartScope::section)
    {
        const auto section = std::find_if(session.sections.begin(), session.sections.end(),
                                          [&](const auto& marker) { return marker.id == sectionId; });
        if (section == session.sections.end())
            return bad("The selected section is no longer available.");
        span = sectionMarkers::range(session, sectionId);
        part.timing.id = sectionId;
        part.timing.name = section->name;
    }
    else
    {
        const bool loop = scope == InstrumentPartScope::loop;
        span = timeline::bounds(session, loop, clock);
        part.timing.name = loop ? "Loop" : "Song";
    }
    describePartSpan(session, clock, span, part);
    if (role == InstrumentRole::importedAudio)
    {
        if (!validPartTiming(part, 0., std::numeric_limits<double>::max()))
            return bad("Choose a nonempty project range for this audio fit.");
    }
    else if (!validInstrumentPart(part))
        return bad("Choose a song, loop or section from 1 to 300 seconds for the instrument part.");
    result = std::move(part);
    return Result::ok();
}

Result describeInstrumentPartClipFit(const Session& session, InstrumentRole role, const PartFitClipRange& address,
                                    InstrumentPartTarget& result)
{
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& item) {
        return item.id == address.trackId && (item.type == "midi" || item.type == "audio");
    });
    if (!validPartFitClip(address) || track == session.tracks.end()) return bad("Choose an available audio or MIDI clip.");
    const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& item) { return item.id == address.clipId; });
    if (clip == track->clips.end()) return bad("The reference clip is no longer available on its track.");
    const auto end = clip->beat + clip->length;
    if (!std::isfinite(end) || !std::isfinite(clip->beat) || clip->beat < 0. || end <= clip->beat)
        return bad("The reference clip has an invalid project range.");
    InstrumentPartTarget part;
    part.role = role;
    part.timing.name = clip->name.replaceCharacters("\r\n\t", "   ").trim().substring(0, 160);
    if (part.timing.name.isEmpty()) part.timing.name = "Selected clip";
    const ConductorMap clock(session);
    describePartSpan(session, clock, {clip->beat, end}, part);
    part.fitClip = address;
    if (role == InstrumentRole::importedAudio)
    {
        if (!validPartTiming(part, 0., std::numeric_limits<double>::max()))
            return bad("Choose a nonempty reference clip for this audio fit.");
    }
    else if (!validInstrumentPart(part, 0.))
        return bad("Choose a reference clip with audio time up to 300 seconds.");
    result = std::move(part);
    return Result::ok();
}

Result refreshInstrumentPartFitTarget(const Session& session, const InstrumentPartTarget& choice, InstrumentPartTarget& current)
{
    if (choice.fitClip) return describeInstrumentPartClipFit(session, choice.role, *choice.fitClip, current);
    return describeInstrumentPart(session, choice.role, choice.scope, choice.timing.id, current);
}

Result draftInstrumentPart(const Session& session, const InstrumentPartTarget& chosen, Brief& brief)
{
    if (chosen.role == InstrumentRole::importedAudio || brief.provider == GenerationProvider::localAudio)
        return bad("Imported audio uses the fit editor. Choose an instrument role for a generation brief.");
    InstrumentPartTarget fresh;
    if (auto r = refreshInstrumentPartFitTarget(session, chosen, fresh); r.failed())
        return r;
    if (fresh.timing.seconds < 1.) return bad("Choose a clip with a duration of at least one second.");
    if (!(fresh == chosen))
        return bad("The target changed. Review its current tempo and range.");
    auto next = brief;
    if (next.direction.trim().isEmpty() ||
        (next.instrumentPart && next.direction == roleNotes(next.instrumentPart->role)))
        next.direction = roleNotes(fresh.role);
    next.title = (instrumentRoleName(fresh.role) + " - " + fresh.timing.name).substring(0, 120);
    next.bpm = fresh.timing.bpm;
    next.seconds = roundToInt(fresh.timing.seconds);
    next.instrumental = true;
    next.lyrics.clear();
    next.alternate.reset();
    next.section.reset();
    if (fresh.scope == InstrumentPartScope::section)
        next.section = fresh.timing;
    next.instrumentPart = std::move(fresh);
    if (brief.instrumentPart && brief.instrumentPart->role == next.instrumentPart->role &&
        !next.arrangement.empty() && !(brief.instrumentPart == next.instrumentPart))
    {
        if (auto r = draftInstrumentPartArrangement(session, next); r.failed()) return r;
    }
    else if ((brief.instrumentPart && !(brief.instrumentPart == next.instrumentPart)) ||
        (!brief.instrumentPart && next.instrumentPart->scope != InstrumentPartScope::song) ||
        validateArrangement(next).failed())
        next.arrangement.clear();
    brief = std::move(next);
    return Result::ok();
}
Result draftInstrumentPartArrangement(const Session& session, Brief& brief)
{
    if (!brief.instrumentPart) return bad("Choose an instrument part role and target first.");
    if (auto r = sectionMarkers::validate(session); r.failed()) return r;
    const auto& saved = *brief.instrumentPart;
    InstrumentPartTarget target;
    if (auto r = refreshInstrumentPartFitTarget(session, saved, target); r.failed())
        return r;
    if (target.timing.seconds < 1.) return bad("Choose a clip with a duration of at least one second.");
    const auto& span = target.timing;
    const ConductorMap clock(session);
    auto next = brief;
    next.instrumentPart = target;
    next.section.reset();
    if (target.scope == InstrumentPartScope::section) next.section = span;
    next.bpm = span.bpm;
    next.seconds = roundToInt(span.seconds);
    next.arrangement.clear();
    const auto elapsed = [&](double beat) { return roundToInt(clock.secondsBetween(span.startBeat, beat) * 1000.); };
    auto append = [&](const String& id, const String& name, double begin, double end) {
        if (end <= begin) return;
        auto earlier = std::find_if(brief.arrangement.begin(), brief.arrangement.end(),
                                     [&](const auto& cue) { return cue.sectionId == id; });
        String direction = earlier == brief.arrangement.end() ? String{} : earlier->direction;
        next.arrangement.push_back({id, name, std::move(direction), elapsed(begin), elapsed(end),
                                    clock.tempoAt(begin), clock.tempoBefore(end),
                                    earlier == brief.arrangement.end() ? PartHarmony{} : earlier->harmony});
    };
    auto opening = String("@part-opening");
    while (std::any_of(session.sections.begin(), session.sections.end(), [&](const auto& section) { return section.id == opening; }))
        opening += "-";
    const auto first = session.sections.empty() ? span.endBeat : std::min(span.endBeat, session.sections.front().beat);
    append(opening, session.sections.empty() ? "Complete part" : "Opening span", span.startBeat, first);
    for (size_t i = 0; i < session.sections.size(); ++i)
    {
        const auto& section = session.sections[i];
        const auto following = i + 1 < session.sections.size() ? session.sections[i + 1].beat : span.endBeat;
        append(section.id, section.name, std::max(span.startBeat, section.beat), std::min(span.endBeat, following));
    }
    if (auto r = validateArrangement(next); r.failed()) return r;
    brief = std::move(next);
    return Result::ok();
}
Result instrumentPartBounds(const Session& session, const Brief& brief, Range<double>& result,
                            const InstrumentPartTarget* reviewed)
{
    const auto role = reviewedFitRole(brief);
    const auto* choice = reviewed ? reviewed : brief.instrumentPart ? &*brief.instrumentPart : nullptr;
    if (!role || !choice) return bad("Choose a project range to fit this take.");
    if (choice->role != *role)
        return bad("The fit must use the original instrument role.");
    InstrumentPartTarget current;
    if (auto r = refreshInstrumentPartFitTarget(session, *choice, current); r.failed())
        return r;
    if (reviewed && !(current == *reviewed))
        return bad("The target range or tempo changed. Choose the project range again to review the fit.");
    result = {current.timing.startBeat, current.timing.endBeat};
    return Result::ok();
}
Result validatePartScore(const Session& session, const Brief& brief)
{
    if (!brief.partScore) return Result::ok();
    if (!brief.instrumentPart || brief.scoreGuide.trim().isEmpty())
        return bad("Review the linked part score or use its approved text without a source link.");
    Range<double> target;
    if (auto r = instrumentPartBounds(session, brief, target, &*brief.instrumentPart); r.failed()) return r;
    const auto& source = *brief.partScore;
    PartScoreDraft current;
    if (partScoreGuide(session, target, source.trackId, source.clipId, current).failed() ||
        current.source.sourceSHA256 != source.sourceSHA256)
        return bad("The linked MIDI score changed. Refresh part score or choose Use score as text in Match section.");
    return Result::ok();
}
Result draftSongArrangement(const Session& session, Brief& brief)
{
    if (session.sections.empty())
        return bad("Add song sections before drafting an arrangement.");

    const ConductorMap clock(session);
    const auto song = timeline::bounds(session, false, clock);
    const double seconds = clock.secondsBetween(song.getStart(), song.getEnd());
    if (!std::isfinite(seconds) || seconds < 1. || seconds > 300.)
        return bad("Set Song In and Out to a range from 1 to 300 seconds before drafting the arrangement.");

    const auto timestamp = [&](double beat) { return roundToInt(clock.secondsBetween(song.getStart(), beat) * 1000.); };
    auto next = brief;
    next.arrangement.clear();
    for (size_t i = 0; i < session.sections.size(); ++i)
    {
        const auto& section = session.sections[i];
        const double start = jmax(section.beat, song.getStart());
        const double end = i + 1 < session.sections.size()
            ? jmin(session.sections[i + 1].beat, song.getEnd()) : song.getEnd();
        if (end <= start)
            continue;
        const auto from = timestamp(start), to = timestamp(end);
        if (from == to)
            return bad("Two song section boundaries are too close to show as timestamps.");
        const auto prior = std::find_if(brief.arrangement.begin(), brief.arrangement.end(),
                                        [&](const auto& cue) { return cue.sectionId == section.id; });
        next.arrangement.push_back({section.id, section.name,
                                    prior != brief.arrangement.end() ? prior->direction : String{}, from, to});
    }
    if (next.arrangement.empty())
        return bad("Add a section inside the song range before drafting the arrangement.");

    next.bpm = clock.tempoAt(song.getStart());
    next.seconds = roundToInt(double(next.arrangement.back().endMs) / 1000.);
    next.section.reset();
    if (auto result = validateArrangement(next); result.failed())
        return result;
    brief = std::move(next);
    return Result::ok();
}
String arrangementCueRange(const ArrangementCue& cue)
{
    const auto timestamp = [](int ms)
    {
        auto value = timeline::clockText(double(ms) / 1000.);
        return value.endsWith(".000") ? value.dropLastCharacters(4) : value;
    };
    return "[" + timestamp(cue.startMs) + " - " + timestamp(cue.endMs) + "]";
}
Result validateArrangement(const Brief& brief)
{
    if (brief.arrangement.empty())
        return Result::ok();
    if ((brief.section && !brief.instrumentPart) || brief.arrangement.size() > sectionMarkers::maxSections)
        return bad("The timed guide must describe one complete range.");
    int previous = 0;
    std::set<String> ids;
    for (const auto& cue : brief.arrangement)
    {
        if (cue.sectionId.isEmpty() || cue.sectionId.length() > 128 || cue.sectionId.containsAnyOf("\r\n\t") ||
            !ids.insert(cue.sectionId).second || cue.name.isEmpty() || cue.name.length() > 160 ||
            cue.name.containsAnyOf("\r\n\t") || cue.direction.length() > maxCueDirectionCharacters)
            return bad("A timed cue has an invalid name or direction.");
        if (cue.startMs != previous || cue.endMs <= previous || cue.endMs > maxArrangementMs)
            return bad("Timed cues must cover the selected range in order.");
        if ((cue.startBpm != 0. || cue.endBpm != 0.) &&
            (!brief.instrumentPart || !std::isfinite(cue.startBpm) || !std::isfinite(cue.endBpm) ||
             cue.startBpm < minimumTempo || cue.startBpm > maximumTempo ||
             cue.endBpm < minimumTempo || cue.endBpm > maximumTempo))
            return bad("A part cue has an invalid quarter-note tempo.");
        const auto& harmony = cue.harmony;
        if (harmony.root < -1 || harmony.root >= 12 || partModeName(harmony.mode).isEmpty() ||
            harmony.chords.length() > maxPartChordsCharacters || harmony.chords.containsAnyOf("\r\n\t") ||
            (!brief.instrumentPart && !harmony.empty()))
            return bad("A timed cue has an invalid section harmony.");
        previous = cue.endMs;
    }
    if (brief.seconds != roundToInt(double(previous) / 1000.) || previous < 1000)
        return bad("The requested duration does not match the timed guide.");
    if (brief.instrumentPart && previous != roundToInt(brief.instrumentPart->timing.seconds * 1000.))
        return bad("The timed guide does not match the instrument part's target range.");
    if (!std::isfinite(brief.bpm) || brief.bpm < minimumTempo || brief.bpm > maximumTempo)
        return bad("The timed guide has an invalid starting tempo.");
    if (arrangementPrompt(brief.arrangement).length() > maxArrangementCharacters)
        return bad("The timed guide exceeds 8,000 characters. Shorten its directions or song range.");
    return Result::ok();
}

Result previewDraftCuePlacement(const Session& song, const Brief& brief, double startBeat, DraftCuePlacement& preview)
{
    if (brief.instrumentPart) return bad("This guide follows the instrument part's existing project target.");
    if (brief.arrangement.empty()) return bad("Load or attach a timed arrangement before placing cues.");
    if (auto valid = validateArrangement(brief); valid.failed()) return valid;
    if (auto valid = validateConductor(song); valid.failed()) return valid;
    if (auto valid = sectionMarkers::validate(song); valid.failed()) return valid;

    const ConductorMap clock(song);
    const auto songEnd = clock.barStart(song.bars);
    constexpr double boundaryTolerance = 1.e-8;
    if (!std::isfinite(startBeat) || startBeat < 0. || startBeat >= songEnd)
        return bad("Put the playhead inside the arrangement to place these cues.");

    const auto absolute = [&](int ms) { return clock.beatAfterSeconds(startBeat, double(ms) / 1000.); };
    const auto finish = absolute(brief.arrangement.back().endMs);
    if (!std::isfinite(finish) || finish > songEnd + boundaryTolerance || finish <= startBeat)
        return bad("The timed cues extend past the arrangement from this playhead position.");

    // Each cue owns a single section. Keep an existing marker at a matching boundary
    // and reject interior markers that would split the cue into multiple sections.
    DraftCuePlacement next;
    next.anchor = startBeat;
    next.conductor = String(song.bpm, 17) + "\n" + JSON::toString(conductorSettings(song), true, 17);
    auto marker = std::lower_bound(song.sections.begin(), song.sections.end(), startBeat - boundaryTolerance,
        [](const SongSection& section, double beat) { return section.beat < beat; });
    auto boundary = [&](double nominal, const String& name, double& beat, String& matchedId) -> Result {
        if (marker == song.sections.end() || marker->beat > nominal + boundaryTolerance)
        {
            beat = nominal;
            return Result::ok();
        }
        if (marker->beat < nominal - boundaryTolerance || (name.isNotEmpty() && marker->name != name))
            return bad("Section '" + marker->name + "' conflicts with this cue placement.");
        beat = marker->beat;
        matchedId = marker->id;
        ++marker;
        if (marker != song.sections.end() && marker->beat <= nominal + boundaryTolerance)
            return bad("Two existing markers are too close to this cue boundary.");
        return Result::ok();
    };
    for (const auto& cue : brief.arrangement)
    {
        const auto label = cue.name.trim();
        if (label.isEmpty()) return bad("Give every timed cue a section name.");
        for (const auto c : label)
            if (c < 32 || (c >= 127 && c <= 159)) return bad("A timed cue contains an invalid section name.");
        DraftCuePlacement::Row row;
        row.name = label;
        double from = 0.;
        const auto target = cue.startMs == 0 ? startBeat : absolute(cue.startMs);
        if (auto result = boundary(target, label, from, row.existingId); result.failed()) return result;
        row.beats = {from, from};
        next.rows.push_back(std::move(row));
    }
    String existingEnd;
    double end = 0.;
    const auto nominalEnd = std::abs(finish - songEnd) <= boundaryTolerance ? songEnd : finish;
    if (auto result = boundary(nominalEnd, {}, end, existingEnd); result.failed()) return result;
    for (size_t i = 0; i < next.rows.size(); ++i)
        next.rows[i].beats.setEnd(i + 1 < next.rows.size() ? next.rows[i + 1].beats.getStart() : end);
    next.beats = {next.rows.front().beats.getStart(), end};
    next.addIntro = song.sections.empty() && next.beats.getStart() > 0.;
    next.addEnd = end < songEnd && existingEnd.isEmpty();
    const auto newCues = std::count_if(next.rows.begin(), next.rows.end(), [](const auto& row) { return row.existingId.isEmpty(); });
    if (song.sections.size() + size_t(newCues) + size_t(next.addIntro) + size_t(next.addEnd) > sectionMarkers::maxSections)
        return bad("The timed cues exceed the arrangement's section limit.");
    preview = std::move(next);
    return Result::ok();
}

Result placeDraftCues(Session& song, Brief& brief, const DraftCuePlacement& approved, int& added)
{
    DraftCuePlacement placement;
    if (auto result = previewDraftCuePlacement(song, brief, approved.anchor, placement); result.failed()) return result;
    if (placement.beats != approved.beats || placement.rows != approved.rows || placement.conductor != approved.conductor ||
        placement.addIntro != approved.addIntro || placement.addEnd != approved.addEnd)
        return bad("The arrangement changed. Preview the cue placement again.");

    // Validate the candidate without copying the arrangement's clips and device state.
    Session score;
    score.bpm = song.bpm;
    score.bars = song.bars;
    score.initialNumerator = song.initialNumerator;
    score.initialDenominator = song.initialDenominator;
    score.tempos = song.tempos;
    score.meters = song.meters;
    score.sections = song.sections;
    score.sectionOrders = song.sectionOrders;
    auto bindings = brief.arrangement;
    if (placement.addIntro) score.sections.push_back({Uuid().toString(), "Intro", 0.});
    constexpr uint32 colours[]{0xff57d8bd, 0xffa7b4f6, 0xffe99aab, 0xffdfaa79};
    for (size_t i = 0; i < placement.rows.size(); ++i)
    {
        const auto& row = placement.rows[i];
        auto id = row.existingId;
        if (id.isEmpty())
        {
            id = Uuid().toString();
            score.sections.push_back({id, row.name, row.beats.getStart(), Colour(colours[i % std::size(colours)])});
        }
        bindings[i].sectionId = std::move(id);
    }
    if (placement.addEnd) score.sections.push_back({Uuid().toString(), "After draft", placement.beats.getEnd()});
    std::sort(score.sections.begin(), score.sections.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    if (auto valid = sectionMarkers::validate(score); valid.failed()) return valid;
    added = int(score.sections.size() - song.sections.size());
    if (added > 0) song.sections = std::move(score.sections);
    brief.arrangement = std::move(bindings);
    return Result::ok();
}

namespace
{
std::vector<String> cueIds(const std::vector<ArrangementCue>& cues)
{
    std::vector<String> ids;
    ids.reserve(cues.size());
    for (const auto& cue : cues) ids.push_back(cue.sectionId);
    return ids;
}
}

void DraftCueBindings::remember(const std::vector<ArrangementCue>& before, const std::vector<ArrangementCue>& after)
{
    if (before.empty() || before.size() != after.size()) return;
    auto old = cueIds(before);
    if (choices.empty() || old != assigned)
    {
        choices.clear();
        choices.push_back(std::move(old));
    }
    assigned = cueIds(after);
    attached = true;
    // Keep the original IDs for detachment and within the arrangement's undo depth.
    constexpr size_t maxBindings = 41;
    if (choices.back() != assigned)
    {
        if (choices.size() == maxBindings) choices.erase(choices.begin() + 1);
        choices.push_back(assigned);
    }
}

DraftCueBindings::Change DraftCueBindings::refresh(const Session& song, std::vector<ArrangementCue>& cues)
{
    if (choices.empty()) return Change::unchanged;
    if (cueIds(cues) != assigned)
    {
        *this = {};
        return Change::unchanged;
    }
    std::set<String> available;
    for (const auto& marker : song.sections) available.insert(marker.id);
    const auto found = std::find_if(choices.rbegin(), choices.rend(), [&](const auto& candidate) {
        return std::all_of(candidate.begin(), candidate.end(), [&](const auto& id) { return available.count(id) != 0; });
    });
    const bool linked = found != choices.rend();
    const auto& target = linked ? *found : choices.front();
    if (target == assigned && linked == attached) return Change::unchanged;
    if (target != assigned)
    {
        assigned = target;
        for (size_t i = 0; i < cues.size(); ++i) cues[i].sectionId = target[i];
    }
    attached = linked;
    return linked ? Change::linked : Change::detached;
}
namespace
{
constexpr int maxImportedImageBytes = 32 * 1024 * 1024;
constexpr uint64 maxImportedImagePixels = 48000000;

struct ImageDimensions { uint32 width = 0, height = 0; };

ImageDimensions jpegDimensions(const MemoryBlock& file)
{
    const auto* bytes = static_cast<const uint8*>(file.getData());
    const auto count = file.getSize();
    if (count < 4 || bytes[0] != 0xff || bytes[1] != 0xd8) return {};
    for (size_t at = 2; at + 2 < count;)
    {
        if (bytes[at++] != 0xff) return {};
        while (at < count && bytes[at] == 0xff) ++at;
        if (at + 2 >= count) return {};
        const auto marker = bytes[at++];
        if (marker == 0xda || marker == 0xd9) break;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        const auto length = ByteOrder::bigEndianShort(bytes + at);
        if (length < 2 || length > count - at) return {};
        const bool frame = marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc;
        if (frame && length >= 8)
            return {ByteOrder::bigEndianShort(bytes + at + 5), ByteOrder::bigEndianShort(bytes + at + 3)};
        at += length;
    }
    return {};
}

ImageDimensions rasterDimensions(const MemoryBlock& file)
{
    const auto* bytes = static_cast<const uint8*>(file.getData());
    constexpr uint8 pngHeader[]{0x89, 0x50, 0x4e, 0x47, 0xd, 0xa, 0x1a, 0xa};
    if (file.getSize() >= 33 && std::memcmp(bytes, pngHeader, sizeof pngHeader) == 0 &&
        ByteOrder::bigEndianInt(bytes + 8) == 13 && std::memcmp(bytes + 12, "IHDR", 4) == 0)
        return {ByteOrder::bigEndianInt(bytes + 16), ByteOrder::bigEndianInt(bytes + 20)};
    return jpegDimensions(file);
}

var baseRequestBody(const Brief &b)
{
    String direction=b.direction.trim();
    if (direction.isEmpty() && !b.arrangement.empty())
        direction = "Create a musical performance following the timed arrangement.";
    else if (direction.isEmpty() && b.scoreGuide.trim().isNotEmpty())
        direction = "Create a musical performance following the supplied MIDI score guide.";
    else if (direction.isEmpty() && b.rhythmGuide.text.trim().isNotEmpty())
        direction = "Create a musical performance shaped by the supplied rhythm guide.";
    else if (direction.isEmpty() && b.harmonyGuide.text.trim().isNotEmpty())
        direction = "Create a musical performance using the supplied harmony guide.";
    else if (direction.isEmpty() && !b.images.empty())
        direction = "Compose music inspired by the attached images.";
    const auto part = b.instrumentPart && validInstrumentPart(*b.instrumentPart) ? &*b.instrumentPart : nullptr;
    String prompt;
    if (part)
    {
        const auto& target = part->timing;
        prompt = "Generate one complete " + instrumentRoleName(part->role).toLowerCase() +
                 " in isolation for the full requested span. Leave out vocals and other accompaniment. "
                 "Use the producer's musical guides as context for this one part.\n\n";
        prompt += "The target spans " + String(part->bars) + (part->bars == 1 ? " bar" : " bars") +
                  (part->wholeBars ? String{} : " with partial bar boundaries") + " and " +
                  String(target.endBeat - target.startBeat, 4) + " quarter notes. Starting tempo: " +
                  String(target.bpm, 3) + " quarter-note BPM.";
        if (part->variableTempo)
            prompt += " The tempo varies during the target and finishes at " + String(part->endBpm, 3) + " quarter-note BPM.";
        prompt += " Approximate duration: " + String(b.seconds) + " seconds.\n\n";
        prompt += direction;
    }
    else
        prompt = direction + "\n\nTempo: " + String(b.bpm, 1) + " BPM. Approximate duration: " +
                 String(b.seconds) + " seconds.";
    if (!b.arrangement.empty())
        prompt += (part ? "\n\nTimed arrangement for this one instrument part\n" : "\n\nTimed arrangement\n") +
                  arrangementPrompt(b.arrangement);
    if (b.scoreGuide.trim().isNotEmpty())
        prompt += (part && b.partScore ? "\n\nProducer-approved written part score\n"
                                      : "\n\nMusical reference from the producer's MIDI score.\n") +
                  b.scoreGuide.trim().substring(0, maxScoreCharacters) + "\n";
    if (b.rhythmGuide.text.trim().isNotEmpty())
        prompt += "\n\nProducer's reviewed rhythm direction\n" +
                  b.rhythmGuide.text.trim().substring(0, maxRhythmCharacters) + "\n";
    if (b.harmonyGuide.text.trim().isNotEmpty())
        prompt += "\n\nProducer's reviewed harmony direction\n" +
                  b.harmonyGuide.text.trim().substring(0, maxHarmonyCharacters) + "\n";
    const bool hasSectionHarmony = part && std::any_of(b.arrangement.begin(), b.arrangement.end(),
        [](const auto& cue) { return !cue.harmony.empty(); });
    if (b.key.isNotEmpty())
        prompt += hasSectionHarmony ? " Overall tonal context: " + b.key + "." : " Musical key: " + b.key + ".";
    if (hasSectionHarmony)
        prompt += " Follow the listed section keys and chords at their timestamps. Use the overall tonal context where a section has no key.";
    if (b.instrumental || part)
        prompt += " Instrumental only. No vocals.";
    else if (b.lyrics.isNotEmpty())
        prompt += "\n\nLyrics:\n" + b.lyrics;
    auto body = obj();
    set(body, "model", model);
    set(body, "store", false);
    set(body, "input", prompt);
    if (b.outputFormat == OutputFormat::wav)
    {
        auto format = obj();
        set(format, "type", "audio");
        set(format, "mime_type", outputMimeType(b.outputFormat));
        set(body, "response_format", format);
    }
    return body;
}
} // namespace

var requestBody(const Brief& b)
{
    // A brief with images must use the project-aware builder to resolve and verify its files.
    return lyriaSource(b) && b.images.empty() ? baseRequestBody(b) : var{};
}

Result prepareSamplePrompt(const Brief& brief, String& output, const String& credential)
{
    if (!sampleSource(brief))
        return bad("Choose a Stable Audio one-shot or loop.");
    if (!brief.images.empty() || brief.alternate)
        return bad("This sample mode cannot use image references or an alternate parent take.");
    if (brief.audioReference && !validAudioReference(*brief.audioReference))
        return bad("The saved audio reference is invalid.");
    if (brief.lyrics.trim().isNotEmpty())
        return bad("Remove lyrics from the instrument sample brief.");
    const bool loop = brief.instrumentSource == InstrumentSource::loop;
    if (loop && ((!brief.instrumentPart && !brief.audioReference) ||
                 (brief.instrumentPart && (!validInstrumentPart(*brief.instrumentPart) ||
                   brief.instrumentPart->scope == InstrumentPartScope::song))))
        return bad("Review a clip, loop or section target for the sample.");
    if (!loop && (brief.seconds < 1 || brief.seconds > 15 || !brief.arrangement.empty()))
        return bad("Choose a one-shot duration from 1 to 15 seconds without a timed arrangement.");
    if (auto status = validateArrangement(brief); status.failed()) return status;
    const auto safe = cleanBrief(brief, credential);
    const auto direction = safe.direction.trim();
    if (direction.isEmpty() && safe.scoreGuide.trim().isEmpty() &&
        safe.rhythmGuide.text.trim().isEmpty() && safe.harmonyGuide.text.trim().isEmpty() &&
        safe.arrangement.empty())
        return bad("Describe the instrument sample you want.");
    StringArray blocks;
    if (direction.isNotEmpty()) blocks.add(direction);
    if (loop && safe.instrumentPart)
    {
        const auto &part = *safe.instrumentPart;
        auto timing = "Instrument: " + instrumentRoleName(part.role) +
            ". Quarter-note BPM: " + String(part.timing.bpm, 3);
        if (part.variableTempo) timing += " to " + String(part.endBpm, 3);
        timing += ". Reviewed length: " + String(part.timing.endBeat - part.timing.startBeat, 4) +
                  " quarter notes, " + String(part.timing.seconds, 4) + " seconds.";
        blocks.add(std::move(timing));
    }
    else if (loop && safe.audioReference && std::isfinite(safe.bpm) &&
             safe.bpm >= minimumTempo && safe.bpm <= maximumTempo)
        blocks.add("Project tempo at the audio reference start: " + String(safe.bpm, 3) + " quarter-note BPM.");
    if (safe.key.trim().isNotEmpty()) blocks.add("Tonal context: " + safe.key.trim() + ".");
    if (!safe.arrangement.empty()) blocks.add(arrangementPrompt(safe.arrangement));
    if (safe.scoreGuide.trim().isNotEmpty()) blocks.add(safe.scoreGuide.trim());
    if (safe.rhythmGuide.text.trim().isNotEmpty()) blocks.add(safe.rhythmGuide.text.trim());
    if (safe.harmonyGuide.text.trim().isNotEmpty()) blocks.add(safe.harmonyGuide.text.trim());
    output = blocks.joinIntoString("\n\n");
    return Result::ok();
}

namespace
{
constexpr auto audioReferenceFolder = "Sources/Generations/Conditioning/";
constexpr auto maxReferenceBytes = stableAudio::maxRequestBytes - stableAudio::referenceBodyHeadroom;

String audioReferencePath(const String& sha256)
{
    return audioReferenceFolder + sha256 + ".wav";
}

bool validAudioOriginIds(const String& track, const String& clip)
{
    return track.isNotEmpty() && track.length() <= 128 && !track.containsAnyOf("\r\n\t") &&
           clip.length() <= 128 && !clip.containsAnyOf("\r\n\t");
}

bool validAudioOriginBounds(Range<double> beats)
{
    return std::isfinite(beats.getStart()) && std::isfinite(beats.getEnd()) && beats.getStart() >= 0. &&
           !beats.isEmpty() && beats.getEnd() <= maxProjectQuarterNotes;
}

bool validAudioReferenceOrigin(const AudioReferenceOrigin& origin)
{
    return validAudioOriginIds(origin.trackId, origin.clipId) && validAudioOriginBounds(origin.beats) &&
           origin.sourceSHA256.length() == 64 && origin.sourceSHA256.containsOnly("0123456789abcdef") &&
           (origin.kind == AudioReferenceOriginKind::audio || origin.kind == AudioReferenceOriginKind::instrument);
}

bool validAudioReference(const AudioReference& reference)
{
    return reference.sha256.length() == 64 && reference.sha256.containsOnly("0123456789abcdef") &&
           reference.relativePath == audioReferencePath(reference.sha256) && reference.bytes >= 44 &&
           reference.bytes <= int64(maxReferenceBytes) && std::isfinite(reference.seconds) &&
           reference.seconds >= stableAudio::minReferenceSeconds && reference.seconds <= stableAudio::maxSeconds &&
           std::isfinite(reference.strength) && reference.strength >= 0. && reference.strength <= 1. &&
           (!reference.origin || validAudioReferenceOrigin(*reference.origin));
}

Result inspectReferenceWave(const MemoryBlock& bytes, double& seconds)
{
    const auto* data = static_cast<const char*>(bytes.getData());
    const size_t size = bytes.getSize();
    if (size < 44 || size > maxReferenceBytes || std::memcmp(data, "RIFF", 4) != 0 ||
        std::memcmp(data + 8, "WAVE", 4) != 0 || ByteOrder::littleEndianInt(data + 4) != size - 8)
        return bad("The audio reference must be a complete WAV file within the request size limit.");
    uint32 sampleBytes = 0;
    bool sawData = false;
    for (size_t at = 12; at < size;)
    {
        if (size - at < 8) return bad("The audio reference WAV is incomplete.");
        const auto length = size_t(ByteOrder::littleEndianInt(data + at + 4));
        const auto padded = length + (length & 1);
        if (padded > size - at - 8) return bad("The audio reference WAV is incomplete.");
        if (std::memcmp(data + at, "data", 4) == 0)
        {
            if (sawData) return bad("The audio reference WAV contains more than one audio stream.");
            sawData = true;
            sampleBytes = uint32(length);
        }
        at += 8 + padded;
    }
    std::unique_ptr<AudioFormatReader> reader(WavAudioFormat().createReaderFor(new MemoryInputStream(bytes, false), true));
    if (!reader || !sawData || !std::isfinite(reader->sampleRate) || reader->sampleRate <= 0. ||
        reader->numChannels < 1 || reader->numChannels > 2 || reader->lengthInSamples <= 0 ||
        reader->bitsPerSample < 8 || reader->bitsPerSample > 32 || reader->bitsPerSample % 8 != 0 ||
        uint64(reader->lengthInSamples) * reader->numChannels * (reader->bitsPerSample / 8) != sampleBytes)
        return bad("The audio reference must be a readable mono or stereo WAV.");
    const double duration = double(reader->lengthInSamples) / reader->sampleRate;
    if (!std::isfinite(duration) || duration < stableAudio::minReferenceSeconds || duration > stableAudio::maxSeconds)
        return bad("Stable Audio needs an audio reference from 6 to 380 seconds within the request size limit.");
    seconds = duration;
    return Result::ok();
}

Result verifyReferenceWave(const AudioReference& reference, const MemoryBlock& bytes)
{
    if (!validAudioReference(reference) || int64(bytes.getSize()) != reference.bytes ||
        SHA256(bytes).toHexString() != reference.sha256)
        return bad("The collected audio reference is missing or changed.");
    double seconds = 0.;
    if (auto read = inspectReferenceWave(bytes, seconds); read.failed()) return read;
    if (std::abs(seconds - reference.seconds) > 1.0e-9)
        return bad("The collected WAV does not match the saved reference duration.");
    return Result::ok();
}

Result loadReferenceWave(const File& project, const AudioReference& reference, File& file, MemoryBlock& output)
{
    if (!validAudioReference(reference)) return bad("The saved audio reference is invalid.");
    if (auto path = projectMedia::resolvePath(project, reference.relativePath, file); path.failed()) return path;
    if (!file.existsAsFile() || file.getSize() != reference.bytes)
        return bad("The collected audio reference is missing or changed.");
    FileInputStream stream(file);
    MemoryBlock bytes;
    if (!stream.openedOk() || stream.readIntoMemoryBlock(bytes, size_t(reference.bytes) + 1) != size_t(reference.bytes))
        return bad("Could not read the collected audio reference.");
    if (auto result = verifyReferenceWave(reference, bytes); result.failed()) return result;
    output = std::move(bytes);
    return Result::ok();
}

Result publishAudioReference(const File& project, const AudioReference& reference, const MemoryBlock& bytes)
{
    File file;
    if (auto path = projectMedia::resolvePath(project, reference.relativePath, file); path.failed()) return path;
    if (auto made = file.getParentDirectory().createDirectory(); made.failed()) return made;
    if (auto path = projectMedia::resolvePath(project, reference.relativePath, file); path.failed()) return path;
    if (!file.exists())
    {
        TemporaryFile pending(file, TemporaryFile::useHiddenFile);
        if (!pending.getFile().replaceWithData(bytes.getData(), bytes.getSize()) ||
            (!publishNewFile(pending.getFile(), file) && !file.existsAsFile()))
            return bad("Could not collect the reviewed WAV in the project.");
    }
    MemoryBlock verified;
    return loadReferenceWave(project, reference, file, verified);
}
} // namespace

Result decodeAudioReference(const var& brief, std::optional<AudioReference>& output)
{
    const auto* fields = brief.getDynamicObject();
    if (!fields || !fields->hasProperty("audioReference"))
    {
        output.reset();
        return Result::ok();
    }
    const auto row = brief["audioReference"];
    const auto number = [](const var& value) { return value.isDouble() || value.isInt() || value.isInt64(); };
    if (!row.isObject() || !row["path"].isString() || !row["sha256"].isString() ||
        !(row["bytes"].isInt() || row["bytes"].isInt64()) || !number(row["seconds"]) || !number(row["strength"]) ||
        (row.hasProperty("label") && !row["label"].isString()) || text(brief, "provider") != stableProvider ||
        (text(brief, "instrumentSource") != "loop" && text(brief, "instrumentSource") != "oneShot"))
        return bad("The saved audio reference is invalid.");
    AudioReference reference{text(row, "path"), text(row, "sha256"), int64(row["bytes"]), double(row["seconds"]),
                             double(row["strength"]), safeLine(text(row, "label"), {}, 120)};
    if (row.hasProperty("origin"))
    {
        const auto origin = row["origin"];
        if (!origin.isObject() || !origin["version"].isInt() || int(origin["version"]) != 1 ||
            !origin["trackId"].isString() || !origin["clipId"].isString() || !origin["sourceSHA256"].isString() ||
            !number(origin["startBeat"]) || !number(origin["endBeat"]) ||
            (origin.hasProperty("kind") && (!origin["kind"].isString() || text(origin, "kind") != "instrument")) ||
            !(double(origin["endBeat"]) > double(origin["startBeat"])))
            return bad("The saved audio reference's arrangement origin is invalid.");
        reference.origin = AudioReferenceOrigin{text(origin, "trackId"), text(origin, "clipId"), text(origin, "sourceSHA256"),
            {double(origin["startBeat"]), double(origin["endBeat"])}, origin.hasProperty("kind")
                ? AudioReferenceOriginKind::instrument : AudioReferenceOriginKind::audio};
    }
    if (!validAudioReference(reference)) return bad("The saved audio reference is invalid.");
    output = std::move(reference);
    return Result::ok();
}

Result collectAudioReference(const File& project, const File& source, AudioReference& output, double strength)
{
    if (project == File{} || !source.existsAsFile() || source.isSymbolicLink() || source.getSize() < 44 ||
        source.getSize() > int64(maxReferenceBytes))
        return bad("Choose a complete WAV reference within the request size limit.");
    if (!std::isfinite(strength) || strength < 0. || strength > 1.)
        return bad("Set audio reference strength from 0 to 1.");
    FileInputStream stream(source);
    MemoryBlock bytes;
    if (!stream.openedOk() || stream.readIntoMemoryBlock(bytes, maxReferenceBytes + 1) > maxReferenceBytes)
        return bad("Could not read the reviewed WAV within the request size limit.");
    double seconds = 0.;
    if (auto read = inspectReferenceWave(bytes, seconds); read.failed()) return read;
    const auto sha = SHA256(bytes).toHexString();
    AudioReference reference{audioReferencePath(sha), sha, int64(bytes.getSize()), seconds, strength,
                             safeLine(source.getFileNameWithoutExtension(), {}, 120)};
    if (auto result = publishAudioReference(project, reference, bytes); result.failed()) return result;
    output = std::move(reference);
    return Result::ok();
}

Result readAudioReference(const File& project, const AudioReference& reference, MemoryBlock& output)
{
    File file;
    return loadReferenceWave(project, reference, file, output);
}

Result resolveAudioReference(const File& project, const AudioReference& reference, File& output)
{
    MemoryBlock bytes;
    File file;
    if (auto result = loadReferenceWave(project, reference, file, bytes); result.failed()) return result;
    output = std::move(file);
    return Result::ok();
}

namespace
{
Result verifyImageBytes(const ImageReference& image, const MemoryBlock& bytes)
{
    if (bytes.getSize() != size_t(image.bytes) || SHA256(bytes).toHexString() != image.sha256)
        return bad("Missing or changed image reference: " + image.name);
    const auto dimensions = jpegDimensions(bytes);
    if (dimensions.width != uint32(image.width) || dimensions.height != uint32(image.height))
        return bad("Image dimensions differ from the saved reference: " + image.name);
    return Result::ok();
}
}

Result readImageReference(const File& project, const ImageReference& image, MemoryBlock& out)
{
    if (!validImageReference(image)) return bad("The saved image reference is invalid. Review the brief's images.");
    File file;
    if (auto path = projectMedia::resolvePath(project, imageReferencePath(image), file); path.failed()) return path;
    if (!file.existsAsFile() || file.getSize() != image.bytes)
        return bad("Missing or changed image reference: " + image.name);
    FileInputStream stream(file);
    MemoryBlock bytes;
    if (!stream.openedOk() || stream.readIntoMemoryBlock(bytes, size_t(image.bytes) + 1) != size_t(image.bytes))
        return bad("Missing or changed image reference: " + image.name);
    if (auto result = verifyImageBytes(image, bytes); result.failed()) return result;
    out = std::move(bytes);
    return Result::ok();
}

Result collectImageReference(const File& project, const File& source, ImageReference& out)
{
    if (!source.existsAsFile() || source.getSize() <= 0 || source.getSize() > maxImportedImageBytes)
        return bad("Choose a JPEG or PNG up to 32 MiB.");
    FileInputStream stream(source);
    MemoryBlock original;
    if (!stream.openedOk() || stream.readIntoMemoryBlock(original, maxImportedImageBytes + 1) > maxImportedImageBytes)
        return bad("Could not read the selected image.");
    const auto dimensions = rasterDimensions(original);
    if (dimensions.width == 0 || dimensions.height == 0)
        return bad("Choose a valid JPEG or PNG image.");
    if (uint64(dimensions.width) * dimensions.height > maxImportedImagePixels)
        return bad("Choose a copy of the image under 48 megapixels.");
    const auto decoded = ImageFileFormat::loadFrom(original.getData(), original.getSize());
    if (!decoded.isValid() || uint32(decoded.getWidth()) != dimensions.width || uint32(decoded.getHeight()) != dimensions.height)
        return bad("Could not decode the selected image.");

    const auto largest = double(std::max(dimensions.width, dimensions.height));
    for (const int edge : {maxImageReferenceEdge, 1200, 900, 680})
    {
        const double scale = std::min(1., edge / largest);
        const int width = std::max(1, roundToInt(dimensions.width * scale));
        const int height = std::max(1, roundToInt(dimensions.height * scale));
        Image rgb(Image::RGB, width, height, true);
        Graphics pixels(rgb);
        pixels.fillAll(Colours::white);
        pixels.setImageResamplingQuality(Graphics::highResamplingQuality);
        pixels.drawImage(decoded, 0, 0, width, height, 0, 0, decoded.getWidth(), decoded.getHeight());
        MemoryOutputStream encoded;
        JPEGImageFormat jpeg;
        jpeg.setQuality(.9f);
        if (!jpeg.writeImageToStream(rgb, encoded)) return bad("Could not prepare a JPEG reference.");
        if (encoded.getDataSize() > maxImageReferenceBytes) continue;
        const auto bytes = encoded.getMemoryBlock();
        auto name = safeLine(source.getFileNameWithoutExtension(), {}, 120);
        if (name.isEmpty()) name = "Image reference";
        ImageReference image{name, SHA256(bytes).toHexString(), int(bytes.getSize()), width, height};
        File file;
        const auto relative = imageReferencePath(image);
        if (auto path = projectMedia::resolvePath(project, relative, file); path.failed()) return path;
        if (auto ready = file.getParentDirectory().createDirectory(); ready.failed()) return ready;
        if (auto path = projectMedia::resolvePath(project, relative, file); path.failed()) return path;
        if (!file.exists())
        {
            TemporaryFile pending(file);
            if (!pending.getFile().replaceWithData(bytes.getData(), bytes.getSize()))
                return bad("Could not write the collected image reference.");
            if (!publishNewFile(pending.getFile(), file) && !file.existsAsFile())
                return bad("Could not publish the collected image reference.");
        }
        MemoryBlock verified;
        if (auto read = readImageReference(project, image, verified); read.failed()) return read;
        out = std::move(image);
        return Result::ok();
    }
    return bad("Could not make a compact reference copy of the image.");
}

Result requestBody(const File& project, const Brief& brief, var& out)
{
    if (!lyriaSource(brief))
        return bad("Build sample requests with the selected audio provider.");
    if (brief.instrumentPart && !validInstrumentPart(*brief.instrumentPart))
        return bad("Review the saved instrument part before generating.");
    if (auto valid = validateArrangement(brief); valid.failed()) return valid;
    if (auto valid = validateImageReferences(brief.images); valid.failed()) return valid;
    auto body = baseRequestBody(brief);
    if (!brief.images.empty())
    {
        Array<var> parts;
        auto prompt = obj();
        set(prompt, "type", "text");
        set(prompt, "text", body["input"]);
        parts.add(std::move(prompt));
        for (const auto& image : brief.images)
        {
            MemoryBlock bytes;
            if (auto read = readImageReference(project, image, bytes); read.failed()) return read;
            auto part = obj();
            set(part, "type", "image");
            set(part, "mime_type", imageReferenceMime);
            set(part, "data", Base64::toBase64(bytes.getData(), bytes.getSize()));
            parts.add(std::move(part));
        }
        set(body, "input", std::move(parts));
    }
    out = std::move(body);
    return Result::ok();
}
Result previewRequest(const File& project, const Brief& brief, const String& credential, RequestPreview& out)
{
    const auto clean = cleanBrief(brief, credential);
    var body;
    if (auto r = requestBody(project, clean, body); r.failed()) return r;
    auto input = body["input"];
    String prompt;
    if (input.isString()) prompt = input.toString();
    else if (const auto* blocks = input.getArray())
        for (const auto& item : *blocks)
            if (text(item, "type") == "text") prompt += text(item, "text");
    const auto payload = JSON::toString(body, true);
    out = {std::move(prompt), SHA256(payload.toRawUTF8(), payload.getNumBytesAsUTF8()).toHexString(), model,
           apiRevision, clean.outputFormat == OutputFormat::wav ? "WAV" : "MP3", int(clean.images.size())};
    return Result::ok();
}

namespace
{
var redactDraft(const var& value, const String& credential)
{
    if (value.isString()) return scrub(value.toString(), credential);
    if (const auto* fields = value.getDynamicObject())
    {
        auto safe = obj();
        for (const auto& field : fields->getProperties())
        {
            std::optional<AudioReference> reference;
            if (field.name == Identifier("audioReference") && decodeAudioReference(value, reference).wasOk() && reference)
            {
                reference->label = safeLine(reference->label, credential, 120);
                set(safe, field.name, encodeAudioReference(*reference));
            }
            else set(safe, field.name, redactDraft(field.value, credential));
        }
        return safe;
    }
    if (const auto* list = value.getArray())
    {
        Array<var> safe;
        for (const auto& item : *list) safe.add(redactDraft(item, credential));
        return safe;
    }
    return value;
}

Result decodeDraftBrief(const var& value, Brief& output)
{
    if (!value.isObject() || !value["title"].isString() || !value["direction"].isString() ||
        !value["lyrics"].isString() || !value["key"].isString() || !value["instrumental"].isBool() ||
        !value["seconds"].isInt() || !knownSourceFields(value) ||
        !(double(value["bpm"]) >= minimumTempo && double(value["bpm"]) <= maximumTempo) ||
        (value["outputFormat"].toString() != outputMimeType(OutputFormat::wav) &&
         value["outputFormat"].toString() != outputMimeType(OutputFormat::mp3)))
        return bad("The saved generation draft has invalid settings.");
    auto brief = decode(value);
    if (auto result = decodeImageReferences(value, brief.images); result.failed()) return result;
    if (auto result = decodeAlternateOrigin(value, brief.alternate); result.failed()) return result;
    if (brief.audioReference && (!brief.images.empty() || brief.alternate))
        return bad("An audio reference draft must use the collected WAV alone.");
    if (value.hasProperty("instrumentPart") && !brief.instrumentPart)
        return bad("The saved draft has an invalid instrument part target.");
    const auto* fields = value.getDynamicObject();
    if ((fields->hasProperty("section") && !brief.section) ||
        (fields->hasProperty("arrangement") && (!value["arrangement"].isArray() ||
         brief.arrangement.size() != size_t(value["arrangement"].size()))))
        return bad("The saved draft has an invalid song section or timed arrangement.");
    output = std::move(brief);
    return Result::ok();
}
}

Result saveDraft(const File& project, const Brief& brief, Draft& output, const String& credential, bool followsProjectTempo)
{
    if (!lyriaSource(brief) && !sampleSource(brief))
        return bad("Choose a valid generation provider and source kind.");
    if (brief.instrumentPart && !validInstrumentPart(*brief.instrumentPart))
        return bad("Review the instrument part target before saving the draft.");
    const auto safeBrief = redactDraft(encode(brief), credential);
    Draft draft;
    if (auto result = decodeDraftBrief(safeBrief, draft.brief); result.failed()) return result;
    if (draft.brief.audioReference)
    {
        File reference;
        if (auto result = resolveAudioReference(project, *draft.brief.audioReference, reference); result.failed())
            return result;
    }
    const auto id = Uuid().toString();
    const auto relative = String(draftsFolder) + "/" + id + ".json";
    if (auto result = projectMedia::resolvePath(project, relative, draft.file); result.failed()) return result;
    if (auto result = draft.file.getParentDirectory().createDirectory(); result.failed()) return result;
    if (auto result = projectMedia::resolvePath(project, relative, draft.file); result.failed()) return result;
    draft.created = Time::getCurrentTime();
    draft.followsProjectTempo = followsProjectTempo;
    auto doc = obj();
    set(doc, "format", "Undercut generation draft");
    set(doc, "version", 1);
    set(doc, "id", id);
    set(doc, "created", draft.created.toISO8601(true));
    set(doc, "followsProjectTempo", draft.followsProjectTempo);
    set(doc, "brief", safeBrief);
    TemporaryFile pending(draft.file, TemporaryFile::useHiddenFile);
    if (!pending.getFile().replaceWithText(JSON::toString(doc, false, 17), false, false, "\n") ||
        !publishNewFile(pending.getFile(), draft.file))
        return bad("Could not publish a new generation draft.");
    output = std::move(draft);
    return Result::ok();
}

Result readDraft(const File& project, const File& file, Draft& output)
{
    if (file == File{} || file.getParentDirectory() != project.getChildFile(draftsFolder) || !file.hasFileExtension("json"))
        return bad("Choose a saved draft in this project.");
    Draft draft;
    const auto relative = file.getRelativePathFrom(project).replaceCharacter('\\', '/');
    if (auto result = projectMedia::resolvePath(project, relative, draft.file); result.failed()) return result;
    if (draft.file.getSize() <= 0 || draft.file.getSize() > 128 * 1024 * 1024)
        return bad("The saved generation draft is unavailable.");
    const auto doc = JSON::parse(draft.file);
    draft.created = Time::fromISO8601(text(doc, "created"));
    if (text(doc, "format") != "Undercut generation draft" || int(doc["version"]) != 1 ||
        text(doc, "id") != draft.file.getFileNameWithoutExtension() || draft.created.toMilliseconds() <= 0)
        return bad("The saved generation draft is invalid.");
    if (auto result = decodeDraftBrief(redactDraft(doc["brief"], {}), draft.brief); result.failed()) return result;
    if (draft.brief.provider == GenerationProvider::localAudio)
        return bad("This project take is not a generation draft.");
    draft.followsProjectTempo = bool(doc["followsProjectTempo"]);
    output = std::move(draft);
    return Result::ok();
}

std::vector<Draft> drafts(const File& project)
{
    std::vector<Draft> found;
    File folder;
    if (projectMedia::resolvePath(project, draftsFolder, folder).failed()) return found;
    for (const auto& file : folder.findChildFiles(File::findFiles, false, "*.json"))
    {
        if (file.getFileName().startsWithChar('.')) continue;
        Draft draft;
        if (readDraft(project, file, draft).wasOk()) found.push_back(std::move(draft));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.created != b.created ? a.created > b.created : a.file.getFileName() < b.file.getFileName();
    });
    return found;
}

namespace
{
constexpr auto portableDraftFormat = "Undercut portable generation draft";
constexpr size_t maxPortableDraftBytes = 128 * 1024 * 1024 +
    std::max(maxImageReferences * size_t((maxImageReferenceBytes + 2) / 3) * 4, ((maxReferenceBytes + 2) / 3) * 4);

Result publishDraftImage(const File& project, const ImageReference& image, const MemoryBlock& bytes)
{
    File file;
    const auto relative = imageReferencePath(image);
    if (auto result = projectMedia::resolvePath(project, relative, file); result.failed()) return result;
    if (auto result = file.getParentDirectory().createDirectory(); result.failed()) return result;
    if (auto result = projectMedia::resolvePath(project, relative, file); result.failed()) return result;
    if (!file.exists())
    {
        TemporaryFile pending(file, TemporaryFile::useHiddenFile);
        if (!pending.getFile().replaceWithData(bytes.getData(), bytes.getSize()) ||
            (!publishNewFile(pending.getFile(), file) && !file.existsAsFile()))
            return bad("Could not collect the draft image: " + image.name);
    }
    MemoryBlock verified;
    return readImageReference(project, image, verified);
}
}

Result exportDraft(const File& project, const File& savedDraft, const File& destination, const String& credential)
{
    if (destination == File{} || destination.exists() || destination.isSymbolicLink())
        return bad("Choose a new file for the portable draft.");
    Draft draft;
    if (auto result = readDraft(project, savedDraft, draft); result.failed()) return result;
    if (draft.brief.audioReference) draft.brief.audioReference->origin.reset();
    if (draft.brief.instrumentPart && draft.brief.instrumentPart->fitClip)
    {
        draft.brief.instrumentPart->fitClip.reset();
        draft.brief.partScore.reset();
    }
    const auto safeBrief = redactDraft(encode(draft.brief), credential);
    if (auto result = decodeDraftBrief(safeBrief, draft.brief); result.failed()) return result;
    Array<var> images;
    for (const auto& image : draft.brief.images)
    {
        MemoryBlock bytes;
        if (auto result = readImageReference(project, image, bytes); result.failed()) return result;
        auto row = obj();
        set(row, "sha256", image.sha256);
        set(row, "jpeg", Base64::toBase64(bytes.getData(), bytes.getSize()));
        images.add(std::move(row));
    }
    auto package = obj();
    set(package, "format", portableDraftFormat);
    set(package, "version", 1);
    set(package, "brief", safeBrief);
    set(package, "followsProjectTempo", draft.followsProjectTempo);
    set(package, "images", images);
    if (draft.brief.audioReference)
    {
        const auto& reference = *draft.brief.audioReference;
        MemoryBlock bytes;
        if (auto result = readAudioReference(project, reference, bytes); result.failed()) return result;
        set(package, "referenceWav", Base64::toBase64(bytes.getData(), bytes.getSize()));
    }
    const auto text = JSON::toString(package, false, 17);
    if (text.getNumBytesAsUTF8() > maxPortableDraftBytes) return bad("The portable draft exceeds its supported file size.");
    TemporaryFile pending(destination, TemporaryFile::useHiddenFile);
    if (!pending.getFile().replaceWithText(text, false, false, "\n") ||
        !publishNewFile(pending.getFile(), destination)) return bad("Could not publish a new portable draft.");
    return Result::ok();
}

Result importDraft(const File& project, const File& file, Draft& output, const String& credential)
{
    if (!file.existsAsFile() || file.isSymbolicLink() || file.getSize() <= 0 || file.getSize() > int64(maxPortableDraftBytes))
        return bad("Choose a readable portable generation draft.");
    const auto package = JSON::parse(file);
    if (text(package, "format") != portableDraftFormat || int(package["version"]) != 1 ||
        !package["followsProjectTempo"].isBool()) return bad("This file is not a supported portable generation draft.");
    Brief brief;
    if (auto result = decodeDraftBrief(redactDraft(package["brief"], credential), brief); result.failed()) return result;
    if (brief.provider == GenerationProvider::localAudio)
        return bad("Choose a brief for Lyria or Stable Audio.");
    MemoryBlock referenceWav;
    if (brief.audioReference)
    {
        const auto& reference = *brief.audioReference;
        const auto encoded = package["referenceWav"];
        if (!encoded.isString() || int64(encoded.toString().length()) != ((reference.bytes + 2) / 3) * 4)
            return bad("The portable draft is missing its exact audio reference.");
        MemoryOutputStream decoded(referenceWav, false);
        if (!Base64::convertFromBase64(decoded, encoded.toString()))
            return bad("Could not decode the portable draft's audio reference.");
        decoded.flush();
        if (auto result = verifyReferenceWave(reference, referenceWav); result.failed()) return result;
    }
    else if (package.hasProperty("referenceWav"))
        return bad("The portable draft has audio data without a saved reference.");
    const auto embedded = package["images"];
    const auto* rows = embedded.getArray();
    if (!rows || rows->size() != int(brief.images.size())) return bad("The portable draft is missing its embedded images.");
    std::vector<MemoryBlock> assets(brief.images.size());
    for (size_t i = 0; i < brief.images.size(); ++i)
    {
        const auto& image = brief.images[i];
        const auto& row = rows->getReference(int(i));
        const auto base64 = text(row, "jpeg");
        if (text(row, "sha256") != image.sha256 || base64.length() != ((image.bytes + 2) / 3) * 4)
            return bad("The portable draft contains mismatched image data.");
        auto& bytes = assets[i];
        MemoryOutputStream decoded(bytes, false);
        if (!Base64::convertFromBase64(decoded, base64)) return bad("Could not decode a portable draft image.");
        decoded.flush();
        if (auto result = verifyImageBytes(image, bytes); result.failed()) return result;
        File existing;
        if (auto result = projectMedia::resolvePath(project, imageReferencePath(image), existing); result.failed()) return result;
        if (existing.exists())
        {
            MemoryBlock verified;
            if (auto result = readImageReference(project, image, verified); result.failed()) return result;
        }
    }
    // Keep the authored timing direction while preventing the imported brief from binding to another song's IDs.
    brief.section.reset();
    brief.alternate.reset();
    if (brief.audioReference) brief.audioReference->origin.reset();
    if (brief.instrumentPart && brief.instrumentPart->fitClip)
    {
        brief.instrumentPart->fitClip.reset();
        brief.partScore.reset();
    }
    for (auto& cue : brief.arrangement) cue.sectionId = Uuid().toString();
    for (size_t i = 0; i < brief.images.size(); ++i)
        if (auto result = publishDraftImage(project, brief.images[i], assets[i]); result.failed()) return result;
    if (brief.audioReference)
        if (auto result = publishAudioReference(project, *brief.audioReference, referenceWav); result.failed()) return result;
    return saveDraft(project, brief, output, {}, bool(package["followsProjectTempo"]));
}

String serviceError(const var &payload, int httpStatus, const String &apiKey)
{
    auto details = errorDetails(payload, httpStatus, apiKey);
    String title;
    if (httpStatus == 401 || httpStatus == 403)
        title = "Google denied the request. Check the key, model access and billing.";
    else if (httpStatus == 429)
        title = "Google's rate or quota limit was reached.";
    else if (httpStatus >= 300 && httpStatus < 400)
        title = "Google redirected the request. The redirect was declined.";
    else if (httpStatus >= 400)
        title = "Google returned HTTP " + String(httpStatus) + ".";
    else
        title = "Google returned " + safeLine(text(payload, "status"), apiKey, 60) + ".";
    auto status = text(details, "status");
    auto msg = text(details, "message");
    if (status.isNotEmpty())
        title += " " + status + ".";
    if (msg.isNotEmpty())
        title += " " + msg;
    if (auto *fields = details.getProperty("fields", {}).getArray())
        for (const auto &f : *fields)
            title += " " + text(f, "field") + ": " + text(f, "description");
    return title.trim();
}

Result beginReceipt(const File &project, const Brief &brief, Receipt &out, const String &key)
{
    if (project == File())
        return bad("Select a project before generating.");
    if (!lyriaSource(brief))
        return bad("Use the selected audio provider to prepare the sample request.");
    auto dir = libraryRoot(project).getChildFile("Requests");
    if (auto r = dir.createDirectory(); r.failed())
        return r;
    Receipt next;
    const auto sanitized = cleanBrief(brief, key);
    if (sanitized.alternate && !validAlternateOrigin(*sanitized.alternate))
        return bad("Review the alternate's parent take before generating.");
    var body;
    if (auto prepared = requestBody(project, sanitized, body); prepared.failed()) return prepared;
    next.payload = JSON::toString(body, true);
    const auto id = Uuid().toString();
    next.path = dir.getChildFile(id + ".json");
    next.record = obj();
    next.redactionKey = key;
    set(next.record, "id", id);
    set(next.record, "model", model);
    set(next.record, "apiRevision", apiRevision);
    set(next.record, "requestedAudio", sanitized.outputFormat == OutputFormat::wav ? "WAV" : "MP3");
    set(next.record, "brief", encode(sanitized));
    set(next.record, "payloadSHA256", SHA256(next.payload.toRawUTF8(), next.payload.getNumBytesAsUTF8()).toHexString());
    const auto now = Time::getCurrentTime().toISO8601(true);
    set(next.record, "created", now);
    set(next.record, "updated", now);
    set(next.record, "status", "submitted");
    if (auto r = atomicJson(next.path, next.record); r.failed())
        return r;
    out = std::move(next);
    return Result::ok();
}

Result beginProviderReceipt(const File& project, const Brief& brief, const ProviderReceiptSpec& spec,
                            Receipt& output, const String& secret)
{
    if (project == File() || !sampleSource(brief))
        return bad("Select a project and a Stable Audio sample before generating.");
    String context;
    if (auto status = prepareSamplePrompt(brief, context, secret); status.failed()) return status;
    const auto name = safeLine(spec.model, secret, 160);
    const auto url = safeLine(spec.endpoint, secret, 500);
    if (name.isEmpty() || name == model || url.isEmpty() || spec.prompt.trim().isEmpty() ||
        spec.payloadSHA256.length() != 64 || !spec.payloadSHA256.containsOnly("0123456789abcdef"))
        return bad("The audio provider request is missing its model, endpoint, prompt or fingerprint.");
    if (brief.audioReference)
    {
        if (name != stableAudio::model || url != stableAudio::audioEndpoint)
            return bad("This saved audio reference must use the Stable Audio audio-to-audio endpoint.");
        File reference;
        if (auto result = resolveAudioReference(project, *brief.audioReference, reference); result.failed()) return result;
    }
    else if (url == stableAudio::audioEndpoint)
        return bad("The audio-to-audio request is missing its reviewed audio reference.");
    File directory;
    if (auto path = projectMedia::resolvePath(project, "Sources/Generations/Requests", directory); path.failed())
        return path;
    if (auto status = directory.createDirectory(); status.failed()) return status;
    const auto id = Uuid().toString();
    const auto now = Time::getCurrentTime().toISO8601(true);
    const auto sanitized = cleanBrief(brief, secret);
    Receipt next;
    next.path = directory.getChildFile(id + ".json");
    next.record = obj();
    next.redactionKey = secret;
    set(next.record, "id", id);
    set(next.record, "provider", stableProvider);
    set(next.record, "model", name);
    set(next.record, "endpoint", url);
    set(next.record, "requestedAudio", sanitized.outputFormat == OutputFormat::wav ? "WAV" : "MP3");
    set(next.record, "brief", encode(sanitized));
    set(next.record, "prompt", scrub(spec.prompt, secret));
    set(next.record, "payloadSHA256", spec.payloadSHA256);
    set(next.record, "created", now);
    set(next.record, "updated", now);
    set(next.record, "status", "submitted");
    if (auto result = atomicJson(next.path, next.record); result.failed()) return result;
    output = std::move(next);
    return Result::ok();
}

Result readProviderReceipt(const File& project, const String& requestId, const String& modelName,
                           const String& endpoint, Brief& brief, Receipt& output, const String& secret,
                           const String& conditionedEndpoint)
{
    if (requestId.length() != 32 || !requestId.containsOnly("0123456789abcdef"))
        return bad("The saved generation request ID is invalid.");
    File path;
    if (auto resolved = projectMedia::resolvePath(project, "Sources/Generations/Requests/" + requestId + ".json", path);
        resolved.failed()) return resolved;
    if (!path.existsAsFile() || path.getSize() > 512 * 1024)
        return bad("The saved generation request could not be opened.");
    auto record = JSON::parse(path);
    if (!record.isObject() || text(record, "id") != requestId || text(record, "provider") != stableProvider ||
        text(record, "model") != modelName ||
        !record["brief"].isObject() || !knownSourceFields(record["brief"]))
        return bad("The saved request does not belong to this Stable Audio service.");
    const auto id = text(record, "remoteJobId");
    if (!record["remoteJobId"].isString() || id.length() != 64 || !id.containsOnly("0123456789abcdefABCDEF"))
        return bad("There is no recorded Stable Audio job ID. Undercut cannot confirm this submission or fetch its result.");
    const auto state = text(record, "status");
    const auto digest = text(record, "payloadSHA256");
    auto accepted = decode(record["brief"]);
    const auto& expectedEndpoint = accepted.audioReference ? conditionedEndpoint : endpoint;
    if (expectedEndpoint.isEmpty() || text(record, "endpoint") != expectedEndpoint)
        return bad("The saved request does not belong to this Stable Audio service.");
    if ((state != "submitted" && state != "failed" && state != "cancelled" && state != "completed") ||
        !sampleSource(accepted) ||
        (accepted.instrumentSource == InstrumentSource::loop && !accepted.instrumentPart && !accepted.audioReference) ||
        digest.length() != 64 || !digest.containsOnly("0123456789abcdef"))
        return bad("The saved Stable Audio request cannot be recovered.");
    if (accepted.audioReference)
    {
        auto canonicalRecord = record.clone();
        canonicalRecord.getDynamicObject()->removeProperty("receiptRevisionSHA256");
        const auto canonical = JSON::toString(canonicalRecord, true, 17);
        if (text(record, "receiptRevisionSHA256") != SHA256(canonical.toRawUTF8(), canonical.getNumBytesAsUTF8()).toHexString())
            return bad("The saved audio-to-audio request changed since it was accepted.");
    }
    Receipt next;
    next.path = path;
    next.record = std::move(record);
    next.redactionKey = secret;
    brief = std::move(accepted);
    output = std::move(next);
    return Result::ok();
}

namespace
{
Result retainPreviousProviderReceipt(const File& path, var& next)
{
    MemoryBlock bytes;
    if (path.getSize() > 512 * 1024 || !path.loadFileAsData(bytes) || bytes.getSize() > 512 * 1024)
        return bad("Could not read the previous Stable Audio request receipt.");
    const auto previous = JSON::parse(bytes.toString());
    const auto oldJob = text(previous, "remoteJobId");
    if (!previous.isObject() || text(previous, "provider") != stableProvider ||
        text(previous, "id") != text(next, "id") || text(previous, "payloadSHA256") != text(next, "payloadSHA256") ||
        (oldJob.isNotEmpty() && oldJob != text(next, "remoteJobId")))
        return bad("The saved Stable Audio request changed before this update.");
    auto chain = previous["previousReceiptHashes"];
    Array<var> hashes;
    if (const auto* existing = chain.getArray())
        for (const auto& item : *existing)
        {
            const auto hash = item.toString();
            if (hash.length() == 64 && hash.containsOnly("0123456789abcdef")) hashes.addIfNotAlreadyThere(hash);
        }
    // Keep one early checkpoint and the most recent exact receipt revisions.
    if (hashes.size() >= 512) hashes.removeRange(1, hashes.size() - 511);
    hashes.addIfNotAlreadyThere(SHA256(bytes).toHexString());
    set(next, "previousReceiptHashes", hashes);
    next.getDynamicObject()->removeProperty("receiptRevisionSHA256");
    const auto canonical = JSON::toString(next, true, 17);
    set(next, "receiptRevisionSHA256", SHA256(canonical.toRawUTF8(), canonical.getNumBytesAsUTF8()).toHexString());
    return Result::ok();
}
}

Result rememberProviderJob(Receipt& receipt, const String& remoteId)
{
    if (receipt.path == File() || text(receipt.record, "provider") != stableProvider ||
        text(receipt.record, "status") != "submitted")
        return bad("There is no active Stable Audio request receipt.");
    const auto id = safeLine(remoteId, receipt.redactionKey, 160);
    if (id.isEmpty()) return bad("The audio provider returned an empty job ID.");
    const auto known = text(receipt.record, "remoteJobId");
    if (known == id) return Result::ok();
    if (known.isNotEmpty()) return bad("The provider job does not match the existing request.");
    auto next = receipt.record.clone();
    set(next, "remoteJobId", id);
    set(next, "updated", Time::getCurrentTime().toISO8601(true));
    if (auto prior = retainPreviousProviderReceipt(receipt.path, next); prior.failed()) return prior;
    if (auto result = atomicJson(receipt.path, next); result.failed()) return result;
    receipt.record = std::move(next);
    return Result::ok();
}

Result finishReceipt(Receipt &receipt, const String &status, const String &message, const Take *take,
                     const String &interactionId)
{
    if (!receipt.record.isObject() || receipt.path == File())
        return bad("Missing request receipt.");
    if (status != "completed" && status != "failed" && status != "cancelled" && status != "rejected")
        return bad("Invalid request receipt status.");
    auto final = receipt.record.clone();
    set(final, "status", status);
    set(final, "updated", Time::getCurrentTime().toISO8601(true));
    if (message.isNotEmpty())
        set(final, "reason", safeLine(message, receipt.redactionKey, 1200));
    else if (status == "completed" && text(final, "provider") == stableProvider)
        final.getDynamicObject()->removeProperty("reason");
    if (interactionId.isNotEmpty())
    {
        const auto id = safeLine(interactionId, receipt.redactionKey, 160);
        const bool stable = text(receipt.record, "provider") == stableProvider;
        const auto known = text(receipt.record, "remoteJobId");
        if (stable && known.isNotEmpty() && id != known)
            return bad("The provider job does not match the existing request.");
        set(final, stable ? "remoteJobId" : "interactionId", id);
    }
    if (take && take->directory != File())
    {
        auto id = take->directory.getFileName();
        set(final, "takeId", id);
        set(final, "takeDirectory", "Sources/Generations/" + id);
    }
    if (text(final, "provider") == stableProvider && text(final, "remoteJobId").isNotEmpty())
        if (auto prior = retainPreviousProviderReceipt(receipt.path, final); prior.failed()) return prior;
    if (auto r = atomicJson(receipt.path, final); r.failed())
        return r;
    receipt.record = std::move(final);
    receipt.redactionKey.clear();
    receipt.payload.clear();
    return Result::ok();
}

namespace
{
struct AudioBlock
{
    String encoded, mime;
    const MemoryBlock* bytes = nullptr;
};

bool hasCompleteWaveContainer(FileInputStream& input, uint32 riffSize, bool rf64)
{
    uint64 declaredBytes = riffSize;
    if (rf64)
    {
        // RF64 writes the 64-bit RIFF length in the leading ds64 chunk.
        std::array<unsigned char, 16> ds64{};
        if (input.read(ds64.data(), int(ds64.size())) != int(ds64.size()) ||
            std::memcmp(ds64.data(), "ds64", 4) != 0 || ByteOrder::littleEndianInt(ds64.data() + 4) < 28)
            return false;
        declaredBytes = ByteOrder::littleEndianInt64(ds64.data() + 8);
    }
    return declaredBytes >= 4 && declaredBytes <= uint64(input.getTotalLength() - 8);
}

enum class TakeContainer { unreadable, incompleteWave, wave, mp3, unknown };
TakeContainer takeContainer(const File& file)
{
    FileInputStream input(file);
    std::array<unsigned char, 12> signature{};
    if (input.read(signature.data(), int(signature.size())) != int(signature.size()))
        return TakeContainer::unreadable;
    const auto* bytes = signature.data();
    const bool rf64 = std::memcmp(bytes, "RF64", 4) == 0;
    if ((std::memcmp(bytes, "RIFF", 4) == 0 || rf64) && std::memcmp(bytes + 8, "WAVE", 4) == 0)
        return hasCompleteWaveContainer(input, ByteOrder::littleEndianInt(bytes + 4), rf64)
            ? TakeContainer::wave : TakeContainer::incompleteWave;
    return std::memcmp(bytes, "ID3", 3) == 0 || (bytes[0] == 0xff && (bytes[1] & 0xe0) == 0xe0)
        ? TakeContainer::mp3 : TakeContainer::unknown;
}

Result saveAudio(const File &root, const var &metadataTemplate, const AudioBlock &block, int ordinal,
                 Take &result, File& retained, var& delivered)
{
    const auto raw = block.bytes != nullptr;
    const auto length = raw ? block.bytes->getSize() : block.encoded.getNumBytesAsUTF8();
    if (length == 0)
        return bad("The audio block contains no data.");
    if (length > size_t(maximumResponse))
        return bad(raw ? "The returned audio exceeded the supported take size."
                       : "Google's audio exceeded the supported take size.");
    const auto stagingId = Uuid().toString();
    const auto id = text(metadataTemplate, "provider") == stableProvider
        ? "stable-" + text(metadataTemplate, "requestId") : stagingId;
    const auto destination = root.getChildFile(id);
    if (destination.exists()) return bad("A take is already saved for this request.");
    Scratch pending{root.getChildFile(".pending-" + stagingId)};
    if (auto r = pending.folder.createDirectory(); r.failed())
        return r;
    auto temp = pending.folder.getChildFile("download.part");
    {
        auto output = temp.createOutputStream();
        if (!output)
            return bad("Could not write the generated source.");
        if (raw)
        {
            if (!output->write(block.bytes->getData(), length))
                return bad("Could not write the delivered audio bytes.");
        }
        else
        {
            const char *data = block.encoded.toRawUTF8();
            constexpr size_t chunk = 65536; // a multiple of four base64 characters
            for (size_t first = 0; first < length; first += chunk)
            {
                const auto count = int(std::min(chunk, length - first));
                if (!Base64::convertFromBase64(*output, String::fromUTF8(data + first, count)))
                    return bad("Google returned invalid audio data.");
                if (output->getStatus().failed()) return output->getStatus();
            }
        }
        output->flush();
        if (output->getStatus().failed())
            return output->getStatus();
    }
    const auto container = takeContainer(temp);
    if (container == TakeContainer::unreadable)
        return bad(raw ? "The provider returned incomplete audio." : "Google returned incomplete audio.");
    if (container == TakeContainer::incompleteWave)
        return bad(raw ? "The provider returned an incomplete WAV file."
                       : "Google returned an incomplete WAV file.");
    const auto wav = container == TakeContainer::wave;
    if (!wav && container != TakeContainer::mp3)
        return bad("The returned audio format is unsupported (" + block.mime + ").");
    auto audio = pending.folder.getChildFile(wav ? "source.wav" : "source.mp3");
    if (!temp.moveFileTo(audio))
        return bad("Could not finish writing the generated source.");
    const auto staged = pending.folder;
    // Recognized delivered audio belongs to the project even if inspecting it or publishing its record fails.
    pending.folder = File{};
    retained = audio;
    const auto deliveredBytes = audio.getSize();
    String deliveredSha;
    if (raw)
        deliveredSha = SHA256(*block.bytes).toHexString();
    else
    {
        FileInputStream original(audio);
        if (!original.openedOk() || deliveredBytes <= 0 || original.getTotalLength() != deliveredBytes)
            return bad("The audio source was retained, but its original bytes could not be verified.");
        deliveredSha = SHA256(original, deliveredBytes).toHexString();
        if (original.getPosition() != deliveredBytes || audio.getSize() != deliveredBytes)
            return bad("The audio source was retained, but its original bytes could not be verified.");
    }
    auto metadata = metadataTemplate.clone();
    set(metadata, "audio", audio.getFileName());
    set(metadata, "outputOrdinal", ordinal);
    auto measure = obj();
    set(measure, "actualMimeType", wav ? "audio/wav" : "audio/mpeg");
    set(measure, "reportedMimeType", block.mime);
    set(measure, "bytes", deliveredBytes);
    set(measure, "sha256", deliveredSha);
    set(metadata, "audioDelivery", measure);
    if (!raw)
    {
        // The library can finish decoding after a restart because the original and
        // its checksummed take record become visible in the same publication.
        set(metadata, "duration", 0.);
        set(metadata, "sourceStatus", "awaiting_decoder");
        set(metadata, "deliveryCheckpoint", 1);
        if (auto write = atomicJson(staged.getChildFile("take.json"), metadata); write.failed())
            return bad("The audio source was retained, but its take metadata could not be saved.");
        if (!publishNewFile(staged, destination))
            return bad("The audio source was retained in its staging folder.");
        retained = destination.getChildFile(audio.getFileName());
        if (!loadTake(destination, result, &metadata))
            return bad("The delivered source is saved. This computer could not decode it. The take library retries when reopened.");
        measure = metadata["audioDelivery"];
    }
    else
    {
        ExcerptSource decoded;
        const double seconds = decodeSourceInfo(audio, decoded) ? double(decoded.frames) / decoded.sampleRate : 0.;
        if (seconds > 0.) recordDecodedGeometry(measure, decoded);
        set(metadata, "duration", seconds);
        set(metadata, "sourceStatus", seconds > 0. ? "ready" : "awaiting_decoder");
        if (!staged.getChildFile("take.json").replaceWithText(JSON::toString(metadata,false,17)))
            return bad("The audio source was retained, but its take metadata could not be saved.");
        if (!staged.moveFileTo(destination))
            return bad("The audio source was retained in its staging folder.");
        retained = destination.getChildFile(audio.getFileName());
        if (seconds <= 0.)
            return bad("The delivered source is saved. This computer could not decode it. The take library retries when reopened.");
        if (!loadTake(destination, result))
            return bad("The generated source was retained, but its take could not be reopened.");
    }
    set(measure, "takeId", result.directory.getFileName());
    set(measure, "outputOrdinal", ordinal);
    delivered = std::move(measure);
    retained = File{};
    return Result::ok();
}

Result receiveBlocks(const File& project, const File& root, const var& meta, const std::vector<AudioBlock>& audio,
                     Take& result, var* receipt, const String& key)
{
    if (auto status = root.createDirectory(); status.failed()) return status;
    Array<var> ids, errors, recoverable, deliveries;
    Result lastError = bad("No usable audio was returned.");
    for (size_t i = 0; i < audio.size(); ++i)
    {
        Take candidate;
        File retained;
        var delivery;
        if (auto saved = saveAudio(root, meta, audio[i], int(i) + 1, candidate, retained, delivery); saved.wasOk())
        {
            ids.add(candidate.directory.getFileName());
            deliveries.add(std::move(delivery));
            result = std::move(candidate);
        }
        else
        {
            auto failure = obj();
            set(failure, "outputOrdinal", int(i) + 1);
            set(failure, "reason", safeLine(saved.getErrorMessage(), key, 240));
            if (retained != File{})
            {
                auto relative = retained.getRelativePathFrom(project).replaceCharacter('\\', '/');
                set(failure, "sourceFile", relative);
                auto savedSource = obj();
                set(savedSource, "outputOrdinal", int(i) + 1);
                set(savedSource, "sourceFile", relative);
                recoverable.add(savedSource);
                lastError = bad(saved.getErrorMessage() + " Source: " + relative);
            }
            else lastError = saved;
            errors.add(failure);
        }
    }
    if (receipt)
    {
        set(*receipt, "takeIds", ids);
        if (!deliveries.isEmpty()) set(*receipt, "audioDeliveries", deliveries);
        if (!recoverable.isEmpty()) set(*receipt, "recoverableSources", recoverable);
        if (!errors.isEmpty()) set(*receipt, "outputErrors", errors);
    }
    return ids.isEmpty() ? lastError : Result::ok();
}
} // namespace
Result receive(const File &project, const Brief &b, const var &interaction, Take &result, Receipt *receipt)
{
    if (!lyriaSource(b) || (receipt && text(receipt->record, "provider") == stableProvider))
        return bad("This response does not belong to a Lyria brief.");
    const String key = receipt ? receipt->redactionKey : String();
    const auto status = text(interaction, "status");
    const auto error = interaction.getProperty("error", {});
    if (error.isObject() || (error.isString() && error.toString().isNotEmpty()) ||
        (status.isNotEmpty() && status != "completed"))
        return bad(serviceError(interaction, 200, key));
    auto *steps = interaction.getProperty("steps", {}).getArray();
    if (!steps)
        return bad("Google returned no generated audio steps.");
    std::vector<AudioBlock> audio;
    StringArray returned;
    for (const auto &step : *steps)
    {
        if (text(step, "type") != "model_output")
            continue;
        if (auto *blocks = step.getProperty("content", {}).getArray())
            for (const auto &block : *blocks)
            {
                if (text(block, "type") == "audio")
                    audio.push_back({text(block, "data"), safeLine(text(block, "mime_type"), key, 48)});
                else if (text(block, "type") == "text")
                    returned.add(scrub(text(block, "text"), key));
            }
    }
    if (audio.empty())
    {
        String explanation = "Google returned no audio for this brief.";
        if (receipt)
        {
            auto issue = obj();
            set(issue,"status","NO_AUDIO");
            set(issue,"message",explanation);
            const auto detail = safeLine(returned.joinIntoString(" "),key,280);
            if (detail.isNotEmpty()) set(issue,"providerText",detail);
            set(receipt->record,"error",issue);
        }
        return bad(explanation + " Change the brief and try again.");
    }
    const auto root = libraryRoot(project);
    auto meta = obj();
    set(meta, "model", model);
    set(meta, "brief", encode(cleanBrief(b, key)));
    set(meta, "interaction", safeLine(text(interaction, "id"), key, 160));
    set(meta, "requestId", receipt ? text(receipt->record, "id") : Uuid().toString());
    set(meta, "outputCount", int(audio.size()));
    set(meta, "rejected", false);
    set(meta, "created", Time::getCurrentTime().toISO8601(true));
    set(meta, "returnedText", returned.joinIntoString("\n"));
    return receiveBlocks(project, root, meta, audio, result, receipt ? &receipt->record : nullptr, key);
}

Result receiveProviderAudio(const File& project, const Brief& brief, const MemoryBlock& bytes,
                            const String& mime, const String& remoteId, Take& output, Receipt& receipt)
{
    if (!sampleSource(brief) || text(receipt.record, "provider") != stableProvider ||
        text(receipt.record, "status") != "submitted" || receipt.record.hasProperty("takeIds"))
        return bad("This audio response does not match an active sample request.");
    const auto id = text(receipt.record, "id");
    const auto name = text(receipt.record, "model");
    if (id.isEmpty() || !projectMedia::portablePath(id) || id.containsChar('/') ||
        !receipt.record["model"].isString() || name.isEmpty() || name == model ||
        !knownSourceFields(receipt.record["brief"]) ||
        text(receipt.record["brief"], "provider") != stableProvider)
        return bad("The sample request receipt is invalid.");
    File root, request;
    if (auto path = projectMedia::resolvePath(project, "Sources/Generations", root); path.failed()) return path;
    if (auto path = projectMedia::resolvePath(project, "Sources/Generations/Requests/" + id + ".json", request); path.failed())
        return path;
    if (request != receipt.path || !request.existsAsFile())
        return bad("The sample request receipt belongs to another project.");
    if (bytes.getSize() == 0 || bytes.getSize() > size_t(maximumResponse))
        return bad("The returned audio is empty or larger than the supported take size.");
    const auto key = receipt.redactionKey;
    const auto acceptedBrief = receipt.record["brief"];
    const auto approved = JSON::toString(acceptedBrief, true);
    if (JSON::toString(encode(brief), true) != approved &&
        JSON::toString(encode(cleanBrief(brief, key)), true) != approved)
        return bad("The delivered sample does not match the approved brief.");
    if (remoteId.isNotEmpty())
        if (auto status = rememberProviderJob(receipt, remoteId); status.failed()) return status;
    auto meta = obj();
    set(meta, "provider", stableProvider);
    set(meta, "model", name);
    set(meta, "brief", acceptedBrief);
    set(meta, "requestId", id);
    const auto job = text(receipt.record, "remoteJobId");
    if (job.isNotEmpty()) set(meta, "remoteJobId", job);
    set(meta, "outputCount", 1);
    set(meta, "rejected", false);
    set(meta, "created", Time::getCurrentTime().toISO8601(true));
    return receiveBlocks(project, root, meta, {{ {}, safeLine(mime, key, 48), &bytes }},
                         output, &receipt.record, key);
}

Result recoverProviderTake(const File& project, Receipt& receipt, Take& output, bool& found)
{
    found = false;
    const auto requestId = text(receipt.record, "id");
    const auto remoteId = text(receipt.record, "remoteJobId");
    const auto recordedTake = text(receipt.record, "takeId");
    File root;
    if (auto path = projectMedia::resolvePath(project, "Sources/Generations", root); path.failed()) return path;
    File matching;
    var metadata;
    const bool completed = text(receipt.record, "status") == "completed";
    const auto read = [&](const File& directory) -> Result {
        File file;
        if (auto path = projectMedia::resolvePath(project,
            "Sources/Generations/" + directory.getFileName() + "/take.json", file); path.failed()) return path;
        if (!file.existsAsFile() || file.getSize() > 512 * 1024) return Result::ok();
        auto candidate = JSON::parse(file);
        if (text(candidate, "requestId") != requestId || text(candidate, "provider") != stableProvider)
            return Result::ok();
        if (matching != File{} && matching != directory)
            return bad("Multiple local takes match this request. Review them in the take library.");
        matching = directory;
        metadata = std::move(candidate);
        return Result::ok();
    };
    if (recordedTake.isNotEmpty())
    {
        if (!projectMedia::portablePath(recordedTake) || recordedTake.containsChar('/'))
            return bad("The saved take path is invalid.");
        if (auto result = read(root.getChildFile(recordedTake)); result.failed()) return result;
        if (matching == File{}) return bad("The already saved take is missing. Restore its project media to reopen it.");
    }
    else
    {
        const auto expected = root.getChildFile("stable-" + requestId);
        if (expected.exists())
        {
            if (auto result = read(expected); result.failed()) return result;
            if (matching == File{}) return bad("The expected take folder belongs to incomplete or changed media.");
        }
        else
            for (const auto& directory : root.findChildFiles(File::findDirectories, false))
            {
                const auto name = directory.getFileName();
                if (name.startsWithChar('.') || name.length() != 32 || !name.containsOnly("0123456789abcdef")) continue;
                if (auto result = read(directory); result.failed()) return result;
            }
    }
    if (matching == File{})
    {
        if (completed) return bad("The completed take is missing. Restore its project media to reopen it.");
        if (auto* sources = receipt.record.getProperty("recoverableSources", {}).getArray())
            for (const auto& item : *sources)
            {
                File retained;
                if (projectMedia::resolvePath(project, text(item, "sourceFile"), retained).wasOk() && retained.existsAsFile())
                    return bad("Audio is already retained for this request. Review its saved source in the request history.");
            }
        return Result::ok();
    }
    if (!knownTakeModel(metadata) || text(metadata, "remoteJobId") != remoteId ||
        text(metadata, "model") != text(receipt.record, "model") ||
        JSON::toString(metadata["brief"], true, 17) != JSON::toString(receipt.record["brief"], true, 17))
        return bad("The already saved take does not match this Stable Audio job.");
    const auto audio = text(metadata, "audio");
    File source;
    auto delivery = metadata["audioDelivery"].clone();
    const auto hash = text(delivery, "sha256");
    if ((audio != "source.wav" && audio != "source.mp3") ||
        projectMedia::resolvePath(project, "Sources/Generations/" + matching.getFileName() + "/" + audio, source).failed() ||
        !source.existsAsFile() || int64(delivery["bytes"]) != source.getSize() ||
        hash.length() != 64 || hash != SHA256(source).toHexString() || !loadTake(matching, output))
        return bad("The already saved take is missing, changed, or unreadable. Restore its original audio to reopen it.");
    set(delivery, "takeId", matching.getFileName());
    set(delivery, "outputOrdinal", 1);
    set(receipt.record, "takeIds", Array<var>{matching.getFileName()});
    set(receipt.record, "audioDeliveries", Array<var>{delivery});
    found = true;
    return Result::ok();
}

bool isTakeRejectionPath(const String& relative)
{
    return relative.startsWith("Sources/Generations/") && relative.endsWith("/" + String(takeRejectionFilename)) &&
           StringArray::fromTokens(relative, "/", "").size() == 4 && projectMedia::portablePath(relative);
}

var encodeTakeRejection(const String& takeId, bool rejected)
{
    auto mark = obj();
    set(mark, "format", "Undercut take rejection");
    set(mark, "version", 1);
    set(mark, "takeId", takeId);
    set(mark, "rejected", rejected);
    return mark;
}

Result readTakeRejection(const File& project, const File& file, bool& rejected)
{
    const auto relative = file.getRelativePathFrom(project).replaceCharacter('\\', '/');
    if (!isTakeRejectionPath(relative)) return bad("Select a take in this project's generation library.");
    File safe;
    if (auto result = projectMedia::resolvePath(project, relative, safe); result.failed()) return result;
    if (!safe.exists()) return Result::ok();
    if (!safe.existsAsFile() || safe.getSize() <= 0 || safe.getSize() > 4096)
        return bad("Could not read the take's rejection mark.");
    const auto value = JSON::parse(safe);
    if (text(value, "format") != "Undercut take rejection" || !value["version"].isInt() ||
        int(value["version"]) != 1 || text(value, "takeId") != safe.getParentDirectory().getFileName() ||
        !value["rejected"].isBool())
        return bad("Could not read the take's rejection mark.");
    rejected = bool(value["rejected"]);
    return Result::ok();
}

namespace
{
Result currentTakeRecord(const File& project, const Take& take, var& value)
{
    if (take.directory.getParentDirectory() != libraryRoot(project))
        return bad("Select a take in this project's generation library.");
    const auto prefix = "Sources/Generations/" + take.directory.getFileName() + "/";
    File record, source;
    if (auto result = projectMedia::resolvePath(project, prefix + "take.json", record); result.failed()) return result;
    if (!record.existsAsFile() || record.getSize() <= 0)
        return bad("The selected take changed. Reopen the library.");
    value = JSON::parse(record);
    const auto audio = text(value, "audio");
    if (!knownTakeModel(value) || text(value, "requestId") != take.requestId ||
        (audio != "source.wav" && audio != "source.mp3"))
        return bad("The selected take changed. Reopen the library.");
    if (auto result = projectMedia::resolvePath(project, prefix + audio, source); result.failed()) return result;
    if (source != take.audio || !source.existsAsFile())
        return bad("The selected take's audio is unavailable.");
    return Result::ok();
}
}

Result setRejected(const File& project, Take& take, bool rejected)
{
    var record;
    if (auto result = currentTakeRecord(project, take, record); result.failed()) return result;
    const auto path = take.directory.getChildFile(takeRejectionFilename);
    bool current = bool(record.getProperty("rejected", false));
    if (auto result = readTakeRejection(project, path, current); result.failed()) return result;
    if (current != rejected)
        if (auto result = atomicJson(path, encodeTakeRejection(take.directory.getFileName(), rejected)); result.failed())
            return result;
    take.rejected = rejected;
    return Result::ok();
}

bool isTakeShortlistPath(const String& relative)
{
    constexpr auto root = "Sources/Generations/";
    if (!relative.startsWith(root) || !relative.endsWith("/" + String(takeShortlistFilename)))
        return false;
    const auto parts = StringArray::fromTokens(relative, "/", "");
    return parts.size() == 4 && parts[2].isNotEmpty() && projectMedia::portablePath(relative);
}

Result readTakeShortlist(const File& project, const File& file, bool& shortlisted)
{
    const auto relative = file.getRelativePathFrom(project).replaceCharacter('\\', '/');
    if (!isTakeShortlistPath(relative))
        return bad("Select a take in this project's generation library.");
    File safe;
    if (auto result = projectMedia::resolvePath(project, relative, safe); result.failed()) return result;
    if (!safe.exists())
    {
        shortlisted = false;
        return Result::ok();
    }
    if (!safe.existsAsFile() || safe.getSize() <= 0 || safe.getSize() > 4096)
        return bad("Could not read the take's shortlist mark.");
    const auto value = JSON::parse(safe);
    if (text(value, "format") != "Undercut take shortlist" || !value["version"].isInt() ||
        int(value["version"]) != 1 || text(value, "takeId") != safe.getParentDirectory().getFileName() ||
        !value["shortlisted"].isBool())
        return bad("Could not read the take's shortlist mark.");
    shortlisted = bool(value["shortlisted"]);
    return Result::ok();
}

Result setShortlisted(const File& project, Take& take, bool shortlisted)
{
    var record;
    if (auto result = currentTakeRecord(project, take, record); result.failed()) return result;
    const auto path = take.directory.getChildFile(takeShortlistFilename);
    bool current = false;
    if (auto result = readTakeShortlist(project, path, current); result.failed()) return result;
    if (current != shortlisted)
    {
        auto mark = obj();
        set(mark, "format", "Undercut take shortlist");
        set(mark, "version", 1);
        set(mark, "takeId", take.directory.getFileName());
        set(mark, "shortlisted", shortlisted);
        if (auto result = atomicJson(path, mark); result.failed()) return result;
    }
    take.shortlisted = shortlisted;
    return Result::ok();
}

std::vector<Take> library(const File &project)
{
    std::vector<Take> result;
    for (auto &f : libraryRoot(project).findChildFiles(File::findDirectories, false))
    {
        if (f.getFileName().startsWithChar('.') || f.getFileName() == "Requests" || f.getFileName() == "Drafts")
            continue;
        Take t;
        if (loadTake(f, t))
        {
            readTakeShortlist(project, f.getChildFile(takeShortlistFilename), t.shortlisted);
            result.push_back(std::move(t));
        }
    }
    std::sort(result.begin(), result.end(), [](const Take &a, const Take &b) {
        if (a.created != b.created)
            return a.created > b.created;
        if (a.requestId != b.requestId)
            return a.requestId > b.requestId;
        return a.outputOrdinal > b.outputOrdinal;
    });
    return result;
}

namespace
{
var matchingCueReceipt(const File& project, const String& trackId, const Clip&, File&, bool allowManualTrim = true);
}

std::vector<LibraryEntry> indexLibrary(const Session& session, const std::vector<Take>& takes)
{
    std::vector<LibraryEntry> index(takes.size());
    std::map<String, size_t> sources;
    auto tag = [](LibraryEntry& entry, const String& id, const String& name, CueKind kind) {
        if (id.isEmpty() || name.trim().isEmpty()) return;
        entry.text += "\n" + name;
        const auto found = std::find_if(entry.cues.begin(), entry.cues.end(), [&](const auto& cue) { return cue.id == id; });
        if (found == entry.cues.end()) entry.cues.push_back({id, name, kind});
        else if (kind > found->kind) *found = {id, name, kind};
    };
    for (size_t i = 0; i < takes.size(); ++i)
    {
        const auto& take = takes[i];
        const auto& brief = take.brief;
        auto& entry = index[i];
        entry.text = brief.title + "\n" + brief.direction + "\n" + brief.lyrics + "\n" + brief.key +
                     "\n" + brief.scoreGuide + "\n" + brief.rhythmGuide.text + "\n" + brief.harmonyGuide.text;
        if (brief.alternate) entry.text += "\n" + brief.alternate->title;
        if (brief.section) tag(entry, brief.section->id, brief.section->name, CueKind::section);
        for (const auto& cue : brief.arrangement)
        {
            tag(entry, cue.sectionId, cue.name, CueKind::timed);
            entry.text += "\n" + cue.direction;
        }
        if (take.audio.isAChildOf(session.folder))
            sources.emplace(take.audio.getRelativePathFrom(session.folder).replaceCharacter('\\', '/'), i);
    }
    auto indexFit = [&](const String& relative) {
        File file;
        if (projectMedia::resolvePath(session.folder, relative, file).failed() || !file.existsAsFile()) return;
        const auto document = JSON::parse(file);
        const auto source = sources.find(text(document, "source"));
        const auto version = int(document["version"]);
        if (text(document, "format") != "Undercut section cue fit" || (version < 1 || version > 3) ||
            source == sources.end()) return;
        if (const auto* ranges = document["cueRanges"].getArray())
            for (const auto& cue : *ranges)
                tag(index[source->second], text(cue, "sectionId"), text(cue, "name"), CueKind::fitted);
    };
    if (!sources.empty())
    {
        File fits;
        if (projectMedia::resolvePath(session.folder, "Sources/Generations/Cue Fits", fits).wasOk())
            for (const auto& placed : fits.findChildFiles(File::findDirectories, false))
            {
                indexFit(cueWarpOriginalPath(placed.getFileName()));
                indexFit(cueWarpSinglePath(placed.getFileName()));
            }
        for (const auto& track : session.tracks)
            if (track.type == "audio")
                for (const auto& clip : track.clips)
                    if (clip.elastic.enabled && sources.count(clip.file))
                    {
                        File receipt;
                        if (matchingCueReceipt(session.folder, track.id, clip, receipt).isObject())
                            indexFit(receipt.getRelativePathFrom(session.folder).replaceCharacter('\\', '/'));
                    }
    }
    for (auto& entry : index) entry.text = entry.text.toLowerCase();
    return index;
}

LibraryRows filterLibrary(const Session& session, const std::vector<Take>& takes, const std::vector<LibraryEntry>& index,
                          const LibraryFilter& filter, const File& selected)
{
    LibraryRows rows;
    if (takes.size() != index.size()) return rows;
    auto words = StringArray::fromTokens(filter.query.toLowerCase(), " \t\r\n", "");
    words.removeEmptyStrings();
    std::map<String, String> names;
    if (!words.isEmpty())
        for (const auto& section : session.sections) names.emplace(section.id, section.name.toLowerCase());
    for (size_t i = 0; i < takes.size(); ++i)
    {
        const auto& take = takes[i];
        const auto& entry = index[i];
        if ((filter.status == LibraryStatus::available && take.rejected) ||
            (filter.status == LibraryStatus::rejected && !take.rejected) ||
            (filter.status == LibraryStatus::shortlisted && !take.shortlisted)) continue;
        if (filter.section == LibrarySection::unassigned && !entry.cues.empty()) continue;
        if (filter.section == LibrarySection::named &&
            std::none_of(entry.cues.begin(), entry.cues.end(), [&](const auto& cue) { return cue.id == filter.sectionId; })) continue;
        if (!std::all_of(words.begin(), words.end(), [&](const String& word) {
            if (entry.text.contains(word)) return true;
            return std::any_of(entry.cues.begin(), entry.cues.end(), [&](const auto& cue) {
                const auto name = names.find(cue.id);
                return name != names.end() && name->second.contains(word);
            });
        })) continue;
        if (selected != File{} && take.directory == selected) rows.selected = int(rows.indices.size());
        rows.indices.push_back(i);
    }
    return rows;
}

String sectionAtPlayhead(const Session& session, double beat)
{
    if (session.sections.empty() || !std::isfinite(beat) || beat < session.sections.front().beat ||
        beat >= ConductorMap(session).barStart(session.bars)) return {};
    const auto after = std::upper_bound(session.sections.begin(), session.sections.end(), beat,
                                        [](double at, const auto& section) { return at < section.beat; });
    return std::prev(after)->id;
}

Result attachAsTake(Session &s, const Take &take, int trackIndex, int clipIndex, String &laneId, bool &added)
{
    added = false;
    laneId.clear();
    if (!isPositiveAndBelow(trackIndex, int(s.tracks.size())) || s.tracks[size_t(trackIndex)].type != "audio" ||
        !isPositiveAndBelow(clipIndex, int(s.tracks[size_t(trackIndex)].clips.size())))
        return bad("Select an audio clip in the arrangement before adding a take.");
    if (take.directory.getParentDirectory() != libraryRoot(s.folder) ||
        take.audio.getParentDirectory() != take.directory || !take.audio.existsAsFile())
        return bad("Select a saved take from this project's generation library.");
    auto &clip = s.tracks[size_t(trackIndex)].clips[size_t(clipIndex)];
    const auto file = take.audio.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    // The generated file stays with its original brief, request, and rejection label.
    for (const auto &existing : clip.takes)
        if (existing.file == file && existing.start == clip.offset && existing.offset == 0.)
        {
            laneId = existing.id;
            return Result::ok();
        }
    if (clip.takes.empty() && clip.file == file && clip.offset == 0.)
        return Result::ok(); // The original lane already starts here.
    const auto duration = decodedDuration(take.audio);
    if (!(duration > 0.))
        return bad("Could not decode the saved take.");
    auto name = take.brief.title;
    if (take.outputCount > 1)
        name += " / " + String(take.outputOrdinal);
    auto result = comp::addTake(clip, name, file, 0., 0., duration, ConductorMap(s), &laneId);
    added = result.wasOk();
    return result;
}
Result place(Session &s, const Take &t, double beat, int replaceTrack, int replaceClip, int &resultTrack,
             double maximumLengthBeats, int appendTrack)
{
    if (!t.audio.isAChildOf(libraryRoot(s.folder)) || !t.audio.existsAsFile() || !std::isfinite(t.duration) ||
        t.duration <= 0)
        return bad("Select a take from this project's library.");
    ExcerptSource source;
    if (auto inspected = inspectExcerptSource(s.folder, t, source); inspected.failed()) return inspected;
    if (std::abs(t.duration * source.sampleRate - double(source.frames)) >= .5)
        return bad("The saved source duration changed. Restore the collected audio before placing it.");
    const ConductorMap map(s);
    const auto duration = double(source.frames) / source.sampleRate;
    auto available=[&](double at){return map.beatAfterSeconds(at,duration)-at;};
    Clip clip;
    clip.name = t.brief.title;
    if (t.outputCount > 1) clip.name += " / " + String(t.outputOrdinal);
    clip.file = t.audio.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    if(!std::isfinite(beat)||!std::isfinite(maximumLengthBeats))return bad("Choose a finite placement position.");
    clip.beat = jmax(0., beat);
    clip.length=available(clip.beat);
    if(maximumLengthBeats>0)clip.length=jmin(maximumLengthBeats,clip.length);
    if (replaceTrack >= 0)
    {
        if (!isPositiveAndBelow(replaceTrack, (int)s.tracks.size()))
            return bad("Select an audio clip in the arrangement.");
        auto &track = s.tracks[(size_t)replaceTrack];
        if (track.type != "audio" || track.freeze || !isPositiveAndBelow(replaceClip, (int)track.clips.size()))
            return bad("Select an editable audio clip in the arrangement.");
        auto &old = track.clips[(size_t)replaceClip];
        if (old.elastic.enabled || old.partFit)
            return bad("Use the fitted clip review or add this performance as a take lane to keep the existing warp.");
        if (!old.takes.empty() || !old.compRanges.empty())
            return bad("Add this performance as a take lane to keep the existing comp.");
        clip.id = old.id;
        clip.name = old.name.isEmpty() ? clip.name : old.name;
        clip.beat = old.beat;
        clip.length = jmin(old.length, available(old.beat));
        clip.timeLocked = old.timeLocked;
        clip.clipGroupId = old.clipGroupId;
        clip.crossfadeMs = old.crossfadeMs;
        clip.elastic.pitchSemitones = old.elastic.pitchSemitones;
        if(clip.beat+clip.length>map.barStart(maxProjectBars))return bad("The generated performance exceeds the project length limit.");
        if (auto result = clipGain::transferForSourceReplacement(old, clip, map); result.failed()) return result;
        old = clip;
        resultTrack = replaceTrack;
    }
    else if (appendTrack >= 0)
    {
        if (!isPositiveAndBelow(appendTrack, int(s.tracks.size())) || s.tracks[size_t(appendTrack)].type != "audio" ||
            s.tracks[size_t(appendTrack)].freeze)
            return bad("Select an editable audio track first.");
        const auto end = clip.beat + clip.length;
        if (end > map.barStart(maxProjectBars)) return bad("The generated performance exceeds the project length limit.");
        auto& track = s.tracks[size_t(appendTrack)];
        const auto overlaps = [&](const Clip& old) { return old.beat < end && clip.beat < old.beat + old.length; };
        if (std::any_of(track.clips.begin(), track.clips.end(), overlaps))
            return bad("The take would overlap a clip. Move the playhead, add a new track, or use Add as take.");
        track.clips.push_back(clip);
        resultTrack = appendTrack;
    }
    else
    {
        if(clip.beat+clip.length>map.barStart(maxProjectBars))return bad("The generated performance exceeds the project length limit.");
        resultTrack = (int)s.tracks.size();
        auto track = makeTrack("audio", clip.name, resultTrack);
        track.clips.push_back(clip);
        s.tracks.push_back(std::move(track));
    }
    s.bars = jmax(s.bars, map.barsForEnd(clip.beat+clip.length));
    return Result::ok();
}
Result fitToSection(Session& s,const Take& take,Range<double> span,int& resultTrack)
{
    const ConductorMap clock(s);
    if(!std::isfinite(span.getStart()) || !std::isfinite(span.getEnd()) || span.getStart()<0 || span.isEmpty() ||
       span.getEnd()>clock.barStart(maxProjectBars))return bad("Choose a nonempty musical section.");
    const int priorBars=s.bars;
    int index=-1;
    if(auto r=place(s,take,span.getStart(),-1,-1,index);r.failed())return r;
    auto& c=s.tracks[size_t(index)].clips.front();
    if(auto r=elastic::fitBeats(c,span.getLength(),clock);r.failed())
    {
        s.tracks.pop_back();s.bars=priorBars;return r;
    }
    s.bars=jmax(priorBars,clock.barsForEnd(span.getEnd()));
    resultTrack=index;
    return Result::ok();
}

Result inspectExcerptSource(const File& project, const Take& take, ExcerptSource& result)
{
    const auto root = libraryRoot(project);
    const auto& file = take.audio;
    if (take.directory.getParentDirectory() != root || file.getParentDirectory() != take.directory ||
        !file.existsAsFile() || root.getParentDirectory().isSymbolicLink() || root.isSymbolicLink() ||
        take.directory.isSymbolicLink() || file.isSymbolicLink())
        return bad("Select a collected take from this project's generation library.");
    ExcerptSource info;
    info.bytes = file.getSize();
    info.modified = file.getLastModificationTime();
    info.fileId = file.getFileIdentifier();
    if (!decodeSourceInfo(file, info) || !(info.sampleRate >= 4000. && info.sampleRate <= 768000.) ||
        info.channels > 2)
        return bad("An excerpt needs a readable mono or stereo take.");
    if (file.getSize() != info.bytes || file.getLastModificationTime() != info.modified ||
        file.getFileIdentifier() != info.fileId)
        return bad("The take changed while it was being read. Open the excerpt again.");
    result = info;
    return Result::ok();
}

Range<int64> cueSourceFrames(const ArrangementCue& cue, const ExcerptSource& source)
{
    if (!(source.sampleRate >= 4000. && source.sampleRate <= 768000.) || source.frames <= 0 ||
        cue.startMs < 0 || cue.endMs <= cue.startMs || cue.endMs > maxArrangementMs)
        return {};
    const auto at = [&](int ms) { return std::min(source.frames, int64(std::llround(ms * source.sampleRate / 1000.))); };
    return {at(cue.startMs), at(cue.endMs)};
}

namespace
{
Result fingerprintTake(const File& file, const ExcerptSource& verified, String& hash)
{
    FileInputStream stream(file);
    if (!stream.openedOk() || stream.getTotalLength() != verified.bytes)
        return bad("The original take could not be read.");
    auto digest = SHA256(stream, verified.bytes).toHexString();
    if (stream.getPosition() != verified.bytes || file.getSize() != verified.bytes ||
        file.getLastModificationTime() != verified.modified || file.getFileIdentifier() != verified.fileId)
        return bad("The original audio changed while it was being read.");
    hash = std::move(digest);
    return Result::ok();
}
} // namespace

namespace { Result cueChoiceRecordHash(const Session&, const File&, String&); }

Result draftSectionAlternate(const Session& s, const Take& take, const String& sectionId, Brief& out)
{
    if (!lyriaSource(take.brief))
        return bad("Drafting a section alternate requires a Lyria take.");
    const auto cue = std::find_if(take.brief.arrangement.begin(), take.brief.arrangement.end(),
                                  [&](const auto& item){ return item.sectionId == sectionId; });
    const bool single = take.brief.section && take.brief.section->id == sectionId;
    if (!single && cue == take.brief.arrangement.end())
        return bad("Choose a section captured in the parent take's brief.");
    Brief brief;
    if (auto matched = matchNamedSection(s, sectionId, brief); matched.failed()) return matched;
    if (brief.section->seconds < 1. || brief.section->seconds > 300.)
        return bad("Choose a destination section between 1 and 300 seconds long.");

    ExcerptSource source;
    if (auto read = inspectExcerptSource(s.folder, take, source); read.failed()) return read;
    const auto frames = single ? Range<int64>{0, source.frames} : cueSourceFrames(*cue, source);
    if (frames.isEmpty()) return bad("The parent take ended before the selected cue.");
    auto title = safeLine(take.brief.title, {}, 120);
    if (title.isEmpty()) title = "Parent take";
    AlternateOrigin parent{take.directory.getFileName(), take.requestId, title, take.audio.getFileName(), {},
        source.bytes, source.frames, source.sampleRate, frames};
    File resolved;
    if (auto path = projectMedia::resolvePath(s.folder, alternateParentPath(parent) + parent.audioName, resolved);
        path.failed()) return path;
    if (resolved != take.audio) return bad("Select the original audio from the generation library.");
    if (auto fingerprint = fingerprintTake(resolved, source, parent.sha256); fingerprint.failed()) return fingerprint;
    if (!validAlternateOrigin(parent)) return bad("The parent take has an invalid or missing request identity.");

    brief.alternate = std::move(parent);
    brief.title = brief.section->name.substring(0, 67) + " - alternate";
    brief.instrumental = take.brief.instrumental;
    brief.outputFormat = take.brief.outputFormat;
    brief.key = take.brief.key;
    brief.images = take.brief.images;
    const auto context = (single ? take.brief.direction : cue->direction).trim();
    brief.direction = "Create one fresh, standalone musical section for the requested duration.";
    if (context.isNotEmpty()) brief.direction += "\n\n" + context;
    brief.direction = brief.direction.substring(0, maxBriefCharacters);
    out = std::move(brief);
    return Result::ok();
}

Result readAlternateParent(const File& project, const AlternateOrigin& parent, Take& take, TakeExcerpt& excerpt)
{
    if (!validAlternateOrigin(parent)) return bad("The saved parent cue is invalid.");
    File audio, metadata;
    const auto relative = alternateParentPath(parent);
    if (auto path = projectMedia::resolvePath(project, relative + parent.audioName, audio); path.failed()) return path;
    if (auto path = projectMedia::resolvePath(project, relative + "take.json", metadata); path.failed()) return path;
    Session storage;
    storage.folder = project;
    auto receiptMatches = [&] {
        if (parent.takeRecordSHA256.isEmpty()) return true;
        String hash;
        return cueChoiceRecordHash(storage, metadata, hash).wasOk() && hash == parent.takeRecordSHA256;
    };
    if (!receiptMatches()) return bad("The original parent take receipt has changed.");
    Take candidate;
    if (!metadata.existsAsFile() || !loadTake(metadata.getParentDirectory(), candidate) ||
        !lyriaSource(candidate.brief) || candidate.audio != audio || candidate.requestId != parent.requestId)
        return bad("The original parent take is unavailable in this project.");
    ExcerptSource source;
    if (auto read = inspectExcerptSource(project, candidate, source); read.failed()) return read;
    if (source.sampleRate != parent.sampleRate || source.frames != parent.sourceFrames || source.bytes != parent.bytes)
        return bad("The original parent audio has changed.");
    String hash;
    if (auto fingerprint = fingerprintTake(audio, source, hash); fingerprint.failed()) return fingerprint;
    if (hash != parent.sha256) return bad("The original parent audio has changed.");
    if (!receiptMatches()) return bad("The original parent take receipt changed while checking the source.");
    take = std::move(candidate);
    excerpt = {source, parent.frames};
    return Result::ok();
}

Result excerptDestination(const Session& s, const String& sectionId, Range<double>& span)
{
    const auto next = sectionId.isEmpty() ? timeline::bounds(s, true) : sectionMarkers::range(s, sectionId);
    if (next.isEmpty()) return bad("The destination section is no longer available. Choose another destination.");
    span = next;
    return Result::ok();
}

namespace
{
Result inspectExcerpt(const File& folder, const Take& take, const TakeExcerpt& excerpt, ExcerptSource& source)
{
    if (auto read = inspectExcerptSource(folder, take, source); read.failed()) return read;
    const auto& original = excerpt.source;
    if (source.fileId != original.fileId || source.bytes != original.bytes || source.modified != original.modified ||
        source.frames != original.frames || source.sampleRate != original.sampleRate || source.channels != original.channels)
        return bad("The source audio changed. Reopen the excerpt and confirm its boundaries.");
    const auto frames = excerpt.frames;
    if (frames.getStart() < 0 || frames.getEnd() > source.frames || frames.isEmpty())
        return bad("Choose a nonempty excerpt within the source audio.");
    return Result::ok();
}

void fitElapsedMarkers(std::vector<ElasticMarker>& markers, double start, double end)
{
    const double originalDuration = markers.back().sourceSeconds;
    for (auto& marker : markers)
        marker.sourceSeconds = start + (end - start) * (marker.sourceSeconds / originalDuration);
    markers.back().sourceSeconds = end;
}

Result buildTakeFitMarkers(const ConductorMap& clock, Range<double> span, const TakeExcerpt& excerpt,
                           std::vector<ElasticMarker>& markers)
{
    const auto rate = excerpt.source.sampleRate;
    const auto frames = excerpt.frames;
    if (excerpt.fitAnchors.size() > maxTakeFitAnchors)
        return bad("An instrument part can have up to " + String(int(maxTakeFitAnchors)) + " fit anchors.");
    if (!(rate >= 4000. && rate <= 768000.) || frames.isEmpty() || frames.getStart() < 0 ||
        frames.getEnd() > excerpt.source.frames || !std::isfinite(span.getStart()) ||
        !std::isfinite(span.getEnd()) || span.getStart() < 0. || span.isEmpty() ||
        span.getEnd() > clock.barStart(maxProjectBars))
        return bad("Choose a valid source excerpt and destination before mapping fit anchors.");

    auto from = TakeFitAnchor{frames.getStart(), span.getStart()};
    const auto finish = TakeFitAnchor{frames.getEnd(), span.getEnd()};
    const auto outputFrame = [&](double beat) {
        return std::llround(clock.secondsBetween(span.getStart(), beat) * rate);
    };
    markers.clear();
    for (size_t i = 0; i <= excerpt.fitAnchors.size(); ++i)
    {
        const auto to = i < excerpt.fitAnchors.size() ? excerpt.fitAnchors[i] : finish;
        if (!std::isfinite(to.projectBeat) || to.projectBeat <= from.projectBeat || to.sourceFrame <= from.sourceFrame ||
            (i < excerpt.fitAnchors.size() && (to.projectBeat >= finish.projectBeat || to.sourceFrame >= finish.sourceFrame)))
            return bad("Fit anchors must increase in both source and project time, inside the reviewed range.");
        if (outputFrame(to.projectBeat) <= outputFrame(from.projectBeat))
            return bad("Fit anchors need at least one destination sample between them.");
        const auto duration = clock.secondsBetween(from.projectBeat, to.projectBeat);
        const auto frameSpan = double(to.sourceFrame - from.sourceFrame);
        for (double beat = from.projectBeat; beat < to.projectBeat;)
        {
            if (markers.size() >= elastic::maxMarkers - 1)
                return bad("This fit spans more tempo events and anchors than a warp map can hold.");
            const auto next = std::min(to.projectBeat, clock.nextTempoBeat(beat));
            const auto tempoRatio = clock.isRampingAt(beat) ? clock.tempoBefore(next) / clock.tempoAt(beat) : 1.;
            // Keep one elapsed-time stretch per reviewed interval, even when project BPM changes inside it.
            const auto fraction = clock.secondsBetween(from.projectBeat, beat) / duration;
            const auto seconds = (double(from.sourceFrame) + frameSpan * fraction) / rate;
            if (!markers.empty() && seconds <= markers.back().sourceSeconds)
                return bad("A fit anchor is too close to a tempo change for the source sample rate.");
            markers.push_back({beat - span.getStart(), seconds, tempoRatio});
            beat = next;
        }
        from = to;
    }
    const auto endSeconds = double(finish.sourceFrame) / rate;
    if (endSeconds <= markers.back().sourceSeconds)
        return bad("The last fit anchor is too close to the source endpoint.");
    markers.push_back({span.getLength(), endSeconds});
    return Result::ok();
}

Result cueDestinations(const Session& session, const Take& take, std::vector<CueWarpSection>& sections)
{
    if (auto r = validateArrangement(take.brief); r.failed()) return r;
    const bool imported = take.brief.provider == GenerationProvider::localAudio;
    if (!imported && take.brief.arrangement.size() < 2) return bad("This take needs at least two submitted named cues.");
    if (auto r = validateConductor(session); r.failed()) return r;
    if (auto r = sectionMarkers::validate(session); r.failed()) return r;
    const ConductorMap clock(session);
    const auto song = timeline::bounds(session, false, clock);
    std::vector<CueWarpSection> matches;
    if (imported)
    {
        for (size_t i = 0; i < session.sections.size(); ++i)
        {
            const auto& marker = session.sections[i];
            const auto next = i + 1 < session.sections.size() ? session.sections[i + 1].beat : song.getEnd();
            const auto start = std::max(song.getStart(), marker.beat);
            const auto end = std::min(song.getEnd(), next);
            if (start < end) matches.push_back({marker.id, marker.name, {start, end}});
        }
        if (matches.size() < 2) return bad("Name at least two sections inside Song In and Song Out.");
        if (matches.front().beats.getStart() != song.getStart())
            return bad("Add a section marker at or before Song In to map the start of the imported audio.");
        sections = std::move(matches);
        return Result::ok();
    }
    for (const auto& cue : take.brief.arrangement)
    {
        const auto marker = std::find_if(session.sections.begin(), session.sections.end(),
                                         [&](const auto& section) { return section.id == cue.sectionId; });
        const auto span = sectionMarkers::range(session, cue.sectionId).getIntersectionWith(song);
        if (marker == session.sections.end() || span.isEmpty())
            return bad("The submitted section '" + cue.name + "' is outside the current song range or has been removed.");
        if (!matches.empty() && span.getStart() != matches.back().beats.getEnd())
            return bad("The submitted sections must be consecutive and in the same order. Check the current song markers.");
        matches.push_back({marker->id, marker->name, span});
    }
    sections = std::move(matches);
    return Result::ok();
}

Result validateCueDestination(const Session& session, const CueWarpReview& review, int& existing)
{
    existing = -1;
    const auto& target = review.cueOutputId;
    if (review.cueTargetTrackId.isNotEmpty())
    {
        if (target.isNotEmpty()) return bad("Choose a single destination for the selected cue.");
        const auto found = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& track) {
            return track.id == review.cueTargetTrackId && track.type == "audio" && !track.freeze;
        });
        if (found == session.tracks.end())
            return bad("The cue destination audio track is unavailable or frozen. Choose another destination.");
        existing = int(found - session.tracks.begin());
    }
    else
    {
        if (target.isEmpty()) return Result::ok();
        if (std::none_of(session.tracks.begin(), session.tracks.end(), [&](const auto& track) {
                return track.id == target && track.type == "group";
            }))
            return bad("The cue output group is unavailable. Choose another destination.");
    }
    // Appending a clip adds no mixer dependencies. A new audio track contributes only its primary route.
    std::vector<int> order;
    return channelRenderOrder(session, order);
}

String cueConductor(const Session& session)
{
    return String(session.bpm, 17) + JSON::toString(conductorSettings(session), true, 17);
}

std::pair<int, int> cueClip(const Session& session, const String& trackId, const String& clipId)
{
    for (size_t t = 0; t < session.tracks.size(); ++t)
    {
        const auto& track = session.tracks[t];
        if (track.id != trackId || track.type != "audio" || track.freeze) continue;
        for (size_t c = 0; c < track.clips.size(); ++c)
            if (track.clips[c].id == clipId) return {int(t), int(c)};
    }
    return {-1, -1};
}

bool cueEditable(const Clip& clip, bool single = false)
{
    const auto& gain = clip.gain;
    const auto supported = [single](const ClipFade& fade) {
        return fade == ClipFade{} || (single && fade.timeline && fade.pairId.isEmpty());
    };
    return clip.elastic.enabled && !clip.timeLocked && clip.elastic.viewStart == 0. &&
           clip.takes.empty() && clip.compRanges.empty() && gain.viewStart == 0. && gain.sourceAnchor == -1. &&
           gain.nodes.empty() && gain.rideNodes.empty() && supported(gain.fadeIn) && supported(gain.fadeOut);
}

bool sameCuePosition(double a, double b)
{
    return std::abs(a - b) <= 16. * std::numeric_limits<double>::epsilon() * std::max({1., std::abs(a), std::abs(b)});
}

bool sameMovedCueTempo(const Session& session, const Clip& clip, const var& receipt)
{
    const auto first = double(receipt["cueRanges"][0]["startBeat"]);
    if (sameCuePosition(first, clip.beat)) return true;
    Session authored;
    authored.bpm = double(receipt["initialBpm"]);
    if (readConductorSettings(receipt["conductor"], authored).failed() ||
        validateConductor(authored).failed()) return false;
    std::vector<double> positions{0., clip.length};
    const auto addBreaks = [&](const Session& song, double start) {
        for (const auto& event : song.tempos)
        {
            const auto at = event.beat - start;
            if (at > 0. && at < clip.length) positions.push_back(at);
        }
    };
    addBreaks(authored, first);
    addBreaks(session, clip.beat);
    std::sort(positions.begin(), positions.end());
    positions.erase(std::unique(positions.begin(), positions.end(), sameCuePosition), positions.end());
    const ConductorMap original(authored), current(session);
    const auto sameElapsed = [&](double offset) {
        return std::abs(original.secondsBetween(first, first + offset) -
                        current.secondsBetween(clip.beat, clip.beat + offset)) < 1.e-8;
    };
    // Include an interior point in each segment so ramps with the same end time cannot masquerade as a move.
    for (size_t i = 1; i < positions.size(); ++i)
        if (!sameElapsed(positions[i]) || !sameElapsed((positions[i - 1] + positions[i]) * .5)) return false;
    return true;
}

String cueWarpTimingStem(const Clip& clip)
{
    // Keep the revision stem used by older projects. A trim variant shares its timing stem.
    auto timing = obj();
    set(timing, "source", clip.file);
    set(timing, "beat", clip.beat);
    set(timing, "length", clip.length);
    set(timing, "warp", elastic::encode(clip));
    const auto identity = JSON::toString(timing, true);
    const auto digest = SHA256(identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
    return "Revision-" + digest;
}

String trimVariant(float decibels)
{
    if (decibels == 0.f) return {};
    uint32 encoded = 0;
    static_assert(sizeof(encoded) == sizeof(decibels));
    std::memcpy(&encoded, &decibels, sizeof(encoded));
    return "-Trim-" + String::toHexString(encoded).paddedLeft('0', 8);
}

bool validEdgeFades(CueEdgeFades fades)
{
    const auto allowed = [](int ms) {
        return std::find(cueFadeChoicesMs.begin(), cueFadeChoicesMs.end(), ms) != cueFadeChoicesMs.end();
    };
    return allowed(fades.inMs) && allowed(fades.outMs);
}

bool readSingleCueFades(const var& value, CueEdgeFades& result)
{
    if (value.isVoid()) { result = {}; return true; }
    if (!value.isArray() || value.size() != 2 || !value[0].isInt() || !value[1].isInt()) return false;
    result = {int(value[0]), int(value[1])};
    return validEdgeFades(result);
}

Result applyCueFades(Clip&, const ConductorMap&, CueEdgeFades);

bool sameCueFade(const ClipFade& a, const ClipFade& b)
{
    return sameCuePosition(a.start, b.start) && sameCuePosition(a.end, b.end) &&
           a.law == b.law && a.timeline == b.timeline && a.pairId == b.pairId;
}

var matchingSingleCueReceipt(const File& root, const String& trackId, const Clip& clip, File& output)
{
    const auto base = cueWarpSinglePath(clip.id);
    const auto exact = cueWarpSingleRevisionPath(clip);
    const auto expectedWarp = JSON::toString(elastic::encode(clip), true);
    const auto read = [&](const String& path, bool allowMove) -> var
    {
        File file;
        if (projectMedia::resolvePath(root, path, file).failed() || !file.existsAsFile() ||
            file.getSize() <= 0 || file.getSize() > 1024 * 1024) return {};
        auto record = JSON::parse(file);
        const auto rows = record["cueRanges"];
        if (!rows.isArray() || rows.size() != 1) return {};
        const auto hash = text(record, "sourceSHA256");
        const auto first = double(rows[0]["startBeat"]), last = double(rows[0]["endBeat"]);
        float trim = 0.f;
        CueEdgeFades fades;
        if (text(record, "format") != "Undercut section cue fit" ||
            int(record["version"]) != (path == base ? 1 : 3) || text(record, "clipId") != clip.id ||
            (trackId.isNotEmpty() && text(record, "trackId") != trackId) || text(record, "source") != clip.file ||
            text(rows[0], "sectionId").isEmpty() ||
            !std::isfinite(first) || !std::isfinite(last) || first < 0. || last <= first ||
            (allowMove ? !sameCuePosition(last - first, clip.length)
                       : !sameCuePosition(first, clip.beat) || !sameCuePosition(last, clip.beat + clip.length)) ||
            !readCueTrim(record.getProperty("clipTrimDb", 0.), trim) || trim != clip.gain.trimDb ||
            !readSingleCueFades(record["edgeFadesMs"], fades) ||
            hash.length() != 64 || !hash.containsOnly("0123456789abcdef"))
            return {};
        auto stored = clip;
        stored.beat = first;
        if (elastic::decode(record["warp"], stored).failed() || !stored.elastic.enabled ||
            stored.elastic.markers.size() < 2 ||
            JSON::toString(elastic::encode(stored), true) != expectedWarp ||
            !sameCuePosition(stored.elastic.markers.front().sourceSeconds, clip.offset))
            return {};
        const auto rate = double(record["sampleRate"]);
        const auto firstFrame = int64(rows[0]["firstFrame"]), endFrame = int64(rows[0]["endFrame"]);
        if (!std::isfinite(rate) || rate <= 0. || firstFrame < 0 || endFrame <= firstFrame ||
            endFrame > int64(record["sourceFrames"]) ||
            !sameCuePosition(firstFrame / rate, stored.elastic.markers.front().sourceSeconds) ||
            !sameCuePosition(endFrame / rate, stored.elastic.markers.back().sourceSeconds))
            return {};
        if (record["clipGain"].isObject())
        {
            if (clipGain::decode(record["clipGain"], stored).failed() ||
                !sameCueFade(stored.gain.fadeIn, clip.gain.fadeIn) || !sameCueFade(stored.gain.fadeOut, clip.gain.fadeOut))
                return {};
            stored.gain.fadeIn = clip.gain.fadeIn;
            stored.gain.fadeOut = clip.gain.fadeOut;
            if (stored.gain != clip.gain) return {};
        }
        else
        {
            stored.gain = {};
            stored.gain.trimDb = trim;
            Session authored;
            authored.bpm = double(record["initialBpm"]);
            if (readConductorSettings(record["conductor"], authored).failed() ||
                applyCueFades(stored, ConductorMap(authored), fades).failed())
                return {};
            if (!sameCueFade(stored.gain.fadeIn, clip.gain.fadeIn) || !sameCueFade(stored.gain.fadeOut, clip.gain.fadeOut))
                return {};
        }
        output = file;
        return record;
    };
    for (const auto& path : {base, exact})
        if (auto record = read(path, false); record.isObject()) return record;
    // A section move changes an absolute-beat receipt name without changing its local clip state.
    if (auto record = read(base, true); record.isObject()) return record;
    const auto prefix = base.upToLastOccurrenceOf("/", true, false);
    File folder;
    if (projectMedia::resolvePath(root, prefix.dropLastCharacters(1), folder).failed()) return {};
    auto revisions = folder.findChildFiles(File::findFiles, false, "Cue-Revision-*.json");
    std::sort(revisions.begin(), revisions.end(), [](const File& a, const File& b) {
        return a.getFileName() < b.getFileName();
    });
    for (const auto& candidate : revisions)
        if (isSingleCueRevisionName(candidate.getFileName()))
            if (auto record = read(prefix + candidate.getFileName(), true); record.isObject()) return record;
    return {};
}

var matchingCueReceipt(const File& project, const String& trackId, const Clip& clip, File& output,
                       bool allowManualTrim)
{
    if (!projectMedia::portablePath(clip.id) || clip.id.containsChar('/')) return {};
    File single;
    if (projectMedia::resolvePath(project, cueWarpSinglePath(clip.id), single).wasOk() && single.existsAsFile())
        return matchingSingleCueReceipt(project, trackId, clip, output);
    const auto encoded = JSON::toString(elastic::encode(clip), true);
    const auto original = cueWarpOriginalPath(clip.id);
    const auto parent = original.upToLastOccurrenceOf("/", true, false);
    const auto stem = cueWarpTimingStem(clip);
    const auto exact = parent + stem + trimVariant(clip.gain.trimDb) + ".json";
    auto read = [&](const String& path, bool exactTrim) -> var
    {
        File file;
        if (projectMedia::resolvePath(project, path, file).failed() || !file.existsAsFile()) return {};
        const auto record = JSON::parse(file);
        const auto* ranges = record["cueRanges"].getArray();
        const auto hash = record["sourceSHA256"].toString();
        float savedTrim = 0.f;
        if (record["format"].toString() != "Undercut section cue fit" ||
            int(record["version"]) != (path == original ? 1 : 2) ||
            record["source"].toString() != clip.file || record["clipId"].toString() != clip.id ||
            (trackId.isNotEmpty() && record["trackId"].toString() != trackId) || !ranges || ranges->size() < 2 ||
            !readCueTrim(record.getProperty("clipTrimDb", 0.), savedTrim) ||
            (exactTrim && savedTrim != clip.gain.trimDb) ||
            (path != original && path != parent + stem + trimVariant(savedTrim) + ".json") ||
            !sameCuePosition(double(ranges->getFirst()["startBeat"]), clip.beat) ||
            !sameCuePosition(double(ranges->getLast()["endBeat"]), clip.beat + clip.length) || hash.length() != 64 ||
            !hash.containsOnly("0123456789abcdef")) return {};
        Clip saved = clip;
        if (elastic::decode(record["warp"], saved).failed() ||
            JSON::toString(elastic::encode(saved), true) != encoded ||
            !sameCuePosition(saved.elastic.markers.front().sourceSeconds, clip.offset)) return {};
        output = file;
        return record;
    };
    for (const auto& path : {original, exact})
        if (auto record = read(path, true); record.isObject()) return record;
    if (allowManualTrim)
    {
        // A manual Clip Gain edit can change trim without creating a cue review receipt.
        for (const auto& path : {original, parent + stem + ".json"})
            if (auto record = read(path, false); record.isObject()) return record;
        File destination;
        if (projectMedia::resolvePath(project, parent.dropLastCharacters(1), destination).wasOk())
        {
            auto variants = destination.findChildFiles(File::findFiles, false, stem + "-Trim-*.json");
            std::sort(variants.begin(), variants.end(), [](const File& a, const File& b) {
                return a.getFileName() < b.getFileName();
            });
            for (const auto& variant : variants)
                if (auto record = read(parent + variant.getFileName(), false); record.isObject()) return record;
        }
    }
    return {};
}
}

String cueWarpOriginalPath(const String& clipId)
{
    return "Sources/Generations/Cue Fits/" + clipId + "/Fit.json";
}

String cueWarpSinglePath(const String& clipId)
{
    return "Sources/Generations/Cue Fits/" + clipId + "/Cue.json";
}

String cueWarpSingleRevisionPath(const Clip& clip)
{
    auto state = obj();
    set(state, "timing", cueWarpTimingStem(clip));
    set(state, "gain", clipGain::encode(clip.gain));
    const auto json = JSON::toString(state, true);
    const auto digest = SHA256(json.toRawUTF8(), json.getNumBytesAsUTF8()).toHexString();
    return cueWarpSinglePath(clip.id).upToLastOccurrenceOf("/", true, false) + "Cue-Revision-" + digest + ".json";
}

bool isSingleCueRevisionName(const String& name)
{
    const String prefix("Cue-Revision-");
    if (!name.startsWith(prefix) || !name.endsWith(".json")) return false;
    const auto digest = name.substring(prefix.length()).dropLastCharacters(5);
    return digest.length() == 64 && digest.containsOnly("0123456789abcdef");
}

String cueWarpRevisionPath(const Clip& clip)
{
    return cueWarpOriginalPath(clip.id).upToLastOccurrenceOf("/", true, false) + cueWarpTimingStem(clip) +
           trimVariant(clip.gain.trimDb) + ".json";
}

bool isCueWarpRevisionName(const String& name)
{
    constexpr int digestLength = 64;
    if (!name.startsWith("Revision-") || !name.endsWith(".json")) return false;
    const auto digests = name.substring(9).dropLastCharacters(5);
    const auto hex = "0123456789abcdef";
    if (digests.length() == digestLength) return digests.containsOnly(hex);
    return digests.length() == digestLength + 6 + 8 && digests.substring(digestLength, digestLength + 6) == "-Trim-" &&
           digests.substring(0, digestLength).containsOnly(hex) &&
           digests.substring(digestLength + 6).containsOnly(hex);
}

Result checkCuePlacementDestination(const Session& session, const CueWarpReview& review)
{
    int existing = -1;
    return validateCueDestination(session, review, existing);
}

Result planTakeGrooveGrid(const Session& session, double playhead, const ExcerptSource& source, TakeGrooveGrid& output)
{
    if (!std::isfinite(playhead) || playhead < 0. || source.frames <= 0 ||
        !(source.sampleRate >= 4000. && source.sampleRate <= 768000.) || session.bars < 1 || session.bars > maxProjectBars)
        return bad("Choose a readable take and a project bar for its groove.");
    if (auto r = validateConductor(session); r.failed()) return r;
    const ConductorMap clock(session);
    const int first = std::min(session.bars - 1, clock.barAt(playhead));
    const int bars = std::min(2, session.bars - first);
    const auto frames = [&](int count) {
        return std::min(source.frames, int64(std::floor(clock.secondsBetween(clock.barStart(first),
                                                   clock.barStart(first + count)) * source.sampleRate + 1.e-7)));
    };
    output = {first, bars, frames(1), frames(bars), cueConductor(session)};
    return Result::ok();
}

namespace
{
Session nativeTakeReference(const Session& session, const Take& take, const TakeExcerpt& excerpt, Range<double> beats)
{
    Session reference;
    reference.folder = session.folder;
    reference.manifestName = session.manifestName;
    reference.bars = session.bars;
    reference.bpm = session.bpm;
    reference.tempos = session.tempos;
    reference.meters = session.meters;
    reference.initialNumerator = session.initialNumerator;
    reference.initialDenominator = session.initialDenominator;
    reference.songStart = beats.getStart();
    reference.songEnd = beats.getEnd();
    reference.master = 1.f;
    reference.renderBits = 32;
    auto channel = makeTrack("audio", take.brief.title, 0);
    channel.gain = 1.f;
    Clip clip;
    clip.name = take.brief.title;
    clip.file = take.audio.getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
    clip.beat = beats.getStart();
    clip.length = beats.getLength();
    clip.offset = double(excerpt.frames.getStart()) / excerpt.source.sampleRate;
    channel.clips.push_back(std::move(clip));
    reference.tracks.push_back(std::move(channel));
    return reference;
}
} // namespace

Result prepareTakeGrooveReference(const Session& session, const Take& take, const TakeExcerpt& excerpt,
                                  const TakeGrooveGrid& grid, Session& output)
{
    if (grid.firstBar < 0 || grid.firstBar >= session.bars || grid.conductor != cueConductor(session))
        return bad("The project grid changed. Reopen Capture groove to choose a current bar.");
    ExcerptSource source;
    if (auto r = inspectExcerpt(session.folder, take, excerpt, source); r.failed()) return r;
    const ConductorMap clock(session);
    const auto first = clock.barStart(grid.firstBar);
    TakeGrooveGrid available;
    if (auto r = planTakeGrooveGrid(session, first, source, available); r.failed()) return r;
    if (excerpt.frames.getLength() > available.maxFrames)
        return bad("Choose an excerpt that fits inside the displayed project bars at the take's actual speed.");
    const auto seconds = double(excerpt.frames.getLength()) / source.sampleRate;
    const auto end = std::min(clock.barStart(available.firstBar + available.bars), clock.beatAfterSeconds(first, seconds));
    if (!(end > first)) return bad("Choose a nonempty groove excerpt.");
    output = nativeTakeReference(session, take, excerpt, {first, end});
    return Result::ok();
}

Result prepareTakeTriggerReference(const Session& session, const Take& take, const TakeExcerpt& excerpt,
                                    double startBeat, Session& output)
{
    if (auto result = validateConductor(session); result.failed()) return result;
    ExcerptSource source;
    if (auto result = inspectExcerpt(session.folder, take, excerpt, source); result.failed()) return result;
    const ConductorMap clock(session);
    if (!std::isfinite(startBeat) || startBeat < 0. || startBeat >= clock.barStart(maxProjectBars))
        return bad("Choose a valid project position for the take triggers.");
    const auto end = clock.beatAfterSeconds(startBeat, double(excerpt.frames.getLength()) / source.sampleRate);
    if (!std::isfinite(end) || end <= startBeat || end > clock.barStart(maxProjectBars))
        return bad("The reviewed take exceeds the project length limit.");
    auto reference = nativeTakeReference(session, take, excerpt, {startBeat, end});
    Take authenticated;
    if (auto result = readPlacedTakeSource(session.folder, reference.tracks.front().clips.front(), authenticated);
        result.failed()) return result;
    if (authenticated.audio != take.audio || authenticated.requestId != take.requestId ||
        inspectExcerpt(session.folder, authenticated, excerpt, source).failed())
        return bad("The original take changed. Open the trigger review again.");
    reference.bars = std::max(reference.bars, clock.barsForEnd(end));
    output = std::move(reference);
    return Result::ok();
}

Result captureTakeGroove(const Session& current, const Session& reference, const beatmap::Analysis& review,
                        int firstBar, int bars, const String& name, GrooveTemplate& output)
{
    if (current.folder != reference.folder || current.manifestName != reference.manifestName ||
        cueConductor(current) != cueConductor(reference))
        return bad("The project grid changed. Reopen Capture groove and review the take again.");
    const ConductorMap clock(reference);
    if (firstBar < clock.barAt(reference.songStart) || (bars != 1 && bars != 2) ||
        firstBar >= current.bars || bars > current.bars - firstBar ||
        firstBar + bars > clock.barsForEnd(reference.songEnd))
        return bad("Choose one or two bars covered by the reviewed source excerpt.");
    std::vector<groove::AudioPulse> hits;
    if (auto r = groove::reviewedAudioPulses(reference, review, hits); r.failed()) return r;
    const Clip* excerpt = nullptr;
    if (auto r = beatmap::validateReference(reference, review, excerpt); r.failed()) return r;
    const auto downbeat = std::find_if(hits.begin(), hits.end(), [&](const auto& hit) {
        return hit.gridBeat == reference.songStart;
    });
    // A cropped source can already be sounding. Check its real preceding audio before treating the crop edge as a hit.
    if (downbeat != hits.end() && excerpt->offset > 0.)
    {
        Session warm;
        warm.folder = reference.folder;
        warm.bpm = 60.;
        warm.master = 1.f;
        warm.bars = 1;
        auto channel = makeTrack("audio", "Take attack reference", 0);
        channel.gain = 1.f;
        Clip source;
        source.file = excerpt->file;
        const auto before = std::min(.18, excerpt->offset);
        const auto tolerance = std::min({.025, review.duration,
            clock.secondsBetween(reference.songStart, reference.songStart + review.step * .20)});
        source.offset = excerpt->offset - before;
        source.length = before + tolerance;
        channel.clips.push_back(std::move(source));
        warm.tracks.push_back(std::move(channel));
        std::vector<beatmap::Candidate> leading;
        if (auto r = beatmap::analyseAudioAttacks(warm, {before, before + tolerance}, leading); r.failed()) return r;
        if (leading.empty()) hits.erase(downbeat);
    }
    return groove::captureAudio(reference, hits, review.step, firstBar, bars, name, output);
}

Result suggestInstrumentPartRange(const File& project, const Take& take, const ExcerptSource& snapshot,
                                  Range<int64>& suggested, const std::function<bool()>& cancel)
{
    ExcerptSource source;
    if (auto r = inspectExcerpt(project, take, {snapshot, {0, snapshot.frames}}, source); r.failed()) return r;
    if (source.channels < 1 || source.channels > 2 || source.frames / source.sampleRate > 600.)
        return bad("Choose source In and Out manually for this encoding or duration.");
    const int window = jlimit(32, 8192, roundToInt(std::min(8192., source.sampleRate * .005)));
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(take.audio));
    if (!reader) return bad("Could not read the original take for the edge scan.");
    AudioBuffer<float> audio(source.channels, window);
    std::vector<float> levels;
    levels.reserve(size_t((source.frames + window - 1) / window));
    float peak = 0.f;
    for (int64 first = 0; first < source.frames; first += window)
    {
        if (cancel && cancel()) return bad("The edge scan was canceled.");
        const auto count = int(std::min(int64(window), source.frames - first));
        if (!reader->read(&audio, 0, count, first, true, true))
            return bad("Could not read the full original take for the edge scan.");
        const auto level = audio.getMagnitude(0, count);
        if (!std::isfinite(level)) return bad("The original take contains invalid samples.");
        levels.push_back(level);
        peak = std::max(peak, level);
    }
    ExcerptSource endSource;
    if (inspectExcerpt(project, take, {source, {0, source.frames}}, endSource).failed())
        return bad("The original take changed during the edge scan.");
    // Use a relative gate with a fixed noise floor and require a sustained body.
    // Brief audible pickups and tails above the same gate are retained.
    const auto above = [threshold = std::max(.0001f, peak * .004f)](float value) { return value >= threshold; };
    int consecutive = 0;
    const auto sustained = std::any_of(levels.begin(), levels.end(), [&](float value) {
        consecutive = above(value) ? consecutive + 1 : 0;
        return consecutive >= 3;
    });
    if (!sustained) return bad("No sustained audio was found. Choose source In and Out manually.");
    const auto first = int64(std::distance(levels.begin(), std::find_if(levels.begin(), levels.end(), above)));
    const auto last = int64(levels.size()) -
                      int64(std::distance(levels.rbegin(), std::find_if(levels.rbegin(), levels.rend(), above)));
    const Range<int64> proposal{std::max(int64(0), (first - 1) * window),
                                 std::min(source.frames, (last + 4) * window)};
    if (proposal == Range<int64>(0, source.frames))
        return bad("No clear edge silence was found.");
    suggested = proposal;
    return Result::ok();
}

Result reviewInstrumentPartPulse(const File& project, const Take& take, const TakeExcerpt& excerpt, PartPulseReview& result,
                                 const std::function<bool()>& cancel)
{
    ExcerptSource source;
    if (auto r = inspectExcerpt(project, take, excerpt, source); r.failed()) return r;
    if (source.channels < 1 || source.channels > 2 || excerpt.frames.getLength() / source.sampleRate > 600.)
        return bad("Choose a mono or stereo source range of ten minutes or less for the pulse scan.");
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(take.audio));
    if (!reader || reader->sampleRate != source.sampleRate || reader->lengthInSamples != source.frames)
        return bad("Could not read the reviewed source for the pulse scan.");
    std::vector<beatmap::Candidate> detected;
    if (auto r = beatmap::analyseSourceAttacks(*reader, excerpt.frames, detected, cancel); r.failed()) return r;
    ExcerptSource after;
    if (inspectExcerpt(project, take, excerpt, after).failed())
        return bad("The source audio changed during the pulse scan. Open the part review again.");

    PartPulseReview review;
    review.frames = excerpt.frames;
    std::vector<double> strong;
    for (const auto& hit : detected)
    {
        if (hit.strength < .5f) continue;
        const auto frame = excerpt.frames.getStart() + std::llround(hit.seconds * source.sampleRate);
        if (!excerpt.frames.contains(frame)) continue;
        strong.push_back(hit.seconds);
        review.attacks.push_back(frame);
    }
    review.detected = int(review.attacks.size());
    constexpr size_t maxMarkers = 512;
    if (review.attacks.size() > maxMarkers)
    {
        const auto stride = (review.attacks.size() + maxMarkers - 1) / maxMarkers;
        std::vector<int64> display;
        for (size_t i = 0; i < review.attacks.size(); i += stride)
            display.push_back(review.attacks[i]);
        review.attacks = std::move(display);
    }
    const auto pulse = [&](size_t begin, size_t end) {
        if (end - begin < 5) return 0.;
        std::vector<double> gaps;
        for (size_t i = begin + 1; i < end; ++i)
        {
            const auto gap = strong[i] - strong[i - 1];
            if (gap >= .09 && gap <= 1.45) gaps.push_back(gap);
        }
        if (gaps.size() < 4 || gaps.size() * 10 < (end - begin - 1) * 7) return 0.;
        const auto middle = gaps.begin() + std::ptrdiff_t(gaps.size() / 2);
        std::nth_element(gaps.begin(), middle, gaps.end());
        const auto period = *middle;
        // A few skipped pulses are expected in played phrases. A stable direct
        // interval still needs to explain most observed attacks.
        const auto agrees = [&](double gap, int multiple) {
            return std::abs(gap - multiple * period) <= std::max(.015, period * .08);
        };
        size_t direct = 0, plausible = 0;
        for (const auto gap : gaps)
        {
            if (agrees(gap, 1)) ++direct;
            const int multiple = roundToInt(gap / period);
            if (multiple >= 1 && multiple <= 3 && agrees(gap, multiple)) ++plausible;
        }
        return direct * 10 >= gaps.size() * 6 && plausible * 10 >= gaps.size() * 8 ? 60. / period : 0.;
    };
    const auto halfway = double(excerpt.frames.getLength()) / (2. * source.sampleRate);
    const auto split = size_t(std::lower_bound(strong.begin(), strong.end(), halfway) - strong.begin());
    review.earlyPulse = pulse(0, split);
    review.latePulse = pulse(split, strong.size());
    review.changes = review.earlyPulse > 0. && review.latePulse > 0. &&
        std::abs(review.earlyPulse - review.latePulse) > .10 * std::min(review.earlyPulse, review.latePulse);
    if (!review.changes) review.pulsesPerMinute = pulse(0, strong.size());
    if (cancel && cancel()) return bad("Pulse scan canceled.");
    result = std::move(review);
    return Result::ok();
}

std::vector<double> partFitMidiOnsets(const Session& session, const PartFitClipRange& address, Range<double> destination)
{
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& row) {
        return row.type == "midi" && row.id == address.trackId;
    });
    if (track == session.tracks.end()) return {};
    const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& item) {
        return item.id == address.clipId;
    });
    if (clip == track->clips.end()) return {};
    std::vector<double> onsets;
    for (const auto& note : clip->notes)
    {
        const auto beat = clip->beat + note.beat;
        if (!note.pedalCarry && !note.sostenutoCapture && note.beat >= 0. && note.beat < clip->length &&
            std::isfinite(beat) && beat > destination.getStart() && beat < destination.getEnd())
            onsets.push_back(beat);
    }
    std::sort(onsets.begin(), onsets.end());
    onsets.erase(std::unique(onsets.begin(), onsets.end()), onsets.end());
    return onsets;
}

namespace
{
Result suggestPartTiming(const Session& session, Range<double> destination, const TakeExcerpt& excerpt,
                         const PartPulseReview& pulse, const GrooveTemplate* grooveTiming,
                         const std::vector<double>& midiOnsets, double strength, PartAnchorSuggestion& output)
{
    if (pulse.frames != excerpt.frames || pulse.attacks.size() > 512 || !std::is_sorted(pulse.attacks.begin(), pulse.attacks.end()))
        return bad("Measure source attacks for the current excerpt before suggesting anchors.");
    if (!std::isfinite(strength) || strength <= 0. || strength > 1. || (grooveTiming && !groove::valid(*grooveTiming)))
        return bad("Choose valid timing and a strength above zero and up to 100%.");
    if (!grooveTiming && (midiOnsets.empty() || !std::is_sorted(midiOnsets.begin(), midiOnsets.end()) ||
        std::any_of(midiOnsets.begin(), midiOnsets.end(), [&](double beat) {
            return !std::isfinite(beat) || beat <= destination.getStart() || beat >= destination.getEnd();
        }))) return bad("Select a MIDI clip with played note onsets inside the fit range.");
    if (auto ready = validateTakeFitAnchors(session, destination, excerpt); ready.failed()) return ready;
    if (excerpt.fitAnchors.size() == maxTakeFitAnchors)
        return bad("Remove an anchor to make room for suggestions.");

    const ConductorMap clock(session);
    struct Mark
    {
        TakeFitAnchor anchor;
        double expected, elapsed;
    };
    std::vector<Mark> ordered;
    const auto fixed = [&](TakeFitAnchor anchor) {
        const auto time = clock.beatToSeconds(anchor.projectBeat);
        ordered.push_back({anchor, time, time});
    };
    fixed({excerpt.frames.getStart(), destination.getStart()});
    for (const auto& mark : excerpt.fitAnchors) fixed(mark);
    fixed({excerpt.frames.getEnd(), destination.getEnd()});

    std::vector<int64> sourceFrames;
    std::vector<double> sourceTimes, sourceBeats;
    size_t next = 1;
    for (const auto frame : pulse.attacks)
    {
        if (frame <= excerpt.frames.getStart() || frame >= excerpt.frames.getEnd()) continue;
        while (ordered[next].anchor.sourceFrame < frame) ++next;
        if (frame == ordered[next].anchor.sourceFrame) continue;
        const auto& a = ordered[next - 1];
        const auto& b = ordered[next];
        const auto fraction = double(frame - a.anchor.sourceFrame) / double(b.anchor.sourceFrame - a.anchor.sourceFrame);
        const auto time = a.elapsed + (b.elapsed - a.elapsed) * fraction;
        sourceFrames.push_back(frame);
        sourceTimes.push_back(time);
        sourceBeats.push_back(clock.secondsToBeat(time));
    }
    auto targets = grooveTiming ? groove::timingTargets(clock, *grooveTiming, sourceBeats)
                                : std::vector<std::optional<double>>(sourceBeats.size());
    if (!grooveTiming)
        for (size_t i = 0; i < sourceBeats.size(); ++i)
        {
            auto next = std::lower_bound(midiOnsets.begin(), midiOnsets.end(), sourceBeats[i]);
            if (next != midiOnsets.end()) targets[i] = *next;
            if (next != midiOnsets.begin() && (!targets[i] ||
                sourceTimes[i] - clock.beatToSeconds(*std::prev(next)) <= clock.beatToSeconds(*targets[i]) - sourceTimes[i]))
                targets[i] = *std::prev(next);
        }
    struct Candidate
    {
        Mark mark;
        double correction;
        int64 timingCell;
    };
    std::vector<Candidate> candidates;
    for (size_t i = 0; i < targets.size(); ++i)
    {
        if (!targets[i] || !destination.contains(*targets[i]) || *targets[i] == destination.getStart()) continue;
        const auto time = clock.beatToSeconds(*targets[i]);
        const auto distance = time - sourceTimes[i];
        // Ignore hits that are too far from a timing target to count as local drift.
        const auto limit = grooveTiming ? std::min(.065, .32 * clock.secondsBetween(sourceBeats[i], sourceBeats[i] + grooveTiming->step)) : .065;
        if (std::abs(distance) * strength < .0005 || std::abs(distance) > limit) continue;
        const auto corrected = sourceTimes[i] + distance * strength;
        const auto beat = strength == 1. ? *targets[i] : clock.secondsToBeat(corrected);
        candidates.push_back({{{sourceFrames[i], beat}, sourceTimes[i], corrected},
                              std::abs(distance), int64(std::llround(time * excerpt.source.sampleRate))});
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.correction < b.correction;
    });
    const auto safeInterval = [](const Mark& left, const Mark& right) {
        const auto before = right.expected - left.expected, after = right.elapsed - left.elapsed;
        return before >= .038 && after >= .038 && after >= .58 * before && after <= 1.72 * before;
    };
    PartAnchorSuggestion suggestion;
    std::set<int64> used;
    for (const auto& candidate : candidates)
    {
        if (ordered.size() == maxTakeFitAnchors + 2) break;
        if (used.count(candidate.timingCell)) continue;
        const auto at = std::lower_bound(ordered.begin(), ordered.end(), candidate.mark.anchor.sourceFrame,
            [](const auto& mark, auto frame) { return mark.anchor.sourceFrame < frame; });
        if (!safeInterval(*(at - 1), candidate.mark) || !safeInterval(candidate.mark, *at)) continue;
        ordered.insert(at, candidate.mark);
        used.insert(candidate.timingCell);
        suggestion.largestMoveMs = std::max(suggestion.largestMoveMs, 1000. * strength * candidate.correction);
        ++suggestion.added;
    }
    if (suggestion.added == 0) return bad("No nearby attacks need safe timing changes. Choose another timing source or set anchors by hand.");
    for (auto item = ordered.begin() + 1; item != ordered.end() - 1; ++item) suggestion.anchors.push_back(item->anchor);
    auto draft = excerpt;
    draft.fitAnchors = suggestion.anchors;
    if (auto fit = validateTakeFitAnchors(session, destination, draft); fit.failed()) return fit;
    output = std::move(suggestion);
    return Result::ok();
}
}

Result suggestPartFitAnchors(const Session& session, Range<double> destination, const TakeExcerpt& excerpt,
                            const PartPulseReview& pulse, const GrooveTemplate& timing, double strength,
                            PartAnchorSuggestion& output)
{
    return suggestPartTiming(session, destination, excerpt, pulse, &timing, {}, strength, output);
}

Result suggestPartFitAnchors(const Session& session, Range<double> destination, const TakeExcerpt& excerpt,
                            const PartPulseReview& pulse, const std::vector<double>& midiOnsets, double strength,
                            PartAnchorSuggestion& output)
{
    return suggestPartTiming(session, destination, excerpt, pulse, nullptr, midiOnsets, strength, output);
}

namespace
{
double periodicFrequency(const std::vector<double>& points, double rate)
{
    constexpr double low = 31., high = 1600.;
    const auto first = int(std::floor(rate / high));
    const auto last = std::min(int(points.size() / 3), int(std::ceil(rate / low)));
    std::vector<double> correlation(size_t(last + 2), 0.);
    for (int lag = std::max(1, first - 1); lag <= last + 1; ++lag)
    {
        double product = 0., energy = 0.;
        for (size_t i = 0; i + size_t(lag) < points.size(); ++i)
        {
            const auto early = points[i], late = points[i + size_t(lag)];
            product += early * late;
            energy += early * early + late * late;
        }
        correlation[size_t(lag)] = energy > 0. ? 2. * product / energy : 0.;
    }
    for (int lag = first; lag <= last; ++lag)
    {
        const auto a = correlation[size_t(lag - 1)], b = correlation[size_t(lag)], c = correlation[size_t(lag + 1)];
        if (b < .90 || b <= a || b < c) continue;
        const auto period = lag + .5 * (a - c) / (a - 2. * b + c);
        const auto frequency = rate / period;
        if (frequency >= low && frequency <= high) return frequency;
    }
    return 0.;
}

bool supportsOnePitch(const std::vector<double>& points, double rate, double frequency)
{
    // A high periodic score alone also accepts a shared period of multiple tones.
    // Require energy at the proposed fundamental and its integer harmonics.
    double weights = 0., energy = 0.;
    std::vector<double> tapered(points.size());
    for (size_t i = 0; i < points.size(); ++i)
    {
        const auto weight = .5 - .5 * std::cos(MathConstants<double>::twoPi * double(i) / double(points.size() - 1));
        tapered[i] = weight * points[i];
        weights += weight;
        energy += tapered[i] * points[i];
    }
    const auto harmonics = std::min(32, int(.44 * rate / frequency));
    double explained = 0.;
    for (int harmonic = 1; harmonic <= harmonics; ++harmonic)
    {
        const auto step = MathConstants<double>::twoPi * harmonic * frequency / rate;
        const auto x = std::cos(step), y = std::sin(step);
        double cosine = 1., sine = 0., real = 0., imaginary = 0.;
        for (const auto value : tapered)
        {
            real += value * cosine;
            imaginary += value * sine;
            const auto next = cosine * x - sine * y;
            sine = sine * x + cosine * y;
            cosine = next;
        }
        const auto fraction = 2. * (real * real + imaginary * imaginary) / (weights * energy);
        if (harmonic == 1 && fraction < .14) return false;
        explained += fraction;
    }
    return explained >= .86;
}

struct TuningWindow
{
    double energy = 0., frequency = 0.;
};

TuningWindow assessTuningWindow(const float* input, int count, double nativeRate, int step)
{
    const auto rate = nativeRate / step;
    const auto warm = roundToInt(nativeRate * .018);
    IIRFilter first, second;
    first.setCoefficients(IIRCoefficients::makeLowPass(nativeRate, .34 * rate, .5411961));
    second.setCoefficients(IIRCoefficients::makeLowPass(nativeRate, .34 * rate, 1.306563));
    std::vector<double> points;
    points.reserve(size_t(count / step + 1));
    double rawSum = 0., rawSquares = 0., sum = 0.;
    for (int i = 0; i < count; ++i)
    {
        const auto sample = input[i];
        if (!std::isfinite(sample)) return {std::numeric_limits<double>::quiet_NaN(), 0.};
        const auto filtered = step == 1 ? sample : second.processSingleSampleRaw(first.processSingleSampleRaw(sample));
        if (i < warm) continue;
        rawSum += sample;
        rawSquares += double(sample) * sample;
        if ((i - warm) % step == 0)
        {
            points.push_back(filtered);
            sum += filtered;
        }
    }
    const auto mean = sum / double(points.size());
    const auto rawCount = double(count - warm);
    const auto rawMean = rawSum / rawCount;
    const auto rawEnergy = rawSquares / rawCount - rawMean * rawMean;
    double filteredEnergy = 0.;
    for (auto& point : points)
    {
        point -= mean;
        filteredEnergy += point * point;
    }
    if (rawEnergy < 1.e-7 || filteredEnergy / double(points.size()) < rawEnergy * .12)
        return {rawEnergy, 0.};
    const auto frequency = periodicFrequency(points, rate);
    return {rawEnergy, frequency > 0. && supportsOnePitch(points, rate, frequency) ? frequency : 0.};
}
} // namespace

Result reviewAudioTuning(AudioFormatReader& reader, Range<int64> frames, PartTuningReview& result,
                         const std::function<bool()>& cancel)
{
    if (cancel && cancel()) return bad("Tuning scan canceled.");
    const auto sampleRate = reader.sampleRate;
    const auto channels = int(reader.numChannels);
    if (!(sampleRate >= 4000. && sampleRate <= 768000.) || (channels != 1 && channels != 2) ||
        frames.isEmpty() || frames.getStart() < 0 || frames.getEnd() > reader.lengthInSamples)
        return bad("Choose a valid mono or stereo source range for tuning.");
    const auto length = frames.getLength();
    if (length < std::llround(sampleRate * .14))
        return bad("Select at least 140 ms of one sustained note to estimate tuning.");
    const int count = int(std::min<int64>(length, std::llround(sampleRate * .24)));
    const int step = std::max(1, int(sampleRate / 8000.));
    const int windows = int(std::min<int64>(9, 1 + (length - count) / (count / 2)));
    AudioBuffer<float> buffer(channels, count);
    std::vector<TuningWindow> readings;
    readings.reserve(size_t(windows * channels));
    double strongest = 0.;
    for (int i = 0; i < windows; ++i)
    {
        if (cancel && cancel()) return bad("Tuning scan canceled.");
        const auto travel = length - count;
        const auto offset = windows == 1 ? travel / 2 :
            (travel / (windows - 1)) * i + (travel % (windows - 1)) * i / (windows - 1);
        const auto start = frames.getStart() + offset;
        if (!reader.read(&buffer, 0, count, start, true, true))
            return bad("Could not read the original audio during the tuning scan.");
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto reading = assessTuningWindow(buffer.getReadPointer(channel), count, sampleRate, step);
            if (!std::isfinite(reading.energy)) return bad("The reviewed source contains invalid samples.");
            strongest = std::max(strongest, reading.energy);
            readings.push_back(reading);
        }
    }
    if (cancel && cancel()) return bad("Tuning scan canceled.");
    const auto gate = std::max(1.e-7, strongest * .04);
    std::vector<double> pitches;
    for (const auto& reading : readings)
    {
        if (reading.energy < gate) continue;
        if (reading.frequency == 0.) return bad("No stable isolated pitch in this range. Select one sustained note.");
        pitches.push_back(69. + 12. * std::log2(reading.frequency / 440.));
    }
    if (pitches.empty()) return bad("No sustained pitched audio in this range.");
    std::sort(pitches.begin(), pitches.end());
    if (pitches.back() - pitches.front() > .16)
        return bad("The pitch changes across this range. Select one sustained note.");
    const auto middle = pitches.size() / 2;
    const auto pitch = (pitches[middle] + pitches[(pitches.size() - 1) / 2]) * .5;
    const auto nearest = roundToInt(pitch);
    result = {frames, 440. * std::exp2((pitch - 69.) / 12.), (pitch - nearest) * 100., nearest};
    return Result::ok();
}

Result reviewInstrumentPartTuning(const File& project, const Take& take, const TakeExcerpt& excerpt, PartTuningReview& result,
                                  const std::function<bool()>& cancel)
{
    if (cancel && cancel()) return bad("Tuning scan canceled.");
    ExcerptSource source;
    if (auto read = inspectExcerpt(project, take, excerpt, source); read.failed()) return read;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(take.audio));
    if (!reader || reader->sampleRate != source.sampleRate || reader->lengthInSamples != source.frames ||
        int(reader->numChannels) != source.channels)
        return bad("Could not read the reviewed source for the tuning scan.");
    PartTuningReview measured;
    if (auto scan = reviewAudioTuning(*reader, excerpt.frames, measured, cancel); scan.failed()) return scan;
    ExcerptSource after;
    if (inspectExcerpt(project, take, excerpt, after).failed())
        return bad("The source audio changed during the tuning scan. Open the part review again.");
    if (cancel && cancel()) return bad("Tuning scan canceled.");
    result = measured;
    return Result::ok();
}

Result validateTakeFitPitch(double pitchSemitones)
{
    return std::isfinite(pitchSemitones) && std::abs(pitchSemitones) <= elastic::maxPitchSemitones
        ? Result::ok() : bad("Fit pitch must be between -24 and +24 semitones.");
}

Result validateTakeFitAnchors(const Session& s, Range<double> span, const TakeExcerpt& excerpt)
{
    if (excerpt.fitAnchors.empty()) return Result::ok();
    if (auto conductor = validateConductor(s); conductor.failed()) return conductor;
    std::vector<ElasticMarker> markers;
    return buildTakeFitMarkers(ConductorMap(s), span, excerpt, markers);
}

namespace
{
// Match the precision used by ordinary project manifests and Working copies.
String savedPartNumber(double value) { return JSON::toString(var(value == 0. ? 0. : value), true); }

Result applyPartEdgeFades(Clip& clip, const ConductorMap& clock, CueEdgeFades fades)
{
    if (!validEdgeFades(fades)) return bad("Choose a valid fitted clip fade duration.");
    Clip shape;
    shape.file = clip.file;
    shape.beat = clip.beat;
    shape.length = clip.length;
    if (auto result = applyCueFades(shape, clock, fades); result.failed()) return result;
    for (auto* fade : {&shape.gain.fadeIn, &shape.gain.fadeOut})
        if (fade->end > fade->start)
        {
            fade->start += clip.gain.viewStart;
            fade->end += clip.gain.viewStart;
        }
    clip.gain.fadeIn = std::move(shape.gain.fadeIn);
    clip.gain.fadeOut = std::move(shape.gain.fadeOut);
    return clipGain::validate(clip);
}

std::optional<CueEdgeFades> editablePartEdgeFades(const Clip& clip, const ConductorMap& clock)
{
    if (clip.gain.bypassed || clip.gain.fadeIn.pairId.isNotEmpty() || clip.gain.fadeOut.pairId.isNotEmpty()) return {};
    Clip test;
    test.file = clip.file;
    test.beat = clip.beat;
    test.length = clip.length;
    test.gain.viewStart = clip.gain.viewStart;
    std::optional<int> first, last;
    const auto same = [](const ClipFade& a, const ClipFade& b) {
        return a.law == b.law && a.timeline == b.timeline && a.pairId == b.pairId &&
               savedPartNumber(a.start) == savedPartNumber(b.start) && savedPartNumber(a.end) == savedPartNumber(b.end);
    };
    for (const auto duration : cueFadeChoicesMs)
    {
        if (applyPartEdgeFades(test, clock, {duration, duration}).failed()) return {};
        if (!first && same(test.gain.fadeIn, clip.gain.fadeIn)) first = duration;
        if (!last && same(test.gain.fadeOut, clip.gain.fadeOut)) last = duration;
    }
    return first && last ? std::optional{CueEdgeFades{*first, *last}} : std::nullopt;
}

Result prepareExcerptFit(const Session& s, const Take& take, Range<double> span, const TakeExcerpt& excerpt,
                         const ConductorMap& clock, Clip& clip)
{
    ExcerptSource source;
    if (auto result = inspectExcerpt(s.folder, take, excerpt, source); result.failed()) return result;
    if (auto pitch = validateTakeFitPitch(excerpt.pitchSemitones); pitch.failed()) return pitch;
    if (!excerpt.fitAnchors.empty())
        if (auto conductor = validateConductor(s); conductor.failed()) return conductor;
    const auto frames = excerpt.frames;
    if (!std::isfinite(span.getStart()) || !std::isfinite(span.getEnd()) || span.getStart() < 0. || span.isEmpty() ||
        span.getEnd() > clock.barStart(maxProjectBars))
        return bad("Choose a nonempty musical section.");

    clip.file = take.audio.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    clip.name = take.brief.title + " - excerpt";
    clip.beat = span.getStart();
    clip.length = span.getLength();
    if (auto prepared = elastic::enable(clip, clock); prepared.failed()) return prepared;
    auto markers = clip.elastic.markers;
    const double start = double(frames.getStart()) / source.sampleRate, end = double(frames.getEnd()) / source.sampleRate;
    if (excerpt.fitAnchors.empty())
        fitElapsedMarkers(markers, start, end);
    else if (auto fit = buildTakeFitMarkers(clock, span, excerpt, markers); fit.failed())
        return fit;
    if (auto warp = elastic::setMarkers(clip, std::move(markers)); warp.failed()) return warp;
    if (excerpt.pitchSemitones != 0.)
        if (auto pitch = elastic::setPitch(clip, excerpt.pitchSemitones); pitch.failed()) return pitch;
    if (excerpt.clipTrimDb)
        if (auto level = clipGain::setTrim(clip, *excerpt.clipTrimDb); level.failed()) return level;
    if (excerpt.edgeFades)
        if (auto fades = applyPartEdgeFades(clip, clock, *excerpt.edgeFades); fades.failed()) return fades;
    return Result::ok();
}
} // namespace

Result fitExcerpt(Session& s, const Take& take, Range<double> span, const TakeExcerpt& excerpt, int& resultTrack)
{
    const ConductorMap clock(s);
    Clip clip;
    if (auto result = prepareExcerptFit(s, take, span, excerpt, clock, clip); result.failed()) return result;
    const auto index = int(s.tracks.size());
    auto track = makeTrack("audio", clip.name, index);
    track.clips.push_back(std::move(clip));
    s.tracks.push_back(std::move(track));
    s.bars = jmax(s.bars, clock.barsForEnd(span.getEnd()));
    resultTrack = index;
    return Result::ok();
}

Result placeExcerptAtPlayhead(Session& s, const Take& take, const TakeExcerpt& excerpt, double beat, int& resultTrack,
                              const String& destinationTrack)
{
    ExcerptSource source;
    if (auto result = inspectExcerpt(s.folder, take, excerpt, source); result.failed()) return result;
    if (auto result = validateConductor(s); result.failed()) return result;
    const ConductorMap clock(s);
    const auto limit = clock.barStart(maxProjectBars);
    if (!std::isfinite(beat) || beat < 0. || beat >= limit)
        return bad("Choose a valid arrangement playhead.");
    const auto duration = double(excerpt.frames.getLength()) / source.sampleRate;
    const auto end = clock.beatAfterSeconds(beat, duration);
    if (!std::isfinite(end) || end <= beat || end > limit)
        return bad("The excerpt exceeds the arrangement length limit.");

    const auto destination = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto& track) {
        return track.id == destinationTrack && track.type == "audio" && !track.freeze;
    });
    if (destinationTrack.isNotEmpty())
    {
        if (destination == s.tracks.end()) return bad("Choose an available audio track for this excerpt.");
        if (std::any_of(destination->clips.begin(), destination->clips.end(), [&](const auto& clip) {
                return clip.beat < end && beat < clip.beat + clip.length;
            }))
            return bad("This excerpt overlaps a clip on " + destination->name + ". Change the start or choose another track.");
    }

    auto name = take.brief.title.isNotEmpty() ? take.brief.title : String("Untitled take");
    if (take.outputCount > 1) name += " / " + String(take.outputOrdinal);
    Clip clip;
    clip.file = take.audio.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    clip.name = name + " - excerpt";
    clip.beat = beat;
    clip.length = end - beat;
    clip.offset = double(excerpt.frames.getStart()) / source.sampleRate;
    clip.timeLocked = true;
    const int index = destinationTrack.isEmpty() ? int(s.tracks.size()) : int(destination - s.tracks.begin());
    if (destinationTrack.isEmpty())
    {
        auto track = makeTrack("audio", clip.name, index);
        track.clips.push_back(std::move(clip));
        s.tracks.push_back(std::move(track));
    }
    else destination->clips.push_back(std::move(clip));
    s.bars = jmax(s.bars, clock.barsForEnd(end));
    resultTrack = index;
    return Result::ok();
}

namespace
{
Result suggestCueFrames(const Brief& brief, CueWarpReview& review)
{
    const auto& cues = brief.arrangement;
    if (cues.empty() || review.source.frames < int64(cues.size()))
        return bad("The take is too short to propose section boundaries.");
    const double requestedFrames = cues.back().endMs * review.source.sampleRate / 1000.;
    const auto scale = std::min(1., review.source.frames / requestedFrames);
    review.scaledSuggestions = scale < 1.;
    review.boundaries.push_back(0);
    for (size_t i = 1; i <= cues.size(); ++i)
    {
        const auto proposed = int64(std::llround(cues[i - 1].endMs * review.source.sampleRate / 1000. * scale));
        review.boundaries.push_back(jlimit(review.boundaries.back() + 1,
                                           review.source.frames - int64(cues.size() - i), proposed));
    }
    return Result::ok();
}

std::map<String, int64> readNamedWaveCues(const File& file, int64 sourceFrames)
{
    if (!file.hasFileExtension("wav")) return {};
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
    if (!reader || reader->lengthInSamples != sourceFrames) return {};
    const auto& values = reader->metadataValues;
    constexpr int maxCueMetadata = 4096;
    const auto points = values.getValue("NumCuePoints", "0").getIntValue();
    const auto labels = values.getValue("NumCueLabels", "0").getIntValue();
    if (points <= 0 || labels <= 0 || points > maxCueMetadata || labels > maxCueMetadata) return {};

    std::map<String, int64> positions, named;
    for (int i = 0; i < points; ++i)
    {
        const auto prefix = "Cue" + String(i);
        const auto id = values.getValue(prefix + "Identifier", {});
        const auto offset = values.getValue(prefix + "Offset", {});
        if (id.isEmpty() || offset.isEmpty() || !offset.containsOnly("0123456789")) continue;
        const auto frame = offset.getLargeIntValue();
        if (frame < 0 || frame >= sourceFrames) continue;
        if (auto [found, added] = positions.emplace(id, frame); !added) found->second = -1;
    }
    for (int i = 0; i < labels; ++i)
    {
        const auto prefix = "CueLabel" + String(i);
        const auto name = values.getValue(prefix + "Text", {}).trim().toLowerCase();
        const auto id = values.getValue(prefix + "Identifier", {});
        const auto at = positions.find(id);
        if (name.isEmpty() || at == positions.end() || at->second < 0) continue;
        if (auto [found, added] = named.emplace(name, at->second); !added) found->second = -1;
    }
    return named;
}

Result suggestImportedCueFrames(const Session& session, CueWarpReview& review)
{
    const auto count = review.sections.size();
    if (review.source.frames < int64(count)) return bad("This audio is too short to divide across the song sections.");
    const auto named = readNamedWaveCues(review.audio, review.source.frames);
    std::map<String, int> uses;
    for (const auto& section : review.sections) ++uses[section.name.trim().toLowerCase()];
    std::vector<int64> anchors(count + 1, -1);
    int matched = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const auto name = review.sections[i].name.trim().toLowerCase();
        if (const auto match = named.find(name); match != named.end() && match->second >= 0 && uses[name] == 1)
        {
            anchors[i] = match->second;
            ++matched;
        }
    }
    anchors.front() = std::max<int64>(0, anchors.front());
    anchors.back() = review.source.frames;
    size_t left = 0;
    for (size_t i = 1; i <= count; ++i)
    {
        if (anchors[i] < 0) continue;
        if (anchors[i] - anchors[left] < int64(i - left))
        {
            std::fill(anchors.begin(), anchors.end(), -1);
            anchors.front() = 0;
            anchors.back() = review.source.frames;
            matched = 0;
            break;
        }
        left = i;
    }
    const ConductorMap clock(session);
    const auto at = [&](size_t i) {
        return i < count ? review.sections[i].beats.getStart() : review.sections.back().beats.getEnd();
    };
    review.boundaries = anchors;
    left = 0;
    for (size_t right = 1; right <= count; ++right)
    {
        if (anchors[right] < 0) continue;
        const auto elapsed = clock.secondsBetween(at(left), at(right));
        if (!(elapsed > 0.)) return bad("The song sections do not have increasing elapsed time.");
        const auto frames = double(anchors[right] - anchors[left]);
        for (size_t i = left + 1; i < right; ++i)
        {
            const auto share = clock.secondsBetween(at(left), at(i)) / elapsed;
            const auto proposed = anchors[left] + int64(std::llround(share * frames));
            review.boundaries[i] = jlimit(review.boundaries[i - 1] + 1, anchors[right] - int64(right - i), proposed);
        }
        left = right;
    }
    review.embeddedCueCount = matched;
    return Result::ok();
}

Result singleCueDestination(const Session& session, const String& id, CueWarpSection& target)
{
    if (auto r = validateConductor(session); r.failed()) return r;
    if (auto r = sectionMarkers::validate(session); r.failed()) return r;
    const auto marker = std::find_if(session.sections.begin(), session.sections.end(), [&](const auto& section) {
        return section.id == id;
    });
    const auto span = sectionMarkers::range(session, id).getIntersectionWith(timeline::bounds(session, false));
    if (marker == session.sections.end() || span.isEmpty())
        return bad("The placed cue's named section is outside the song or has been removed.");
    target = {id, marker->name, span};
    return Result::ok();
}

bool hasSingleCueSource(const Brief& brief, const String& id)
{
    return brief.provider == GenerationProvider::localAudio || (brief.section && brief.section->id == id) ||
           std::any_of(brief.arrangement.begin(), brief.arrangement.end(), [&](const auto& cue) {
               return cue.sectionId == id;
           });
}

Result reviewSingleCue(const Session& session, const Take& take, const String& id, CueWarpReview& review)
{
    CueWarpSection target;
    if (auto r = singleCueDestination(session, id, target); r.failed()) return r;
    if (auto r = validateArrangement(take.brief); r.failed()) return r;
    if (!hasSingleCueSource(take.brief, id)) return bad("Choose a saved take with this named cue.");
    if (auto r = inspectExcerptSource(session.folder, take, review.source); r.failed()) return r;
    review.audio = take.audio;
    review.importedSource = take.brief.provider == GenerationProvider::localAudio;
    if (review.importedSource)
    {
        // A placed single cue keeps its own receipt, even if the other song markers are removed.
        if (cueDestinations(session, take, review.sections).wasOk())
        {
            if (auto r = suggestImportedCueFrames(session, review); r.failed()) return r;
            const auto found = std::find_if(review.sections.begin(), review.sections.end(),
                                            [&](const auto& section) { return section.id == id; });
            if (found == review.sections.end()) return bad("Choose a cue inside the mapped song range.");
            const auto index = size_t(found - review.sections.begin());
            review.boundaries = {review.boundaries[index], review.boundaries[index + 1]};
        }
        else review.boundaries = {0, review.source.frames};
        review.embeddedCueCount = -1;
    }
    else if (take.brief.section)
        review.boundaries = {0, review.source.frames};
    else
    {
        if (auto r = suggestCueFrames(take.brief, review); r.failed()) return r;
        const auto& cues = take.brief.arrangement;
        const auto found = std::find_if(cues.begin(), cues.end(), [&](const auto& cue) { return cue.sectionId == id; });
        const auto index = size_t(found - cues.begin());
        review.boundaries = {review.boundaries[index], review.boundaries[index + 1]};
    }
    review.sections = {std::move(target)};
    review.replaceSingleCue = true;
    review.conductor = cueConductor(session);
    return Result::ok();
}
}

Result reviewSectionCues(const Session& session, const Take& take, CueWarpReview& output)
{
    CueWarpReview review;
    if (auto r = cueDestinations(session, take, review.sections); r.failed()) return r;
    if (auto r = inspectExcerptSource(session.folder, take, review.source); r.failed()) return r;
    review.audio = take.audio;
    review.importedSource = take.brief.provider == GenerationProvider::localAudio;
    const auto seeds = review.importedSource
        ? suggestImportedCueFrames(session, review) : suggestCueFrames(take.brief, review);
    if (seeds.failed()) return seeds;
    review.conductor = cueConductor(session);
    output = std::move(review);
    return Result::ok();
}

Result suggestCueAttacks(const File& project, const CueWarpReview& review, size_t cueIndex,
                         std::vector<CueAttackSuggestion>& output, const std::function<bool()>& cancel)
{
    const auto& edges = review.boundaries;
    if (cueIndex >= review.sections.size() || edges.size() != review.sections.size() + 1 || edges.front() < 0 ||
        std::adjacent_find(edges.begin(), edges.end(), std::greater_equal<int64>{}) != edges.end())
        return bad("Review valid source boundaries before finding attacks.");
    if (cancel && cancel()) return bad("Attack scan canceled.");

    Take take;
    take.audio = review.audio;
    take.directory = review.audio.getParentDirectory();
    ExcerptSource source;
    if (auto result = inspectExcerpt(project, take, {review.source, {edges.front(), edges.back()}}, source);
        result.failed()) return result;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(review.audio));
    if (!reader || reader->sampleRate != source.sampleRate || reader->lengthInSamples != source.frames ||
        reader->numChannels != unsigned(source.channels))
        return bad("The reviewed audio could not be read. Reopen the cue review.");

    const auto rate = source.sampleRate;
    std::vector<CueAttackSuggestion> suggestions;
    for (auto boundary : {cueIndex, cueIndex + 1})
    {
        if (boundary == 0 || boundary + 1 >= edges.size()) continue;
        const int64 anchor = edges[boundary];
        // Preserve the outer trim and leave room for both adjacent cues to remain independently editable.
        const int64 radius = std::min<int64>(std::llround(rate * .100),
                                    std::min(anchor - edges[boundary - 1], edges[boundary + 1] - anchor) / 5);
        if (radius < std::llround(rate * .008)) continue;
        const Range<int64> window{anchor - radius, anchor + radius + 1};
        std::vector<beatmap::Candidate> attacks;
        if (auto scan = beatmap::analyseSourceAttacks(*reader, window, attacks, cancel); scan.failed()) return scan;

        int64 nearest = anchor, best = radius + 1, next = std::numeric_limits<int64>::max();
        for (const auto& attack : attacks)
        {
            if (attack.strength < .35f) continue;
            const int64 frame = window.getStart() + std::llround(attack.seconds * rate);
            if (!window.contains(frame)) continue;
            const auto distance = std::abs(frame - anchor);
            if (distance < best)
            {
                if (best <= radius) next = best;
                best = distance;
                nearest = frame;
            }
            else next = std::min(next, distance);
        }
        // A very small edit is unnecessary. Similarly close hits leave the choice to a manual audition.
        if (best <= radius && best > std::llround(rate * .001) && next - best >= std::llround(rate * .012))
            suggestions.push_back({boundary, anchor, nearest});
    }
    if (cancel && cancel()) return bad("Attack scan canceled.");
    if (review.audio.getSize() != source.bytes || review.audio.getLastModificationTime() != source.modified ||
        review.audio.getFileIdentifier() != source.fileId)
        return bad("The source audio changed during the scan. Reopen the cue review.");
    output = std::move(suggestions);
    return Result::ok();
}

Result reopenSectionCues(const Session& session, const String& trackId, const String& clipId,
                         Take& original, CueWarpReview& output)
{
    const auto [t, c] = cueClip(session, trackId, clipId);
    if (t < 0) return bad("Select the original, unfrozen section-fit clip.");
    const auto& clip = session.tracks[size_t(t)].clips[size_t(c)];
    File receipt;
    const auto prior = matchingCueReceipt(session.folder, trackId, clip, receipt);
    if (!prior.isObject()) return bad("This clip's source, bounds or warp differs from its saved section fit.");
    const auto rows = prior["cueRanges"];
    const bool single = rows.size() == 1;
    if (!cueEditable(clip, single)) return bad("This clip has take lanes or source-timed edits. Open its regular clip editors.");
    File audio;
    if (auto r = projectMedia::resolvePath(session.folder, clip.file, audio); r.failed()) return r;
    Take take;
    if (!loadTake(audio.getParentDirectory(), take) || take.audio != audio || take.requestId != text(prior, "requestId"))
        return bad("The original generated take or its request metadata is unavailable.");
    CueWarpReview review;
    const auto reviewed = single ? reviewSingleCue(session, take, text(rows[0], "sectionId"), review)
                                 : reviewSectionCues(session, take, review);
    if (reviewed.failed()) return reviewed;
    if (!sameCuePosition(review.sections.front().beats.getStart(), clip.beat) ||
        !sameCuePosition(review.sections.back().beats.getEnd(), clip.beat + clip.length))
        return bad("The current sections extend outside the saved clip span. Restore its outer destination boundaries.");
    if (single && !sameMovedCueTempo(session, clip, prior))
        return bad("The moved cue has different local tempo timing. Restore its tempo or edit the clip in Warp.");
    if (rows.size() != int(review.sections.size()) || int64(prior["sourceFrames"]) != review.source.frames ||
        int64(prior["sourceBytes"]) != review.source.bytes || double(prior["sampleRate"]) != review.source.sampleRate)
        return bad("The saved section fit no longer matches the generation source.");
    review.boundaries.clear();
    review.boundaries.push_back(int64(rows[0]["firstFrame"]));
    for (size_t i = 0; i < review.sections.size(); ++i)
    {
        const auto& row = rows[int(i)];
        const auto end = int64(row["endFrame"]);
        if (text(row, "sectionId") != review.sections[i].id || int64(row["firstFrame"]) != review.boundaries.back() ||
            review.boundaries.back() < 0 || end <= review.boundaries.back() || end > review.source.frames)
            return bad("The saved cue boundaries do not match the current named sections.");
        review.boundaries.push_back(end);
    }
    const auto expected = text(prior, "sourceSHA256");
    String digest;
    if (auto r = fingerprintTake(take.audio, review.source, digest); r.failed()) return r;
    if (digest != expected) return bad("The original take's audio bytes differ from the saved fit.");
    review.scaledSuggestions = false;
    review.embeddedCueCount = -1;
    review.pitchSemitones = int(clip.elastic.pitchSemitones);
    review.clipTrimDb = clip.gain.trimDb;
    if (single)
    {
        CueEdgeFades fades;
        if (!readSingleCueFades(prior["edgeFadesMs"], fades)) return bad("The placed cue has an invalid fade receipt.");
        review.cueEdgeFades = {fades};
    }
    review.revision = CueWarpOrigin{trackId, clipId, expected, receipt, take.audio, review.source, clip.gain};
    original = std::move(take);
    output = std::move(review);
    return Result::ok();
}

String cuePitchText(int semitones)
{
    return (semitones > 0 ? "+" : "") + String(semitones) + " st";
}

String cueTrimText(float decibels)
{
    return (decibels > 0.f ? "+" : "") + String(decibels, 1) + " dB";
}

bool readCueTrim(const var& value, float& decibels)
{
    if (!value.isInt() && !value.isInt64() && !value.isDouble()) return false;
    const auto trim = double(value);
    if (!std::isfinite(trim) || trim < clipGain::minDb || trim > clipGain::maxDb) return false;
    decibels = float(trim);
    return true;
}

bool matchesCueVariant(const CueWarpReview& fitted, const Take& candidate)
{
    if (candidate.brief.provider == GenerationProvider::localAudio)
        return fitted.revision.has_value() && fitted.importedSource;
    if (fitted.replaceSingleCue)
        return fitted.revision && fitted.sections.size() == 1 &&
               hasSingleCueSource(candidate.brief, fitted.sections.front().id);
    return fitted.revision && candidate.brief.arrangement.size() == fitted.sections.size() &&
           std::equal(fitted.sections.begin(), fitted.sections.end(), candidate.brief.arrangement.begin(),
                      [](const auto& section, const auto& cue) { return section.id == cue.sectionId; });
}

Result reviewCueVariant(const Session& session, const CueWarpReview& fitted, const Take& candidate, CueWarpReview& output)
{
    if (!matchesCueVariant(fitted, candidate))
        return bad(fitted.replaceSingleCue ? "Choose a saved take with this named cue."
                                          : "Choose a saved take with the same ordered song cues.");
    Take active;
    CueWarpReview current;
    const auto& origin = *fitted.revision;
    if (auto r = reopenSectionCues(session, origin.trackId, origin.clipId, active, current); r.failed()) return r;
    if (current.revision->receipt != origin.receipt || current.revision->gain != origin.gain ||
        current.conductor != fitted.conductor || current.replaceSingleCue != fitted.replaceSingleCue ||
        current.sections.size() != fitted.sections.size() ||
        !std::equal(current.sections.begin(), current.sections.end(), fitted.sections.begin(), fitted.sections.end(),
                    [](const auto& a, const auto& b) { return a.id == b.id && a.beats == b.beats; }))
        return bad("The fitted clip or destination timing changed. Reopen its saved section fit.");
    if (candidate.audio == active.audio)
    {
        if (candidate.requestId != active.requestId) return bad("The active take identity changed.");
        current.cueOutputId = fitted.cueOutputId;
        current.cueTargetTrackId = fitted.cueTargetTrackId;
        current.cueEdgeFades = fitted.cueEdgeFades;
        if (fitted.replaceSingleCue)
        {
            current.pitchSemitones = fitted.pitchSemitones;
            current.clipTrimDb = fitted.clipTrimDb;
        }
        output = std::move(current);
        return Result::ok();
    }
    CueWarpReview alternate;
    const auto reviewed = fitted.replaceSingleCue ? reviewSingleCue(session, candidate, fitted.sections.front().id, alternate)
                                                 : reviewSectionCues(session, candidate, alternate);
    if (reviewed.failed()) return reviewed;
    if (auto r = fingerprintTake(candidate.audio, alternate.source, alternate.alternateSourceSHA256); r.failed()) return r;
    alternate.clipTrimDb = fitted.replaceSingleCue ? fitted.clipTrimDb : current.clipTrimDb;
    if (fitted.replaceSingleCue) alternate.pitchSemitones = fitted.pitchSemitones;
    alternate.cueOutputId = fitted.cueOutputId;
    alternate.cueTargetTrackId = fitted.cueTargetTrackId;
    alternate.cueEdgeFades = fitted.cueEdgeFades;
    alternate.revision = std::move(current.revision);
    output = std::move(alternate);
    return Result::ok();
}

namespace
{
Result cueChoiceRecordHash(const Session& session, const File& requested, String& hash)
{
    File actual;
    if (auto path = projectMedia::resolvePath(session.folder,
            requested.getRelativePathFrom(session.folder).replaceCharacter('\\', '/'), actual); path.failed())
        return path;
    if (actual != requested || !actual.existsAsFile())
        return bad("The saved take or placed cue receipt is no longer available.");
    const auto bytes = actual.getSize();
    const auto stamp = actual.getLastModificationTime();
    const auto identity = actual.getFileIdentifier();
    FileInputStream stream(actual);
    if (!stream.openedOk() || bytes <= 0 || stream.getTotalLength() != bytes)
        return bad("Could not read the saved cue or take receipt.");
    const auto digest = SHA256(stream, bytes).toHexString();
    if (stream.getPosition() != bytes || actual.getSize() != bytes || actual.getLastModificationTime() != stamp ||
        actual.getFileIdentifier() != identity)
        return bad("The saved cue or take receipt changed while reading it.");
    hash = digest;
    return Result::ok();
}

Result comparedTakeFrames(const ExcerptSource& source, Range<double> seconds, Range<int64>& frames)
{
    const auto start = seconds.getStart(), end = seconds.getEnd();
    const auto duration = double(source.frames) / source.sampleRate;
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0. || end > duration + 1.e-9 || start >= end)
        return bad("Choose a valid Reference In and Out range before reviewing the take.");
    const auto toFrame = [&](double at) { return std::min(source.frames, int64(std::llround(at * source.sampleRate))); };
    frames = {toFrame(start), toFrame(end)};
    return frames.isEmpty() ? bad("The Reference range is shorter than one source frame.") : Result::ok();
}
}

bool ComparedTake::filesMatch() const
{
    const auto record = audio.getSiblingFile("take.json");
    return audio.existsAsFile() && !audio.isSymbolicLink() && audio.getSize() == source.bytes &&
           audio.getLastModificationTime() == source.modified && audio.getFileIdentifier() == source.fileId &&
           record.existsAsFile() && !record.isSymbolicLink() && record.getSize() == recordBytes &&
           record.getLastModificationTime() == recordModified && record.getFileIdentifier() == recordFileId;
}

Result captureComparedTake(const Session& session, const Take& take, ComparedTake& output, Take* authenticated)
{
    ComparedTake choice;
    choice.audio = take.audio;
    choice.requestId = take.requestId;
    if (auto result = inspectExcerptSource(session.folder, take, choice.source); result.failed()) return result;
    const auto record = take.directory.getChildFile("take.json");
    choice.recordBytes = record.getSize();
    choice.recordModified = record.getLastModificationTime();
    choice.recordFileId = record.getFileIdentifier();
    if (auto result = cueChoiceRecordHash(session, record, choice.takeRecordSHA256); result.failed()) return result;
    Take saved;
    if (!loadTake(take.directory, saved) || saved.audio != take.audio || saved.requestId != take.requestId ||
        !choice.filesMatch())
        return bad("The saved take changed. Reopen the take library and compare it again.");
    choice.label = saved.brief.title.isNotEmpty() ? saved.brief.title : String("Untitled take");
    if (saved.outputCount > 1) choice.label += " / " + String(saved.outputOrdinal);
    if (auto result = fingerprintTake(take.audio, choice.source, choice.audioSHA256); result.failed()) return result;
    if (saved.brief.provider == GenerationProvider::localAudio && saved.requestId != "local-" + choice.audioSHA256)
        return bad("The original imported audio has changed. Import the source again.");
    if (!choice.filesMatch()) return bad("The saved take changed while preparing the comparison.");
    output = std::move(choice);
    if (authenticated) *authenticated = std::move(saved);
    return Result::ok();
}

Result prepareTimelineLayer(const File& project, Take& take, ComparedTake& source)
{
    Session context;
    context.folder = project;
    Take current;
    if (auto result = captureComparedTake(context, take, source, &current); result.failed()) return result;
    const auto delivery = JSON::parse(source.audio.getSiblingFile("take.json"))["audioDelivery"];
    if (const auto digest = text(delivery, "sha256"); digest.isNotEmpty() &&
        (digest != source.audioSHA256 || int64(delivery["bytes"]) != source.source.bytes))
        return bad("The audio does not match its original saved delivery.");
    if (!source.filesMatch()) return bad("The saved take changed while preparing its placement.");
    current.duration = double(source.source.frames) / source.source.sampleRate;
    take = std::move(current);
    return Result::ok();
}

namespace
{
constexpr auto partDraftFormat = "Undercut instrument part fit draft";
bool fullDigest(const String& hash) { return hash.length() == 64 && hash.containsOnly("0123456789abcdef"); }

String partDraftTiming(const Session& session, const InstrumentPartTarget& target)
{
    MemoryOutputStream identity;
    identity.writeInt(int(target.role));
    identity.writeInt(int(target.scope));
    identity.writeString(target.timing.id);
    if (target.fitClip)
    {
        identity.writeString(target.fitClip->trackId);
        identity.writeString(target.fitClip->clipId);
    }
    const ConductorMap clock(session);
    const auto time = target.timing;
    for (double at = time.startBeat; at < time.endBeat;)
    {
        const auto next = std::min(time.endBeat, clock.nextTempoBeat(at));
        identity.writeDouble(at);
        identity.writeDouble(next);
        identity.writeDouble(clock.tempoAt(at));
        identity.writeDouble(clock.tempoBefore(next));
        identity.writeBool(clock.isRampingAt(at));
        at = next;
    }
    return SHA256(identity.getData(), identity.getDataSize()).toHexString();
}

String portablePartDraftTiming(const Session& session, const InstrumentPartTarget& target)
{
    // Round the stored inputs before deriving the span and its tempo endpoints.
    const auto saved = [](double value) { return double(JSON::fromString(savedPartNumber(value))); };
    Session timing;
    timing.bpm = saved(session.bpm);
    timing.initialNumerator = session.initialNumerator;
    timing.initialDenominator = session.initialDenominator;
    timing.bars = session.bars;
    timing.songStart = saved(session.songStart);
    timing.songEnd = saved(session.songEnd);
    timing.loopStart = saved(session.loopStart);
    timing.loopEnd = saved(session.loopEnd);
    timing.tempos = session.tempos;
    for (auto& point : timing.tempos)
    {
        point.beat = saved(point.beat);
        point.bpm = saved(point.bpm);
        point.incomingBpm = saved(point.incomingBpm);
    }
    timing.meters = session.meters;
    for (auto& meter : timing.meters) meter.precedingBarBeats = saved(meter.precedingBarBeats);
    timing.sections = session.sections;
    for (auto& section : timing.sections) section.beat = saved(section.beat);
    if (target.fitClip)
    {
        const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& item) {
            return item.id == target.fitClip->trackId;
        });
        if (track == session.tracks.end()) return {};
        const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& item) {
            return item.id == target.fitClip->clipId;
        });
        if (clip == track->clips.end()) return {};
        Track reference;
        reference.id = track->id;
        reference.type = track->type;
        Clip shape;
        shape.id = clip->id;
        shape.name = clip->name;
        shape.beat = saved(clip->beat);
        shape.length = saved(clip->length);
        reference.clips.push_back(std::move(shape));
        timing.tracks.push_back(std::move(reference));
    }
    InstrumentPartTarget onDisk;
    if (refreshInstrumentPartFitTarget(timing, target, onDisk).failed()) return {};
    return partDraftTiming(timing, onDisk);
}

struct PartDraftRecord
{
    PartFitDraft summary;
    String request, timing, portableTiming, track, section;
    std::optional<InstrumentPartScope> scope;
    std::optional<PartFitClipRange> clip;
    std::optional<Range<double>> savedRange;
    TakeExcerpt excerpt;
};

Result decodePartDraftRecord(const var& v, const File& file, PartDraftRecord& output)
{
    const auto id = text(v, "id");
    const auto version = int(v["version"]);
    if (text(v, "format") != partDraftFormat || !v["version"].isInt() || version < 1 || version > 5 ||
        !v["id"].isString() || id.length() != 32 || !id.containsOnly("0123456789abcdef") ||
        (file != File{} && id != file.getFileNameWithoutExtension()))
        return bad("The saved part fit has an unknown format.");
    PartDraftRecord draft;
    draft.summary = {file, text(v, "name"), text(v, "source"), text(v, "sourceSHA256"),
                     Time::fromISO8601(text(v, "created")), int64(v["sourceBytes"]), text(v, "takeRecordSHA256")};
    if (v.hasProperty("takeRecordSHA256") && (!v["takeRecordSHA256"].isString() || !fullDigest(draft.summary.takeRecordSHA256)))
        return bad("The saved part fit has an invalid take record checksum.");
    draft.request = text(v, "requestId");
    draft.timing = text(v, "timingSHA256");
    draft.portableTiming = text(v, "portableTimingSHA256");
    if (v.hasProperty("portableTimingSHA256") &&
        (!v["portableTimingSHA256"].isString() || !fullDigest(draft.portableTiming)))
        return bad("The saved fit has an invalid portable timing checksum.");
    draft.track = text(v, "destinationTrack");
    if (version >= 2)
    {
        const auto scope = int(v["fitScope"]);
        draft.section = text(v, "fitSection");
        if (!v["fitScope"].isInt() || scope < int(InstrumentPartScope::song) || scope > int(InstrumentPartScope::section) ||
            !v["fitSection"].isString() || draft.section.length() > 128 || draft.section.containsAnyOf("\r\n\t") ||
            ((scope == int(InstrumentPartScope::section)) != draft.section.isNotEmpty()))
            return bad("The saved part fit has an invalid project range.");
        draft.scope = InstrumentPartScope(scope);
    }
    if (version >= 3)
    {
        float trim = 0.f;
        if (!readCueTrim(v["clipTrimDb"], trim)) return bad("The saved part fit has an invalid clip level.");
        draft.excerpt.clipTrimDb = trim;
    }
    if (version == 5)
    {
        CueEdgeFades fades;
        if (!v["edgeFadesMs"].isArray() || !readSingleCueFades(v["edgeFadesMs"], fades))
            return bad("The saved part fit has invalid edge fades.");
        draft.excerpt.edgeFades = fades;
    }
    if (version == 4 || (version == 5 && (v.hasProperty("fitClipTrack") || v.hasProperty("fitClipId"))))
    {
        const PartFitClipRange clip{text(v, "fitClipTrack"), text(v, "fitClipId")};
        if (draft.scope != InstrumentPartScope::loop || !v["fitClipTrack"].isString() || !v["fitClipId"].isString() ||
            !validPartFitClip(clip)) return bad("The saved part fit has an invalid reference clip.");
        draft.clip = clip;
    }
    const auto sourceParts = StringArray::fromTokens(draft.summary.source, "/", "");
    const auto integer = [](const var& value) { return value.isInt() || value.isInt64(); };
    const auto numeric = [&](const var& value) { return value.isDouble() || integer(value); };
    if (v.hasProperty("fitStartBeat") || v.hasProperty("fitEndBeat"))
    {
        const auto start = double(v["fitStartBeat"]), end = double(v["fitEndBeat"]);
        if (!numeric(v["fitStartBeat"]) || !numeric(v["fitEndBeat"]) || !std::isfinite(start) || !std::isfinite(end) ||
            start < 0. || end <= start || end > maxProjectQuarterNotes)
            return bad("The saved part fit has an invalid stored range.");
        draft.savedRange = Range<double>{start, end};
    }
    const auto first = int64(v["firstFrame"]), end = int64(v["endFrame"]), total = int64(v["sourceFrames"]);
    const auto rate = double(v["sourceRate"]);
    if (draft.summary.name.trim().isEmpty() || draft.summary.name.length() > 80 || draft.summary.name.containsAnyOf("\r\n\t") ||
        draft.summary.created.toMilliseconds() <= 0 || !projectMedia::portablePath(draft.summary.source) ||
        sourceParts.size() != 4 || sourceParts[0] != "Sources" || sourceParts[1] != "Generations" ||
        sourceParts[2].startsWithChar('.') || (sourceParts[3] != "source.wav" && sourceParts[3] != "source.mp3") ||
        !fullDigest(draft.summary.sourceSHA256) || !fullDigest(draft.timing) || !integer(v["sourceBytes"]) ||
        draft.summary.sourceBytes <= 0 || draft.summary.sourceBytes > maximumResponse ||
        !v["requestId"].isString() || draft.request.length() > 128 || !v["destinationTrack"].isString() ||
        (draft.track.isNotEmpty() && (!projectMedia::portablePath(draft.track) || draft.track.containsChar('/'))) ||
        !integer(v["firstFrame"]) || !integer(v["endFrame"]) || !integer(v["sourceFrames"]) || first < 0 ||
        end <= first || end > total || !numeric(v["sourceRate"]) || !(rate >= 4000. && rate <= 768000.) ||
        !v["channels"].isInt() || (int(v["channels"]) != 1 && int(v["channels"]) != 2) ||
        !numeric(v["pitchSemitones"]) || validateTakeFitPitch(double(v["pitchSemitones"])).failed())
        return bad("The saved part fit has invalid source, trim or timing information.");
    draft.excerpt.source.frames = total;
    draft.excerpt.source.sampleRate = rate;
    draft.excerpt.source.channels = int(v["channels"]);
    draft.excerpt.source.bytes = draft.summary.sourceBytes;
    draft.excerpt.frames = {first, end};
    draft.excerpt.pitchSemitones = double(v["pitchSemitones"]);
    const auto list = v["anchors"];
    const auto* anchors = list.getArray();
    if (!anchors || size_t(anchors->size()) > maxTakeFitAnchors) return bad("The saved part fit has invalid beat anchors.");
    auto prevFrame = first;
    double prevBeat = -1.;
    for (const auto& row : *anchors)
    {
        const auto frame = int64(row["frame"]);
        const auto beat = double(row["beat"]);
        if (!integer(row["frame"]) || frame <= prevFrame || frame >= end || !numeric(row["beat"]) ||
            !std::isfinite(beat) || beat <= prevBeat || beat < 0. || beat > maxProjectQuarterNotes ||
            (draft.savedRange && (beat <= draft.savedRange->getStart() || beat >= draft.savedRange->getEnd())))
            return bad("The saved part fit anchors must increase in both source and project time.");
        draft.excerpt.fitAnchors.push_back({frame, beat});
        prevFrame = frame;
        prevBeat = beat;
    }
    output = std::move(draft);
    return Result::ok();
}

Result readPartDraftRecord(const File& project, const File& file, PartDraftRecord& output)
{
    const auto path = file.getRelativePathFrom(project).replaceCharacter('\\', '/');
    const auto id = file.getFileNameWithoutExtension();
    if (id.length() != 32 || !id.containsOnly("0123456789abcdef") ||
        path != String(partFitDraftsFolder) + "/" + id + ".json")
        return bad("Choose a saved part fit from this project.");
    File safe;
    if (auto resolved = projectMedia::resolvePath(project, path, safe); resolved.failed()) return resolved;
    if (!safe.existsAsFile() || safe.getSize() <= 0 || safe.getSize() > 65536)
        return bad("The saved part fit is unavailable.");
    return decodePartDraftRecord(JSON::parse(safe), safe, output);
}
} // namespace

namespace
{
String partFitRecipeId(const var& document)
{
    const auto content = JSON::toString(document, true, 17);
    return SHA256(content.toRawUTF8(), content.getNumBytesAsUTF8()).toHexString().substring(0, 32);
}

Result buildPartFitRecord(const Session& session, const ReviewedInstrumentPart& review, const String& trackId,
                         const String& name, bool embedded, var& document, PartFitDraft& saved, ComparedTake& identity)
{
    const auto label = name.trim();
    if (label.isEmpty() || label.length() > 80 || label.containsAnyOf("\r\n\t"))
        return bad("Enter a fit draft name of up to 80 characters.");
    if (trackId.isNotEmpty() && (!projectMedia::portablePath(trackId) || trackId.containsChar('/') ||
        std::none_of(session.tracks.begin(), session.tracks.end(), [&](const auto& track) {
            return track.id == trackId && track.type == "audio" && !track.freeze;
        }))) return bad("Choose an audio destination before saving the part fit.");
    Take take;
    if (auto found = captureComparedTake(session, review.take, identity, &take); found.failed()) return found;
    ExcerptSource source;
    if (auto checked = inspectExcerpt(session.folder, take, review.excerpt, source); checked.failed()) return checked;
    if (source.bytes > maximumResponse || take.requestId.length() > 128)
        return bad("The saved take exceeds the fit draft limits.");
    Range<double> beats;
    if (auto checked = instrumentPartBounds(session, take.brief, beats, &review.target); checked.failed()) return checked;
    if (auto checked = validateTakeFitPitch(review.excerpt.pitchSemitones); checked.failed()) return checked;
    if (auto checked = validateTakeFitAnchors(session, beats, review.excerpt); checked.failed()) return checked;
    const auto trim = review.excerpt.clipTrimDb.value_or(0.f);
    float checkedTrim = 0.f;
    if (!readCueTrim(double(trim), checkedTrim)) return bad("The clip level must be between -96 and +24 dB.");
    if (review.excerpt.edgeFades && !validEdgeFades(*review.excerpt.edgeFades))
        return bad("Choose a valid fitted clip fade duration.");
    auto created = embedded ? Time::fromISO8601(take.created) : Time::getCurrentTime();
    if (created.toMilliseconds() <= 0) created = source.modified;
    saved = {{}, label, take.audio.getRelativePathFrom(session.folder).replaceCharacter('\\', '/'), identity.audioSHA256,
             created, source.bytes, embedded ? identity.takeRecordSHA256 : String{}};
    document = obj();
    set(document, "format", partDraftFormat);
    const auto& submitted = take.brief.instrumentPart;
    const auto differentRange = !submitted || review.target.scope != submitted->scope ||
                                review.target.timing.id != submitted->timing.id ||
                                !(review.target.fitClip == submitted->fitClip);
    const bool hasFades = review.excerpt.edgeFades && (embedded || *review.excerpt.edgeFades != CueEdgeFades{});
    const auto version = hasFades ? 5 : review.target.fitClip ? 4 : trim != 0.f ? 3 : (differentRange || embedded) ? 2 : 1;
    set(document, "version", version);
    if (version >= 2)
    {
        set(document, "fitScope", int(review.target.scope));
        set(document, "fitSection", review.target.timing.id);
    }
    if (version >= 3) set(document, "clipTrimDb", double(trim));
    if (hasFades)
        set(document, "edgeFadesMs", Array<var>{review.excerpt.edgeFades->inMs, review.excerpt.edgeFades->outMs});
    if (review.target.fitClip)
    {
        set(document, "fitClipTrack", review.target.fitClip->trackId);
        set(document, "fitClipId", review.target.fitClip->clipId);
    }
    set(document, "name", saved.name);
    set(document, "created", saved.created.toISO8601(true));
    set(document, "source", saved.source);
    set(document, "sourceSHA256", saved.sourceSHA256);
    if (embedded) set(document, "takeRecordSHA256", saved.takeRecordSHA256);
    set(document, "sourceBytes", source.bytes);
    set(document, "sourceFrames", source.frames);
    set(document, "sourceRate", source.sampleRate);
    set(document, "channels", source.channels);
    set(document, "firstFrame", review.excerpt.frames.getStart());
    set(document, "endFrame", review.excerpt.frames.getEnd());
    set(document, "pitchSemitones", review.excerpt.pitchSemitones);
    set(document, "requestId", take.requestId);
    set(document, "destinationTrack", trackId);
    set(document, "timingSHA256", partDraftTiming(session, review.target));
    if (const auto portableTiming = portablePartDraftTiming(session, review.target); portableTiming.isNotEmpty())
        set(document, "portableTimingSHA256", portableTiming);
    set(document, "fitStartBeat", beats.getStart());
    set(document, "fitEndBeat", beats.getEnd());
    Array<var> anchors;
    for (auto anchor : review.excerpt.fitAnchors)
    {
        auto row = obj();
        set(row, "frame", anchor.sourceFrame);
        set(row, "beat", anchor.projectBeat);
        anchors.add(row);
    }
    set(document, "anchors", anchors);
    set(document, "id", embedded ? partFitRecipeId(document) : Uuid().toString());
    return identity.filesMatch() ? Result::ok() : bad("The take changed while saving the fit.");
}

Result decodeFitRecipe(const var& recipe, PartDraftRecord& draft)
{
    if (auto result = decodePartDraftRecord(recipe, {}, draft); result.failed()) return result;
    if (!draft.savedRange || draft.summary.takeRecordSHA256.isEmpty())
        return bad("The audition's fit recipe is missing its original take identity or range.");
    auto content = recipe.clone();
    content.getDynamicObject()->removeProperty("id");
    return text(recipe, "id") == partFitRecipeId(content) ? Result::ok() : bad("The audition's fit recipe changed on disk.");
}
}

Result capturePartFitRecipe(const Session& session, const ReviewedInstrumentPart& review, const String& trackId, var& recipe)
{
    PartFitDraft draft;
    ComparedTake identity;
    auto title = review.take.brief.title.replaceCharacters("\r\n\t", "   ").trim().substring(0, 80);
    return buildPartFitRecord(session, review, trackId, title.isEmpty() ? String("Reviewed fit") : title,
                              true, recipe, draft, identity);
}

Result describePartFitRecipe(const var& recipe, PartFitDraft& output)
{
    PartDraftRecord draft;
    if (auto result = decodeFitRecipe(recipe, draft); result.failed()) return result;
    output = std::move(draft.summary);
    return Result::ok();
}

Result savePartFitDraft(const Session& session, const ReviewedInstrumentPart& review, const String& trackId,
                        const String& name, PartFitDraft& output)
{
    PartFitDraft saved;
    ComparedTake identity;
    var document;
    if (auto result = buildPartFitRecord(session, review, trackId, name, false, document, saved, identity); result.failed())
        return result;
    const auto relative = String(partFitDraftsFolder) + "/" + text(document, "id") + ".json";
    File file;
    if (auto resolved = projectMedia::resolvePath(session.folder, relative, file); resolved.failed()) return resolved;
    if (auto made = file.getParentDirectory().createDirectory(); made.failed()) return made;
    if (auto resolved = projectMedia::resolvePath(session.folder, relative, file); resolved.failed()) return resolved;
    TemporaryFile pending(file, TemporaryFile::useHiddenFile);
    if (!pending.getFile().replaceWithText(JSON::toString(document, false, 17)) ||
        !identity.filesMatch() || !publishNewFile(pending.getFile(), file))
        return bad("Could not publish the fit draft. The take may have changed.");
    saved.file = file;
    output = std::move(saved);
    return Result::ok();
}

Result readPartFitDraft(const File& project, const File& file, PartFitDraft& output)
{
    PartDraftRecord draft;
    if (auto read = readPartDraftRecord(project, file, draft); read.failed()) return read;
    output = std::move(draft.summary);
    return Result::ok();
}

std::vector<PartFitDraft> partFitDrafts(const File& project)
{
    std::vector<PartFitDraft> found;
    File folder;
    if (projectMedia::resolvePath(project, partFitDraftsFolder, folder).failed()) return found;
    for (const auto& file : folder.findChildFiles(File::findFiles, false, "*.json"))
    {
        PartFitDraft draft;
        if (readPartFitDraft(project, file, draft).wasOk()) found.push_back(std::move(draft));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.created != b.created ? a.created > b.created : a.file.getFileName() < b.file.getFileName();
    });
    return found;
}

namespace
{
Result verifyPartFitSource(const Session& session, PartDraftRecord& draft, Take& take, ComparedTake* verified = nullptr)
{
    Clip original;
    original.file = draft.summary.source;
    if (auto found = readPlacedTakeSource(session.folder, original, take); found.failed()) return found;
    if (!reviewedFitRole(take.brief) || (!take.brief.instrumentPart && !draft.scope) ||
        take.requestId != draft.request)
        return bad("The original take no longer matches this fit draft.");
    ComparedTake identity;
    if (auto found = captureComparedTake(session, take, identity, &take); found.failed()) return found;
    auto& source = identity.source;
    const auto& pinned = draft.excerpt.source;
    if (identity.audioSHA256 != draft.summary.sourceSHA256 || source.frames != pinned.frames ||
        source.sampleRate != pinned.sampleRate || source.channels != pinned.channels || source.bytes != pinned.bytes)
        return bad("The original audio changed since this fit was saved.");
    if (draft.summary.takeRecordSHA256.isNotEmpty() && identity.takeRecordSHA256 != draft.summary.takeRecordSHA256)
        return bad("The original take record changed since this fit was saved.");
    draft.excerpt.source = source;
    if (verified) *verified = std::move(identity);
    return Result::ok();
}

Result readVerifiedPartFit(const Session& session, const File& file, PartDraftRecord& draft, Take& take)
{
    if (auto read = readPartDraftRecord(session.folder, file, draft); read.failed()) return read;
    return verifyPartFitSource(session, draft, take);
}

Range<double> fitBeats(const InstrumentPartTarget& target) { return {target.timing.startBeat, target.timing.endBeat}; }

InstrumentPartTarget originalFitTarget(const Brief& brief)
{
    return brief.instrumentPart.value_or(InstrumentPartTarget{reviewedFitRole(brief).value_or(InstrumentRole::importedAudio)});
}

Result exactPartDraftTarget(const Session& session, const PartDraftRecord& draft, const InstrumentPartTarget& requested,
                           InstrumentPartTarget& target)
{
    auto choice = requested;
    if (draft.scope)
    {
        choice.scope = *draft.scope;
        choice.timing.id = draft.section;
    }
    choice.fitClip = draft.clip;
    const auto hint = draft.summary.file == File{} ? "" : " Choose Reuse saved part fit to pick a new range.";
    if (auto resolved = refreshInstrumentPartFitTarget(session, choice, target); resolved.failed())
        return bad(resolved.getErrorMessage() + hint);
    const auto exact = partDraftTiming(session, target) == draft.timing &&
                       (!draft.savedRange || *draft.savedRange == fitBeats(target));
    if (!exact && (draft.portableTiming.isEmpty() || portablePartDraftTiming(session, target) != draft.portableTiming))
        return bad(String("The saved fit's tempo or range changed.") + hint);
    return Result::ok();
}

Result openVerifiedPartFit(const Session& session, PartDraftRecord draft, Take take,
                           ReviewedInstrumentPart& output, String& trackId)
{
    InstrumentPartTarget target;
    if (auto checked = exactPartDraftTarget(session, draft, originalFitTarget(take.brief), target); checked.failed()) return checked;
    if (auto checked = validateTakeFitAnchors(session, fitBeats(target), draft.excerpt); checked.failed())
        return checked;
    output = {std::move(take), std::move(target), std::move(draft.excerpt)};
    trackId = std::move(draft.track);
    return Result::ok();
}
}

Result openPartFitDraft(const Session& session, const File& file, ReviewedInstrumentPart& output, String& trackId)
{
    PartDraftRecord draft;
    Take take;
    if (auto read = readVerifiedPartFit(session, file, draft, take); read.failed()) return read;
    return openVerifiedPartFit(session, std::move(draft), std::move(take), output, trackId);
}

Result restorePartFitRecipe(const Session& session, const var& recipe, RestoredPartFitRecipe& output)
{
    RestoredPartFitRecipe restored;
    PartDraftRecord draft;
    Take take;
    if (auto result = decodeFitRecipe(recipe, draft); result.failed()) return result;
    if (auto result = verifyPartFitSource(session, draft, take, &restored.identity); result.failed()) return result;
    InstrumentPartTarget target;
    auto timing = exactPartDraftTarget(session, draft, originalFitTarget(take.brief), target);
    if (timing.wasOk()) timing = validateTakeFitAnchors(session, fitBeats(target), draft.excerpt);
    if (timing.wasOk()) restored.exactTarget = std::move(target);
    else restored.timingIssue = timing.getErrorMessage();
    restored.source = {std::move(take), std::move(draft.excerpt), draft.savedRange};
    restored.destinationTrack = std::move(draft.track);
    output = std::move(restored);
    return Result::ok();
}

Result readPartFitForReuse(const Session& session, const File& file, ReusablePartFit& output)
{
    PartDraftRecord draft;
    Take take;
    if (auto read = readVerifiedPartFit(session, file, draft, take); read.failed()) return read;
    auto anchorRange = draft.savedRange;
    if (!anchorRange && !draft.excerpt.fitAnchors.empty())
    {
        const auto requested = originalFitTarget(take.brief);
        InstrumentPartTarget current;
        if (exactPartDraftTarget(session, draft, requested, current).wasOk()) anchorRange = fitBeats(current);
        else if (partDraftTiming(session, requested) == draft.timing) anchorRange = fitBeats(requested);
    }
    output = {std::move(take), std::move(draft.excerpt), anchorRange};
    return Result::ok();
}

Result retargetPartFit(const Session& session, const ReusablePartFit& input, const InstrumentPartTarget& selected,
                        bool keepAnchors, ReviewedInstrumentPart& output)
{
    Range<double> destination;
    if (auto checked = instrumentPartBounds(session, input.take.brief, destination, &selected); checked.failed()) return checked;
    auto excerpt = input.excerpt;
    if (!keepAnchors) excerpt.fitAnchors.clear();
    if (!excerpt.fitAnchors.empty())
    {
        if (!input.anchorRange) return bad("The old range is unavailable. Refit the audio and add new beat anchors.");
        const auto offset = destination.getStart() - input.anchorRange->getStart();
        for (auto& anchor : excerpt.fitAnchors) anchor.projectBeat += offset;
        if (auto checked = validateTakeFitAnchors(session, destination, excerpt); checked.failed())
            return bad("The beat anchors do not fit this range. Choose a longer range or refit without them.");
    }
    output = {input.take, selected, std::move(excerpt)};
    return Result::ok();
}

namespace
{
constexpr auto takeManifest = "Portable take.json";
constexpr uint64 maxPortableTakeMetadata = 1024 * 1024;

std::filesystem::path nativeTakePath(const File& file)
{
    return std::filesystem::u8path(file.getFullPathName().toRawUTF8());
}

bool takeDigest(const String& value) { return value.length() == 64 && value.containsOnly("0123456789abcdef"); }

Result transferDirectory(const File& parent, Scratch& pending)
{
    const auto folder = parent.getChildFile(".undercut-take-" + Uuid().toString());
    if (folder.exists() || folder.isSymbolicLink()) return bad("Could not reserve temporary space for the take.");
    if (auto result = folder.createDirectory(); result.failed()) return result;
    pending.folder = folder;
    return Result::ok();
}

undercut::pack::Progress takeProgress(const std::function<bool()>& cancel)
{
    return [cancel](uint64_t, uint64_t, const std::string&) { return !cancel || !cancel(); };
}

Brief portableTakeBrief(const Brief& source, const String& recordSHA)
{
    auto brief = cleanBrief(source, {});
    brief.section.reset();
    brief.instrumentPart.reset();
    brief.partScore.reset();
    brief.images.clear();
    brief.audioReference.reset();
    brief.alternate.reset();
    brief.rhythmGuide.measurement.reset();
    brief.harmonyGuide.evidence = var{};
    for (size_t i = 0; i < brief.arrangement.size(); ++i)
        brief.arrangement[i].sectionId = "take-" + recordSHA.substring(0, 32) + "-" + String(i + 1);
    return brief;
}

var portableTakeRecord(const Take& take, const var& original, const ExcerptSource& source, const String& sha,
                       const String& recordSHA)
{
    const auto provenance = original["portableOrigin"];
    const bool reexport = takeDigest(text(provenance, "recordSHA256")) && text(provenance, "audioSHA256") == sha;
    const auto originalRecord = reexport ? text(provenance, "recordSHA256") : recordSHA;
    auto value = obj();
    set(value, "format", portableTakeFormat);
    set(value, "version", 1);
    set(value, "provider", providerLabel(take.brief.provider));
    set(value, "model", safeLine(text(original, "model"), {}, 160));
    set(value, "brief", redactDraft(encode(portableTakeBrief(take.brief, originalRecord)), {}));
    const auto request = safeLine(take.requestId, {}, 128);
    set(value, "requestId", projectMedia::portablePath(request) && !request.containsChar('/') ? request
                                      : "portable-source-" + originalRecord.substring(0, 32));
    set(value, "created", safeLine(take.created, {}, 40));
    set(value, "returnedText", scrub(take.returnedText, {}).substring(0, maxBriefCharacters));
    set(value, "outputOrdinal", take.outputOrdinal);
    set(value, "outputCount", take.outputCount);
    set(value, "audio", take.audio.getFileName());
    set(value, "duration", source.frames / source.sampleRate);
    set(value, "sourceStatus", "ready");
    set(value, "rejected", false);
    auto origin = obj();
    set(origin, "recordSHA256", originalRecord);
    set(origin, "audioSHA256", sha);
    const auto role = take.brief.instrumentPart ? instrumentRoleName(take.brief.instrumentPart->role)
                                               : safeLine(text(provenance, "instrumentRole"), {}, 40);
    if (role.isNotEmpty()) set(origin, "instrumentRole", role);
    set(value, "portableOrigin", origin);
    auto delivery = obj();
    set(delivery, "sha256", sha);
    set(delivery, "bytes", source.bytes);
    set(delivery, "sampleRate", source.sampleRate);
    set(delivery, "frames", source.frames);
    set(delivery, "channels", source.channels);
    set(delivery, "seconds", source.frames / source.sampleRate);
    set(value, "audioDelivery", delivery);
    return value;
}

Result copyTakeInput(const File& original, const File& destination, int64 maximumBytes,
                     const std::function<bool()>& cancel)
{
    const auto modified = original.getLastModificationTime();
    const auto fileId = original.getFileIdentifier();
    FileInputStream input(original);
    const auto size = input.getTotalLength();
    if (!input.openedOk() || size <= 0 || size > maximumBytes)
        return bad("Choose a readable take file within the supported size limit.");
    FileOutputStream output(destination);
    if (!output.openedOk()) return output.getStatus();
    std::array<char, 65536> bytes{};
    for (int64 remaining = size; remaining > 0;)
    {
        if (cancel && cancel()) return bad("Take transfer canceled.");
        const auto count = int(std::min(remaining, int64(bytes.size())));
        if (input.read(bytes.data(), count) != count || !output.write(bytes.data(), size_t(count)))
            return bad("Could not copy the take to the project.");
        remaining -= count;
    }
    if (original.getSize() != size || original.getLastModificationTime() != modified ||
        original.getFileIdentifier() != fileId || original.isSymbolicLink())
        return bad("The take file changed while importing it. Choose it again.");
    output.flush();
    return output.getStatus();
}

constexpr auto importLibraryPath = "Sources/Generations";
Result prepareLibrary(const File& project, File& root)
{
    if (auto result = projectMedia::resolvePath(project, importLibraryPath, root); result.failed()) return result;
    if (auto result = root.createDirectory(); result.failed()) return result;
    return projectMedia::resolvePath(project, importLibraryPath, root);
}

Result publishLibraryTake(const File& project, const File& staged, const Take& take, const String& sha,
                          Take& output, bool& added, const std::function<bool()>& cancel)
{
    Take ready;
    if (!loadTake(staged, ready) || ready.audio != take.audio || ready.requestId != take.requestId ||
        ready.brief.provider != take.brief.provider)
        return bad("The imported take could not be reopened.");
    const auto local = take.brief.provider == GenerationProvider::localAudio;
    String name;
    if (local)
        name = "imported-" + sha;
    else
    {
        const auto original = JSON::parse(staged.getChildFile("take.json"));
        const auto identity = text(original, "model") + "\n" + take.requestId + "\n" + String(take.outputOrdinal) + "\n" + sha;
        name = "portable-" + SHA256(identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
    }
    File destination;
    const auto relative = String(importLibraryPath) + "/" + name;
    if (auto result = projectMedia::resolvePath(project, relative, destination); result.failed()) return result;
    if (cancel && cancel()) return bad("Take transfer canceled.");
    if (publishNewFile(staged, destination)) added = true;
    else if (!destination.isDirectory() || destination.isSymbolicLink())
        return bad("Could not add the imported take to this project.");
    Take result;
    File record, file;
    if (auto checked = projectMedia::resolvePath(project, relative + "/take.json", record); checked.failed()) return checked;
    if (auto checked = projectMedia::resolvePath(project, relative + "/" + take.audio.getFileName(), file); checked.failed())
        return checked;
    if (!loadTake(destination, result) || result.audio != file || result.requestId != take.requestId ||
        result.brief.provider != take.brief.provider || result.outputOrdinal != take.outputOrdinal ||
        (!added && SHA256(file).toHexString() != sha))
        return bad("An existing library copy is unavailable or has changed.");
    if (auto status = readTakeShortlist(project, destination.getChildFile(takeShortlistFilename), result.shortlisted); status.failed())
        return status;
    output = std::move(result);
    return Result::ok();
}
} // namespace

Result importAudioTake(const File& project, const File& original, Take& output, bool& added,
                       const std::function<bool()>& cancel)
{
    added = false;
    if (!original.hasFileExtension("wav;mp3") || !original.existsAsFile() || original.isSymbolicLink())
        return bad("Choose an original WAV or MP3 file to add to the take library.");
    if (original.getSize() > maximumResponse)
        return bad("The take library accepts audio files up to 192 MiB.");
    try
    {
        File root;
        if (auto result = prepareLibrary(project, root); result.failed()) return result;
        Scratch staged;
        if (auto result = transferDirectory(root, staged); result.failed()) return result;
        Take take;
        take.brief.provider = GenerationProvider::localAudio;
        take.brief.title = safeLine(original.getFileNameWithoutExtension(), {}, 120);
        if (take.brief.title.isEmpty()) take.brief.title = "Imported audio";
        take.brief.outputFormat = original.hasFileExtension("mp3") ? OutputFormat::mp3 : OutputFormat::wav;
        take.audio = staged.folder.getChildFile("source" + original.getFileExtension().toLowerCase());
        if (auto result = copyTakeInput(original, take.audio, maximumResponse, cancel); result.failed()) return result;
        const auto container = takeContainer(take.audio);
        if (container != (take.brief.outputFormat == OutputFormat::wav ? TakeContainer::wave : TakeContainer::mp3))
            return bad("The file is incomplete or its audio format does not match its extension.");
        ExcerptSource source;
        source.bytes = take.audio.getSize();
        if (!decodeSourceInfo(take.audio, source) || source.channels < 1 || source.channels > 2 ||
            source.sampleRate < 4000. || source.sampleRate > 768000.)
            return bad("Choose a readable mono or stereo WAV or MP3.");
        const auto sha = SHA256(take.audio).toHexString();
        take.requestId = "local-" + sha;
        take.created = Time::getCurrentTime().toISO8601(true);
        auto origin = obj();
        set(origin, "model", localModel);
        const auto record = portableTakeRecord(take, origin, source, sha, sha);
        if (!staged.folder.getChildFile("take.json").replaceWithText(JSON::toString(record, false, 17)))
            return bad("Could not write the imported audio receipt.");
        return publishLibraryTake(project, staged.folder, take, sha, output, added, cancel);
    }
    catch (const std::exception& error) { return bad(String::fromUTF8(error.what())); }
}

Result exportPortableTake(const File& project, const Take& take, const File& archive, const std::function<bool()>& cancel)
{
    if (!archive.hasFileExtension("undercuttake") || archive.exists() || archive.isSymbolicLink())
        return bad("Choose a new .undercuttake file for export.");
    try
    {
        Session session;
        session.folder = project;
        ComparedTake identity;
        Take current;
        if (auto result = captureComparedTake(session, take, identity, &current); result.failed()) return result;
        if (identity.source.bytes > maximumResponse) return bad("The source is larger than the portable take limit.");
        const auto original = JSON::parse(current.directory.getChildFile("take.json"));
        const auto record = portableTakeRecord(current, original, identity.source, identity.audioSHA256, identity.takeRecordSHA256);
        if (!identity.filesMatch() || !knownTakeModel(record)) return bad("The saved take changed before export.");
        std::error_code error;
        const auto temp = std::filesystem::temp_directory_path(error);
        if (error) return bad("Could not open temporary space for the portable take.");
        Scratch pending;
        if (auto result = transferDirectory(File(String::fromUTF8(temp.u8string().c_str())), pending); result.failed()) return result;
        const auto metadata = pending.folder.getChildFile(takeManifest);
        const auto description = pending.folder.getChildFile("Transfer.json");
        const auto contents = JSON::toString(record, false, 17);
        if (contents.getNumBytesAsUTF8() > maxPortableTakeMetadata || !metadata.replaceWithText(contents))
            return bad("Could not save the portable take receipt.");
        auto transfer = obj();
        set(transfer, "format", portableTakeFormat);
        set(transfer, "profile", "working");
        set(transfer, "project", text(record["brief"], "title"));
        set(transfer, "devices", Array<var>{});
        if (!description.replaceWithText(JSON::toString(transfer, false))) return bad("Could not save the portable take manifest.");
        auto progress = takeProgress(cancel);
        undercut::pack::write(nativeTakePath(archive), takeManifest, "working", false,
            {{"Project/" + std::string(takeManifest), nativeTakePath(metadata), {}},
             {"Project/" + current.audio.getFileName().toStdString(), nativeTakePath(current.audio), identity.audioSHA256.toStdString()},
             {"Undercut/Transfer.json", nativeTakePath(description), {}}},
            [&](uint64_t done, uint64_t total, const std::string& member) {
                return progress(done, total, member) && identity.filesMatch();
            });
        return Result::ok();
    }
    catch (const std::exception& error) { return bad(String::fromUTF8(error.what())); }
}

Result importPortableTake(const File& project, const File& archive, Take& output, bool& added,
                          const std::function<bool()>& cancel)
{
    added = false;
    if (!archive.hasFileExtension("undercuttake") || !archive.existsAsFile() || archive.isSymbolicLink())
        return bad("Choose a readable .undercuttake file to import.");
    try
    {
        File root;
        if (auto result = prepareLibrary(project, root); result.failed()) return result;
        Scratch pending;
        if (auto result = transferDirectory(root, pending); result.failed()) return result;
        const auto saved = pending.folder.getChildFile("Input.undercuttake");
        if (auto result = copyTakeInput(archive, saved, maximumResponse + int64(maxPortableTakeMetadata) * 3, cancel);
            result.failed()) return result;
        const auto files = undercut::pack::inspect(nativeTakePath(saved));
        if (files.manifest != takeManifest || files.profile != "working" || files.incomplete || files.members.size() != 3)
            return bad("This is not a complete Undercut portable take.");
        const auto audio = std::find_if(files.members.begin(), files.members.end(), [](const auto& member) {
            return member.name == "Project/source.wav" || member.name == "Project/source.mp3";
        });
        if (audio == files.members.end() || audio->bytes == 0 || audio->bytes > uint64(maximumResponse) ||
            files.bytes - audio->bytes > maxPortableTakeMetadata * 2)
            return bad("The portable take has unsupported audio or metadata.");
        const auto extracted = pending.folder.getChildFile("Collected");
        undercut::pack::extract(nativeTakePath(saved), nativeTakePath(extracted), takeProgress(cancel));
        const auto manifest = extracted.getChildFile(takeManifest);
        if (manifest.getSize() <= 0 || manifest.getSize() > int64(maxPortableTakeMetadata))
            return bad("The portable take receipt is unavailable.");
        const auto record = JSON::parse(manifest);
        if (text(record, "format") != portableTakeFormat || !record["version"].isInt() || int(record["version"]) != 1 ||
            !knownTakeModel(record) || text(record, "sourceStatus") != "ready" ||
            !takeDigest(text(record["portableOrigin"], "recordSHA256")) ||
            !record["outputOrdinal"].isInt() || !record["outputCount"].isInt() ||
            int(record["outputOrdinal"]) < 1 || int(record["outputCount"]) < int(record["outputOrdinal"]))
            return bad("The portable take receipt is invalid.");
        const auto audioName = String::fromUTF8(audio->name.c_str()).substring(8);
        const auto sourceFile = extracted.getChildFile(audioName);
        const auto sha = String::fromUTF8(audio->sha256.c_str());
        ExcerptSource source;
        source.bytes = sourceFile.getSize();
        const auto delivery = record["audioDelivery"];
        if (text(record, "audio") != audioName || text(delivery, "sha256") != sha ||
            text(record["portableOrigin"], "audioSHA256") != sha || !decodeSourceInfo(sourceFile, source) ||
            source.channels < 1 || source.channels > 2 || source.sampleRate < 4000. || source.sampleRate > 768000. ||
            int64(delivery["bytes"]) != source.bytes || int64(delivery["frames"]) != source.frames ||
            double(delivery["sampleRate"]) != source.sampleRate || int(delivery["channels"]) != source.channels)
            return bad("The portable take audio does not match its receipt.");
        Take take;
        take.audio = sourceFile;
        take.requestId = safeLine(text(record, "requestId"), {}, 128);
        take.created = text(record, "created");
        take.returnedText = text(record, "returnedText");
        take.outputOrdinal = int(record["outputOrdinal"]);
        take.outputCount = int(record["outputCount"]);
        if (!projectMedia::portablePath(take.requestId) || take.requestId.containsChar('/'))
            return bad("The portable take has an invalid source request identity.");
        if (auto result = decodeDraftBrief(record["brief"], take.brief); result.failed()) return result;
        if (cancel && cancel()) return bad("Take transfer canceled.");
        const auto normalized = portableTakeRecord(take, record, source, sha, {});
        if (!manifest.deleteFile() || !extracted.getChildFile("take.json").replaceWithText(JSON::toString(normalized, false, 17)))
            return bad("Could not prepare the imported take record.");
        return publishLibraryTake(project, extracted, take, sha, output, added, cancel);
    }
    catch (const std::exception& error) { return bad(String::fromUTF8(error.what())); }
}

namespace
{
struct VariationGeometry
{
    int track = -1, clip = -1;
    String digest;
    std::set<String> media;
    std::shared_ptr<const SamplerStateRef> samplerMedia;
};

Result describeVariationInstrument(const Session& session, const Track& track, VariationGeometry& geometry, var& output)
{
    auto device = track.instrumentPlugin;
    if (device.identifier.isEmpty()) device.identifier = track.instrument;
    if (device.identifier.isEmpty() || device.bypass) return bad("Choose an active instrument to prepare a variation.");
    const auto name = device.identifier.startsWith("builtin:") ? device.identifier.substring(8) : device.identifier;
    const auto classId = device.classId.toUpperCase();
    if (name == "meridian")
    {
        if (device.state.isNotEmpty())
        {
            const auto dot = device.state.indexOfChar('.');
            const auto count = dot > 0 && dot <= 10 ? device.state.substring(0, dot) : String{};
            const auto bytes = count.getLargeIntValue();
            if (count.isEmpty() || !count.containsOnly("0123456789") || bytes <= 0 ||
                bytes > int64(meridian::maxStateBytes) || device.state.getNumBytesAsUTF8() != size_t(dot + 1 + (bytes * 8 + 5) / 6))
                return bad("The saved Meridian instrument state is invalid.");
            MemoryBlock raw;
            if (!raw.fromBase64Encoding(device.state) || raw.getSize() != size_t(bytes))
                return bad("The saved Meridian instrument state is invalid.");
            device.state = SHA256(raw).toHexString();
        }
        if (device.samplerState && (device.state.isEmpty() || device.state == device.samplerState->sha256))
        {
            if (auto valid = samplerFiles::decodeRef(samplerFiles::encodeRef(*device.samplerState), geometry.samplerMedia);
                valid.failed()) return valid;
            device.state = geometry.samplerMedia->sha256;
        }
    }
    else if (device.state.isNotEmpty())
        device.state = SHA256(device.state.toRawUTF8(), device.state.getNumBytesAsUTF8()).toHexString();
    device.samplerState.reset();
    device.settingsA.clear();
    device.sidechainTrackId.clear(); // The isolated pre-mixer print omits sidechain feed tracks.
    auto authored = freeze::detail::device(device, track);
    set(authored, "classId", classId);
    Array<var> legacyNames;
    for (const auto& lane : track.parameterLanes)
        if (lane.instanceId == device.instanceId && lane.enabled && !lane.points.empty() && lane.parameterIndex >= 0 &&
            (lane.parameterId.isEmpty() || lane.parameterId.startsWith("legacy-index:")))
            legacyNames.add(lane.parameterName);
    set(authored, "legacyParameterNames", var(legacyNames));
    Array<var> outputs;
    for (const auto& strip : session.tracks)
        if (strip.type == "instrumentOutput" && strip.instrumentSourceId == track.id && strip.instrumentBus > 0)
            outputs.add(var(Array<var>{strip.id, strip.instrumentBus}));
    output = var(Array<var>{std::move(authored), var(outputs)});
    return Result::ok();
}

Result describeVariationSource(const Session& session, const AudioReferenceOrigin& origin, VariationGeometry& output)
{
    if (!validAudioOriginIds(origin.trackId, origin.clipId) || !validAudioOriginBounds(origin.beats))
        return bad("The saved audio reference has no valid arrangement range.");
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& candidate) {
        return candidate.id == origin.trackId;
    });
    const bool instrument = origin.kind == AudioReferenceOriginKind::instrument;
    if (track == session.tracks.end() || track->type != (instrument ? "midi" : "audio") || track->freeze ||
        std::any_of(track + 1, session.tracks.end(), [&](const auto& candidate) { return candidate.id == origin.trackId; }))
        return bad("The original source track is missing, ambiguous or frozen.");
    if (auto status = validateConductor(session); status.failed()) return status;
    const ConductorMap clock(session);
    if (origin.beats.getEnd() > clock.barStart(maxProjectBars))
        return bad("The saved audio reference is outside the current arrangement.");

    VariationGeometry result;
    result.track = int(track - session.tracks.begin());
    Array<var> clips;
    Track midiPerformance;
    double first = instrument ? 0. : origin.beats.getStart(), last = origin.beats.getEnd();
    for (size_t i = 0; i < track->clips.size(); ++i)
    {
        const auto& clip = track->clips[i];
        const Range<double> span{clip.beat, clip.beat + clip.length};
        if (origin.clipId.isNotEmpty())
        {
            if (clip.id != origin.clipId) continue;
            if (result.clip >= 0 || !span.contains(origin.beats))
                return bad("The original clip was moved, trimmed or duplicated. Review a new reference.");
            result.clip = int(i);
        }
        else if (instrument ? span.getStart() >= origin.beats.getEnd() : !span.intersects(origin.beats)) continue;
        first = std::min(first, span.getStart());
        last = instrument ? last : std::max(last, span.getEnd());
        if (instrument)
        {
            if (midiComp::validate(clip).failed()) return bad("The original MIDI clip has an invalid take selection.");
            auto audible = clip;
            audible.file.clear(); // The sequencer reads the compiled MIDI events, independently of the import file.
            midiPerformance.clips.push_back(std::move(audible));
            continue;
        }
        if (clip.file.isEmpty() || !projectMedia::portablePath(clip.file) || comp::validate(clip).failed() ||
            elastic::validate(clip).failed() || clipGain::validate(clip).failed())
            return bad("The original audio clip no longer has valid source and edit settings.");
        result.media.insert(clip.file);
        const auto* base = clip.takes.empty() ? nullptr : &clip.takes.front();
        const auto baseStart = base ? base->start : 0.;
        const auto baseOffset = base ? base->offset : 0.;
        const auto baseLength = base ? base->length : -1.;
        const auto compOrigin = base ? clip.compOrigin : (clip.gain.sourceAnchor >= 0. ? clip.gain.sourceAnchor : clip.offset);
        Array<var> selected;
        for (const auto& range : clip.compRanges)
        {
            const auto take = std::find_if(clip.takes.begin(), clip.takes.end(), [&](const auto& item) { return item.id == range.takeId; });
            if (take == clip.takes.end()) return bad("The original audio comp has an unavailable lane.");
            const bool fromBase = &*take == base;
            result.media.insert(take->file);
            selected.add(var(Array<var>{fromBase ? String{} : take->id, take->file, range.start, range.end,
                                        take->start, take->offset, take->length}));
        }
        // Inactive take lanes and names are independent of the source the producer reviewed.
        clips.add(var(Array<var>{clip.id, clip.file, clip.beat, clip.length, clip.offset, clip.timeLocked,
                                elastic::encode(clip), clipGain::encode(clip.gain),
                                compOrigin, baseStart, baseOffset, baseLength,
                                selected.isEmpty() ? 0. : clip.crossfadeMs, var(selected)}));
    }
    if (instrument ? midiPerformance.clips.empty() : clips.isEmpty())
        return bad(instrument ? "No original MIDI remains in the saved reference range."
                              : "No original audio remains in the saved reference range.");

    Array<var> conductor;
    for (auto at = first; at < last;)
    {
        const auto next = std::min(last, clock.nextTempoBeat(at));
        if (!(next > at)) return bad("The original conductor range is unavailable.");
        conductor.add(var(Array<var>{at, next, clock.beatToSeconds(at), clock.tempoAt(at), clock.tempoBefore(next),
                                     clock.isRampingAt(at)}));
        at = next;
    }
    Array<var> identity{instrument ? "Undercut instrument audio reference 1" : "Undercut arrangement audio reference 1",
                        origin.trackId, origin.clipId, origin.beats.getStart(), origin.beats.getEnd(), var(conductor),
                        instrument ? freeze::detail::clips(midiPerformance) : var(clips)};
    if (instrument)
    {
        var device;
        if (auto status = describeVariationInstrument(session, *track, result, device); status.failed()) return status;
        identity.add(std::move(device));
        // Hosted instruments see the same metrical clock during the zero-based render pre-roll.
        Array<var> meter{clock.isConstantTempo(), session.initialNumerator, session.initialDenominator,
                         session.initialNumerator == 4 && session.initialDenominator == 4 && session.meters.empty()};
        for (const auto& event : session.meters)
        {
            const auto beat = clock.barStart(event.bar);
            if (beat > last) break;
            meter.add(var(Array<var>{event.bar, beat, event.numerator, event.denominator, event.precedingBarBeats}));
        }
        identity.add(var(meter));
    }
    const auto geometry = JSON::toString(var(identity), true, 17);
    result.digest = SHA256(geometry.toRawUTF8(), geometry.getNumBytesAsUTF8()).toHexString();
    output = std::move(result);
    return Result::ok();
}

ExcerptSource variationFileState(const File& file)
{
    ExcerptSource state;
    state.bytes = file.getSize();
    state.modified = file.getLastModificationTime();
    state.fileId = file.getFileIdentifier();
    return state;
}

bool variationFileMatches(const File& project, const File& file, const ExcerptSource& state)
{
    File resolved;
    return file.existsAsFile() && state.bytes > 0 &&
           projectMedia::resolvePath(project, file.getRelativePathFrom(project).replaceCharacter('\\', '/'), resolved).wasOk() &&
           resolved == file && file.getSize() == state.bytes && file.getFileIdentifier() == state.fileId &&
           file.getLastModificationTime() == state.modified;
}

Result fingerprintVariationSource(const Session& session, const VariationGeometry& geometry, String& hash,
                                  std::vector<std::pair<File, ExcerptSource>>& files, const std::function<bool()>& cancel)
{
    MemoryOutputStream identity;
    identity.writeString(geometry.digest);
    for (const auto& relative : geometry.media)
    {
        if (cancel && cancel()) return bad("Audio reference origin capture canceled.");
        File file;
        if (auto path = projectMedia::resolvePath(session.folder, relative, file); path.failed()) return path;
        const auto state = variationFileState(file);
        if (!file.existsAsFile() || state.bytes <= 0)
            return bad("An original audio file for this reference is missing.");
        String hashForFile;
        if (auto measured = fingerprintTake(file, state, hashForFile); measured.failed()) return measured;
        identity.writeString(relative);
        identity.writeInt64(state.bytes);
        identity.writeString(hashForFile);
        files.emplace_back(std::move(file), state);
    }
    if (const auto& sampler = geometry.samplerMedia)
    {
        std::map<File, ExcerptSource> pages;
        for (const auto& part : sampler->parts)
        {
            if (cancel && cancel()) return bad("Audio reference origin capture canceled.");
            File file;
            if (auto status = projectMedia::resolvePath(session.folder, samplerFiles::pathFor(part), file); status.failed())
                return status;
            pages.emplace(file, variationFileState(file));
        }
        // The instrument-state hash normalizes inline and archived PCM. Verify the backing pages as
        // dependencies without changing the identity when a Working copy externalizes inline samples.
        MemoryBlock verified;
        if (auto status = samplerFiles::read(session.folder, *sampler, verified); status.failed()) return status;
        for (const auto& [file, before] : pages)
        {
            if (!variationFileMatches(session.folder, file, before))
                return bad("A collected instrument sample changed while preparing the variation.");
            files.emplace_back(file, before);
        }
    }
    if (cancel && cancel()) return bad("Audio reference origin capture canceled.");
    hash = SHA256(identity.getData(), identity.getDataSize()).toHexString();
    return Result::ok();
}

bool isReviewedVariation(const AudioVariationTarget& target, const Take& take)
{
    return target.source.audio == take.audio && take.directory == take.audio.getParentDirectory() &&
           target.source.requestId == take.requestId && take.brief.audioReference && take.brief.audioReference->origin &&
           *take.brief.audioReference->origin == target.origin;
}
} // namespace

Result captureAudioReferenceOrigin(const Session& session, const String& trackId, const String& clipId,
                                   Range<double> beats, AudioReferenceOrigin& output, const std::function<bool()>& cancel)
{
    AudioReferenceOrigin origin{trackId, clipId, {}, beats};
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& candidate) {
        return candidate.id == trackId;
    });
    if (track != session.tracks.end() && track->type == "midi") origin.kind = AudioReferenceOriginKind::instrument;
    VariationGeometry geometry;
    if (auto status = describeVariationSource(session, origin, geometry); status.failed()) return status;
    std::vector<std::pair<File, ExcerptSource>> files;
    if (auto status = fingerprintVariationSource(session, geometry, origin.sourceSHA256, files, cancel); status.failed()) return status;
    output = std::move(origin);
    return Result::ok();
}

Result resolveAudioVariationTarget(const Session& session, const Take& take, AudioVariationTarget& output)
{
    if (!take.brief.audioReference || !take.brief.audioReference->origin)
        return bad("This saved variation has no original arrangement target.");
    AudioVariationTarget target;
    Take saved;
    if (auto status = captureComparedTake(session, take, target.source, &saved); status.failed()) return status;
    if (!saved.brief.audioReference || !saved.brief.audioReference->origin ||
        *saved.brief.audioReference != *take.brief.audioReference)
        return bad("The variation's saved reference changed. Reopen the take library.");
    target.origin = *saved.brief.audioReference->origin;
    target.project = session.folder;

    File request;
    if (auto path = projectMedia::resolvePath(session.folder, "Sources/Generations/Requests/" + saved.requestId + ".json", request);
        path.failed()) return path;
    const auto requestState = variationFileState(request);
    Brief submitted;
    Receipt receipt;
    if (auto status = stableAudio::readReceipt(session.folder, saved.requestId, submitted, receipt); status.failed()) return status;
    const auto deliveries = receipt.record["audioDeliveries"];
    const auto* delivery = deliveries.getArray();
    const auto takeId = saved.directory.getFileName();
    if (text(receipt.record, "status") != "completed" || text(receipt.record, "takeId") != takeId ||
        submitted.audioReference != saved.brief.audioReference || !delivery || delivery->size() != 1 ||
        text(delivery->getReference(0), "takeId") != takeId ||
        text(delivery->getReference(0), "sha256") != target.source.audioSHA256 ||
        int64(delivery->getReference(0)["bytes"]) != target.source.source.bytes ||
        !variationFileMatches(session.folder, request, requestState))
        return bad("This variation does not match a completed Stable Audio request and its original reference.");
    target.files.emplace_back(request, requestState);

    File reference;
    if (auto path = projectMedia::resolvePath(session.folder, saved.brief.audioReference->relativePath, reference); path.failed()) return path;
    const auto referenceState = variationFileState(reference);
    if (auto status = resolveAudioReference(session.folder, *saved.brief.audioReference, reference); status.failed()) return status;
    if (!variationFileMatches(session.folder, reference, referenceState))
        return bad("The collected audio reference changed while reopening this variation.");
    target.files.emplace_back(reference, referenceState);

    VariationGeometry geometry;
    if (auto status = describeVariationSource(session, target.origin, geometry); status.failed()) return status;
    String source;
    if (auto status = fingerprintVariationSource(session, geometry, source, target.files, {}); status.failed()) return status;
    if (source != target.origin.sourceSHA256)
        return bad("The original performance, instrument or tempo changed. Prepare a new variation for the current arrangement.");
    target.geometrySHA256 = geometry.digest;
    target.track = geometry.track;
    target.clip = geometry.clip;
    if (auto status = validateAudioVariationTarget(session, target, target.track, target.clip); status.failed()) return status;
    output = std::move(target);
    return Result::ok();
}

Result validateAudioVariationTarget(const Session& session, const AudioVariationTarget& target, int& track, int& clip)
{
    if (session.folder != target.project || !validAudioReferenceOrigin(target.origin) || !target.source.filesMatch() ||
        !std::all_of(target.files.begin(), target.files.end(), [&](const auto& file) {
            return variationFileMatches(session.folder, file.first, file.second);
        }))
        return bad("The original media or saved variation changed. Reopen the variation before adding it.");
    VariationGeometry geometry;
    if (auto status = describeVariationSource(session, target.origin, geometry); status.failed()) return status;
    if (target.geometrySHA256 != geometry.digest)
        return bad("The original performance, instrument or tempo changed. Reopen the variation before adding it.");
    track = geometry.track;
    clip = geometry.clip;
    return Result::ok();
}

Result fitAudioVariationLayer(Session& session, const Take& take, const TakeExcerpt& excerpt,
                              const AudioVariationTarget& target, int& resultTrack)
{
    int track = -1, clip = -1;
    if (auto status = validateAudioVariationTarget(session, target, track, clip); status.failed()) return status;
    if (target.origin.canReturnToComp() || !isReviewedVariation(target, take))
        return bad("Choose the reviewed instrument or track-loop variation for this fitted layer.");
    return fitExcerpt(session, take, target.origin.beats, excerpt, resultTrack);
}

Result reopenComparedTake(const Session& session, const ComparedTake& choice, Range<double> seconds,
                          Take& take, TakeExcerpt& excerpt)
{
    const auto changed = [] { return bad("The compared audio or saved take changed. Compare the takes again."); };
    if (choice.audioSHA256.isEmpty() || choice.takeRecordSHA256.isEmpty() || !choice.filesMatch())
        return changed();
    const auto directory = choice.audio.getParentDirectory();
    const auto record = directory.getChildFile("take.json");
    String recordHash;
    if (auto result = cueChoiceRecordHash(session, record, recordHash); result.failed()) return result;
    Take saved;
    if (recordHash != choice.takeRecordSHA256 || !loadTake(directory, saved) ||
        saved.audio != choice.audio || saved.requestId != choice.requestId)
        return changed();
    ExcerptSource source;
    if (auto result = inspectExcerptSource(session.folder, saved, source); result.failed()) return result;
    String audioHash;
    if (auto result = fingerprintTake(saved.audio, source, audioHash); result.failed()) return result;
    if (audioHash != choice.audioSHA256 || !choice.filesMatch()) return changed();
    Range<int64> frames;
    if (auto r = comparedTakeFrames(source, seconds, frames); r.failed()) return r;
    take = std::move(saved);
    excerpt = {source, frames};
    return Result::ok();
}

Result reopenComparedTakeWindow(const Session& session, const ComparedTake& choice, Range<int64> window,
                                Range<double> seconds, Take& take, TakeExcerpt& excerpt)
{
    const auto rate = choice.source.sampleRate;
    if (!std::isfinite(rate) || rate <= 0. || window.isEmpty() || window.getStart() < 0 ||
        window.getEnd() > choice.source.frames)
        return bad("The saved comparison range is outside its source audio.");
    const double start = seconds.getStart(), end = seconds.getEnd();
    const auto duration = double(window.getLength()) / rate;
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0. || start >= std::min(end, duration))
        return bad("Move In into this take's audible range before reviewing it.");
    const auto first = window.getStart() + std::llround(start * rate);
    const auto last = window.getStart() + std::llround(std::min(end, duration) * rate);
    if (last <= first) return bad("The selected audio is shorter than one source frame.");
    return reopenComparedTake(session, choice, {double(first) / rate, double(last) / rate}, take, excerpt);
}

Result captureAlternateParentComparison(const Session& session, const Take& alternate,
                                         std::array<ComparedTake, 2>& output, std::array<Range<int64>, 2>& windows)
{
    std::array<ComparedTake, 2> choices;
    Take saved;
    if (auto r = captureComparedTake(session, alternate, choices[1], &saved); r.failed()) return r;
    if (!alternate.brief.alternate || !saved.brief.alternate)
        return bad("Choose a saved alternate with an original parent excerpt.");
    const auto identity = [](const AlternateOrigin& origin) {
        return std::tie(origin.takeId, origin.requestId, origin.title, origin.audioName, origin.sha256,
                        origin.takeRecordSHA256, origin.bytes, origin.sourceFrames, origin.sampleRate, origin.frames);
    };
    const auto& origin = *saved.brief.alternate;
    if (identity(origin) != identity(*alternate.brief.alternate))
        return bad("The alternate's saved lineage changed. Reopen the take library and compare again.");

    Take parent;
    TakeExcerpt excerpt;
    if (auto r = readAlternateParent(session.folder, origin, parent, excerpt); r.failed()) return r;
    if (parent.audio == saved.audio) return bad("Choose an alternate and a different original parent take.");
    if (auto r = captureComparedTake(session, parent, choices[0]); r.failed()) return r;
    if (choices[0].audioSHA256 != origin.sha256 || choices[0].source.fileId != excerpt.source.fileId ||
        (!origin.takeRecordSHA256.isEmpty() && choices[0].takeRecordSHA256 != origin.takeRecordSHA256) ||
        !choices[0].filesMatch() || !choices[1].filesMatch())
        return bad("The parent or alternate changed while preparing the comparison.");
    windows = {excerpt.frames, Range<int64>{0, choices[1].source.frames}};
    output = std::move(choices);
    return Result::ok();
}

Result draftComparedExcerptAlternate(const Session& session, const ComparedTake& choice, Range<int64> frames,
                                     Brief& output)
{
    const auto rate = choice.source.sampleRate;
    if (!std::isfinite(rate) || rate <= 0. || frames.getStart() < 0 ||
        frames.getEnd() > choice.source.frames || frames.isEmpty())
        return bad("Choose a valid compared source range.");
    const auto duration = double(frames.getLength()) / rate;
    if (duration > 300.) return bad("Compare an excerpt up to 300 seconds long to draft an alternate.");
    Take take;
    TakeExcerpt excerpt;
    if (auto r = reopenComparedTake(session, choice,
            {double(frames.getStart()) / rate, double(frames.getEnd()) / rate}, take, excerpt); r.failed()) return r;
    if (!lyriaSource(take.brief))
        return bad("Drafting a compared excerpt alternate requires a Lyria take.");
    if (excerpt.frames != frames) return bad("The compared source range changed. Compare the takes again.");
    const auto title = safeLine(choice.label, {}, 120);
    AlternateOrigin parent{take.directory.getFileName(), take.requestId, title, take.audio.getFileName(),
                           choice.audioSHA256, excerpt.source.bytes, excerpt.source.frames,
                           excerpt.source.sampleRate, excerpt.frames, choice.takeRecordSHA256};
    if (!validAlternateOrigin(parent)) return bad("The compared take has an invalid or missing request identity.");

    Brief brief;
    brief.title = title.substring(0, 67) + " - alternate";
    brief.seconds = jlimit(1, 300, roundToInt(duration));
    brief.bpm = take.brief.bpm;
    brief.key = take.brief.key;
    brief.instrumental = take.brief.instrumental;
    brief.outputFormat = take.brief.outputFormat;
    brief.images = take.brief.images;
    brief.alternate = std::move(parent);
    brief.direction = "Create one fresh, standalone musical excerpt for the requested duration.";
    String context;
    if (take.brief.arrangement.empty())
        context = take.brief.direction.trim();
    else
        for (const auto& cue : take.brief.arrangement)
            if (cueSourceFrames(cue, excerpt.source).contains(excerpt.frames))
            {
                context = cue.direction.trim();
                break;
            }
    if (context.isNotEmpty()) brief.direction += "\n\n" + context;
    brief.direction = brief.direction.substring(0, maxBriefCharacters);
    output = std::move(brief);
    return Result::ok();
}

namespace
{
bool savedComparisonSource(const TakeComparisonSource& source)
{
    const auto parts = StringArray::fromTokens(source.relativeAudio, "/", "");
    const auto sha = [](const String& digest) { return digest.length() == 64 && digest.containsOnly("0123456789abcdef"); };
    return projectMedia::portablePath(source.relativeAudio) && parts.size() == 4 && parts[0] == "Sources" &&
           parts[1] == "Generations" && (parts[3] == "source.wav" || parts[3] == "source.mp3") &&
           (source.requestId.isEmpty() || (projectMedia::portablePath(source.requestId) && !source.requestId.containsChar('/'))) &&
           sha(source.audioSHA256) && sha(source.takeRecordSHA256) && source.bytes > 0;
}

Result validateComparisonRange(const std::array<ComparedTake, 2>& pair, const TakeComparisonWindows& windows,
                               Range<double> seconds)
{
    Range<int64> selected;
    if (!windows[0] && !windows[1])
    {
        for (const auto& choice : pair)
            if (auto r = comparedTakeFrames(choice.source, seconds, selected); r.failed()) return r;
        return Result::ok();
    }
    std::array<ExcerptSource, 2> scoped{pair[0].source, pair[1].source};
    for (size_t i = 0; i < scoped.size(); ++i)
    {
        if (!windows[i] || windows[i]->getStart() < 0 || windows[i]->isEmpty() ||
            windows[i]->getEnd() > scoped[i].frames || !std::isfinite(scoped[i].sampleRate) || scoped[i].sampleRate <= 0.)
            return bad("A saved comparison window is outside its source audio.");
        scoped[i].frames = windows[i]->getLength();
    }
    // Reference keeps the longer side audible after the shorter window ends.
    const auto longest = double(scoped[0].frames) / scoped[0].sampleRate >= double(scoped[1].frames) / scoped[1].sampleRate ? 0 : 1;
    return comparedTakeFrames(scoped[size_t(longest)], seconds, selected);
}
}

Result saveTakeComparison(const Session& session, const std::array<ComparedTake, 2>& pair, Range<double> seconds,
                          TakeComparisonBookmark& output)
{
    return saveTakeComparison(session, pair, seconds, {}, output);
}

Result saveTakeComparison(const Session& session, const std::array<ComparedTake, 2>& pair, Range<double> seconds,
                          const TakeComparisonWindows& windows, TakeComparisonBookmark& output)
{
    if (pair[0].audio == pair[1].audio) return bad("Choose two different saved takes.");
    if (auto r = validateComparisonRange(pair, windows, seconds); r.failed()) return r;
    TakeComparisonBookmark bookmark;
    bookmark.title = (pair[0].label.substring(0, 52) + " / " + pair[1].label.substring(0, 52)).trim();
    bookmark.seconds = seconds;
    bookmark.created = Time::getCurrentTime();
    auto document = obj();
    set(document, "format", "Undercut saved take comparison");
    set(document, "version", windows[0] ? 2 : 1);
    set(document, "title", bookmark.title);
    set(document, "created", bookmark.created.toISO8601(true));
    set(document, "in", seconds.getStart());
    set(document, "out", seconds.getEnd());
    Array<var> takes;
    for (size_t i = 0; i < pair.size(); ++i)
    {
        const auto& choice = pair[i];
        Take take;
        TakeExcerpt excerpt;
        const auto sourceRange = windows[i]
            ? Range<double>{double(windows[i]->getStart()) / choice.source.sampleRate,
                            double(windows[i]->getEnd()) / choice.source.sampleRate}
            : seconds;
        if (auto verified = reopenComparedTake(session, choice, sourceRange, take, excerpt); verified.failed()) return verified;
        if (windows[i] && excerpt.frames != *windows[i])
            return bad("A comparison window changed while checking its source.");
        auto& source = bookmark.sources[i];
        source = {choice.audio.getRelativePathFrom(session.folder).replaceCharacter('\\', '/'),
                  choice.requestId, choice.audioSHA256, choice.takeRecordSHA256, choice.source.bytes};
        if (!savedComparisonSource(source)) return bad("Choose two collected takes from this project.");
        auto row = obj();
        set(row, "source", source.relativeAudio);
        set(row, "requestId", source.requestId);
        set(row, "audioSHA256", source.audioSHA256);
        set(row, "takeRecordSHA256", source.takeRecordSHA256);
        set(row, "bytes", source.bytes);
        if (windows[i])
        {
            set(row, "windowStartFrame", windows[i]->getStart());
            set(row, "windowEndFrame", windows[i]->getEnd());
        }
        takes.add(std::move(row));
    }
    set(document, "takes", takes);
    const auto relative = String(takeComparisonFolder) + "/" + Uuid().toString() + ".json";
    if (auto r = projectMedia::resolvePath(session.folder, relative, bookmark.file); r.failed()) return r;
    if (auto r = bookmark.file.getParentDirectory().createDirectory(); r.failed()) return r;
    if (auto r = projectMedia::resolvePath(session.folder, relative, bookmark.file); r.failed()) return r;
    TemporaryFile pending(bookmark.file, TemporaryFile::useHiddenFile);
    if (!pending.getFile().replaceWithText(JSON::toString(document, false, 17), false, false, "\n") ||
        !pair[0].filesMatch() || !pair[1].filesMatch() || !publishNewFile(pending.getFile(), bookmark.file))
        return bad("Could not save the comparison. Check that both takes are still available.");
    output = std::move(bookmark);
    return Result::ok();
}

namespace
{
Result readTakeComparison(const File& project, const File& file, TakeComparisonBookmark& output,
                          TakeComparisonWindows& outputWindows)
{
    TakeComparisonBookmark bookmark;
    if (file.getParentDirectory() != project.getChildFile(takeComparisonFolder) || !file.hasFileExtension("json") ||
        file.getFileName().startsWithChar('.'))
        return bad("Choose a saved take comparison in this project.");
    if (auto r = projectMedia::resolvePath(project, file.getRelativePathFrom(project).replaceCharacter('\\', '/'),
                                          bookmark.file); r.failed()) return r;
    if (!bookmark.file.existsAsFile() || bookmark.file.getSize() <= 0 || bookmark.file.getSize() > 8192)
        return bad("The saved comparison file is unavailable.");
    const auto doc = JSON::parse(bookmark.file);
    const auto start = double(doc["in"]), end = double(doc["out"]);
    const auto version = int(doc["version"]);
    const auto integer = [](const var& value) { return value.isInt() || value.isInt64(); };
    const auto number = [](const var& value) { return value.isDouble() || value.isInt() || value.isInt64(); };
    bookmark.title = text(doc, "title");
    bookmark.created = Time::fromISO8601(text(doc, "created"));
    const auto* takes = doc["takes"].getArray();
    if (text(doc, "format") != "Undercut saved take comparison" || !doc["version"].isInt() ||
        (version != 1 && version != 2) || bookmark.title.isEmpty() || bookmark.title.length() > 107 ||
        bookmark.created.toMilliseconds() <= 0 || takes == nullptr || takes->size() != 2 ||
        !number(doc["in"]) || !number(doc["out"]) || !std::isfinite(start) || !std::isfinite(end) ||
        start < 0. || start >= end)
        return bad("The saved comparison record is invalid.");
    bookmark.seconds = {start, end};
    TakeComparisonWindows windows;
    for (size_t i = 0; i < bookmark.sources.size(); ++i)
    {
        const auto& row = takes->getReference(int(i));
        auto& source = bookmark.sources[i];
        source = {text(row, "source"), text(row, "requestId"), text(row, "audioSHA256"),
                  text(row, "takeRecordSHA256"), int64(row["bytes"])};
        if (!integer(row["bytes"]) || !savedComparisonSource(source))
            return bad("The saved comparison contains an invalid take identity.");
        if (version == 2)
        {
            const auto first = int64(row["windowStartFrame"]), last = int64(row["windowEndFrame"]);
            if (!integer(row["windowStartFrame"]) || !integer(row["windowEndFrame"]) || first < 0 || last <= first)
                return bad("The saved comparison contains an invalid source window.");
            windows[i] = Range<int64>{first, last};
        }
        else if (row.hasProperty("windowStartFrame") || row.hasProperty("windowEndFrame"))
            return bad("The saved comparison has source windows in an older format.");
    }
    if (bookmark.sources[0].relativeAudio.equalsIgnoreCase(bookmark.sources[1].relativeAudio))
        return bad("The saved comparison must refer to two different sources.");
    output = std::move(bookmark);
    outputWindows = windows;
    return Result::ok();
}
}

Result readTakeComparison(const File& project, const File& file, TakeComparisonBookmark& output)
{
    TakeComparisonWindows windows;
    return readTakeComparison(project, file, output, windows);
}

std::vector<TakeComparisonBookmark> takeComparisons(const File& project)
{
    std::vector<TakeComparisonBookmark> found;
    File folder;
    if (projectMedia::resolvePath(project, takeComparisonFolder, folder).failed()) return found;
    for (const auto& file : folder.findChildFiles(File::findFiles, false, "*.json"))
    {
        TakeComparisonBookmark bookmark;
        if (readTakeComparison(project, file, bookmark).wasOk()) found.push_back(std::move(bookmark));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.created != b.created ? a.created > b.created : a.file.getFileName() < b.file.getFileName();
    });
    return found;
}

Result reopenTakeComparison(const Session& session, const File& file, std::array<ComparedTake, 2>& output,
                            Range<double>& seconds, TakeComparisonWindows& outputWindows)
{
    TakeComparisonBookmark bookmark;
    TakeComparisonWindows windows;
    if (auto r = readTakeComparison(session.folder, file, bookmark, windows); r.failed()) return r;
    std::array<ComparedTake, 2> pair;
    for (size_t i = 0; i < pair.size(); ++i)
    {
        const auto& source = bookmark.sources[i];
        File audio;
        if (auto r = projectMedia::resolvePath(session.folder, source.relativeAudio, audio); r.failed()) return r;
        Take take;
        if (!loadTake(audio.getParentDirectory(), take) || take.audio != audio || take.requestId != source.requestId)
            return bad("A saved comparison take is missing or changed.");
        auto& choice = pair[i];
        if (auto r = captureComparedTake(session, take, choice); r.failed()) return r;
        if (choice.source.bytes != source.bytes || choice.audioSHA256 != source.audioSHA256 ||
            choice.takeRecordSHA256 != source.takeRecordSHA256)
            return bad("A saved comparison take is missing or changed.");
    }
    if (auto r = validateComparisonRange(pair, windows, bookmark.seconds); r.failed()) return r;
    if (!pair[0].filesMatch() || !pair[1].filesMatch())
        return bad("A saved comparison take changed while reopening it.");
    seconds = bookmark.seconds;
    output = std::move(pair);
    outputWindows = windows;
    return Result::ok();
}

Result reopenTakeComparison(const Session& session, const File& file, std::array<ComparedTake, 2>& output,
                            Range<double>& seconds)
{
    std::array<ComparedTake, 2> pair;
    Range<double> saved;
    TakeComparisonWindows windows;
    if (auto r = reopenTakeComparison(session, file, pair, saved, windows); r.failed()) return r;
    if (windows[0]) return bad("This saved comparison needs both source windows.");
    output = std::move(pair);
    seconds = saved;
    return Result::ok();
}

Result captureCueReplacementChoice(const Session& session, const Take& take, const CueWarpReview& review,
                                  const std::vector<int64>& boundaries, CueReplacementChoice& output)
{
    if (!review.replaceSingleCue || !review.revision || !matchesCueVariant(review, take) || take.audio != review.audio)
        return bad("Open a placed cue and choose its alternate for comparison.");
    CueReplacementChoice choice;
    choice.review = review;
    choice.review.boundaries = boundaries;
    choice.requestId = take.requestId;
    if (auto r = cueChoiceRecordHash(session, take.directory.getChildFile("take.json"), choice.takeRecordSHA256); r.failed())
        return r;
    if (auto r = cueChoiceRecordHash(session, review.revision->receipt, choice.fitRecordSHA256); r.failed()) return r;
    output = std::move(choice);
    return Result::ok();
}

Result reopenCueReplacementChoice(const Session& session, const CueReplacementChoice& choice,
                                 Take& take, CueWarpReview& output)
{
    const auto& review = choice.review;
    if (!review.replaceSingleCue || !review.revision || review.sections.size() != 1 ||
        choice.requestId.isEmpty() || choice.takeRecordSHA256.isEmpty() || choice.fitRecordSHA256.isEmpty())
        return bad("The compared cue is unavailable.");
    const auto directory = review.audio.getParentDirectory();
    const auto metadata = directory.getChildFile("take.json");
    auto checkReceipts = [&]() -> Result {
        String takeHash, fitHash;
        if (auto r = cueChoiceRecordHash(session, metadata, takeHash); r.failed()) return r;
        if (auto r = cueChoiceRecordHash(session, review.revision->receipt, fitHash); r.failed()) return r;
        if (takeHash != choice.takeRecordSHA256 || fitHash != choice.fitRecordSHA256)
            return bad("The saved take or placed cue changed. Compare again before reviewing the replacement.");
        return Result::ok();
    };
    if (auto r = checkReceipts(); r.failed()) return r;
    Take loaded;
    if (!loadTake(directory, loaded) || loaded.requestId != choice.requestId || loaded.audio != review.audio)
        return bad("The compared take no longer matches its saved generation.");
    CueWarpReview restored;
    if (auto r = reviewCueVariant(session, review, loaded, restored); r.failed()) return r;
    if (restored.alternateSourceSHA256 != review.alternateSourceSHA256 ||
        restored.revision->sourceSHA256 != review.revision->sourceSHA256)
        return bad("The compared cue audio changed. Compare again before reviewing the replacement.");
    restored.boundaries = review.boundaries;
    if (auto r = checkReceipts(); r.failed()) return r;
    take = std::move(loaded);
    output = std::move(restored);
    return Result::ok();
}

namespace
{
struct CueDraftRecord
{
    CueDraft summary;
    String manifest, request, timing, track, clip, baseline, cueOutputId, cueTargetTrackId;
    String sectionId, takeRecordSHA256;
    int64 frames = 0;
    double rate = 0.;
    std::vector<int64> boundaries;
    std::vector<CueEdgeFades> edgeFades;
    int pitch = 0;
    float trim = 0.f;
    bool separateClips = false;
};

bool cueDraftName(const String& name)
{
    if (name.isEmpty() || name.length() > 80 || name != name.trim()) return false;
    for (auto c : name) if (c < 32 || (c >= 127 && c <= 159)) return false;
    return true;
}

bool cueDraftToken(const String& value)
{
    return projectMedia::portablePath(value) && !value.containsChar('/');
}

bool cueDraftHash(const String& value)
{
    return value.length() == 64 && value.containsOnly("0123456789abcdef");
}

String projectRelativePath(const File& project, const File& path)
{
    return path.getRelativePathFrom(project).replaceCharacter(File::getSeparatorChar(), '/');
}

String cueDraftDigest(const var& value)
{
    const auto json = JSON::toString(value, true, 17);
    return SHA256(json.toRawUTF8(), json.getNumBytesAsUTF8()).toHexString();
}

String cueDraftTiming(const CueWarpReview& review)
{
    auto document = obj();
    Array<var> sections;
    for (const auto& section : review.sections)
        sections.add(var(Array<var>{section.id, section.beats.getStart(), section.beats.getEnd()}));
    set(document, "conductor", review.conductor);
    set(document, "sections", sections);
    return cueDraftDigest(document);
}

String cueDraftBaseline(const CueWarpOrigin& origin, bool single = false)
{
    if (origin.receipt.getSize() <= 0 || origin.receipt.getSize() > 1024 * 1024) return {};
    auto state = obj();
    set(state, "receipt", SHA256(origin.receipt).toHexString());
    if (single)
    {
        // The receipt matcher already checks timing, trim and fades with session precision.
        // Keep the other audible clip gain flags, which an original Cue.json need not encode.
        set(state, "inverted", origin.gain.inverted);
        set(state, "muted", origin.gain.muted);
        set(state, "bypassed", origin.gain.bypassed);
    }
    else set(state, "gain", clipGain::encode(origin.gain));
    return cueDraftDigest(state);
}

bool validCueDraftBoundaries(const std::vector<int64>& boundaries, int64 frames, bool single)
{
    return (single ? boundaries.size() == 2 : boundaries.size() >= 3 && boundaries.size() <= 4097) &&
           boundaries.front() >= 0 &&
           boundaries.back() <= frames &&
           std::adjacent_find(boundaries.begin(), boundaries.end(), std::greater_equal<int64>{}) == boundaries.end();
}

bool validCueFades(const std::vector<CueEdgeFades>& fades, size_t cueCount)
{
    auto allowed = [](int ms) {
        return std::find(cueFadeChoicesMs.begin(), cueFadeChoicesMs.end(), ms) != cueFadeChoicesMs.end();
    };
    return fades.empty() || (fades.size() == cueCount && std::all_of(fades.begin(), fades.end(), [&](auto edge) {
        return allowed(edge.inMs) && allowed(edge.outMs);
    }));
}

var encodeCueFades(CueEdgeFades fade)
{
    return Array<var>{fade.inMs, fade.outMs};
}

Result decodeCueDraft(const File& project, const File& file, CueDraftRecord& record)
{
    if (file.getParentDirectory() != project.getChildFile(cueDraftsFolder) ||
        !file.hasFileExtension("json") || file.getFileName().startsWithChar('.'))
        return bad("Choose a saved cue draft in this project.");
    if (auto r = projectMedia::resolvePath(project, projectRelativePath(project, file), record.summary.file); r.failed()) return r;
    FileInputStream input(record.summary.file);
    const auto bytes = input.getTotalLength();
    if (!input.openedOk() || bytes <= 0 || bytes > 1024 * 1024)
        return bad("The saved cue draft is unavailable.");
    MemoryBlock raw((size_t(bytes)));
    if (input.read(raw.getData(), int(bytes)) != int(bytes) || !input.isExhausted() ||
        record.summary.file.getSize() != bytes)
        return bad("The saved cue draft changed while reading.");
    const auto document = JSON::parse(String::createStringFromData(raw.getData(), int(bytes)));
    auto& item = record.summary;
    item.recordSHA256 = SHA256(raw).toHexString();
    item.name = text(document, "name");
    item.created = Time::fromISO8601(text(document, "created"));
    item.source = text(document, "source");
    item.sourceSHA256 = text(document, "sourceSHA256");
    item.sourceBytes = int64(document["sourceBytes"]);
    record.manifest = text(document, "manifest");
    record.request = text(document, "requestId");
    record.timing = text(document, "destinationSHA256");
    record.frames = int64(document["sourceFrames"]);
    record.rate = double(document["sampleRate"]);
    const auto pitch = document["pitchSemitones"];
    const auto baseline = document["baseline"];
    const auto version = int(document["version"]);
    const bool single = version == 2;
    const auto placement = document.getProperty("separateClips", false);
    if (!placement.isBool() || (bool(placement) && (single || !baseline.isVoid())))
        return bad("The saved draft has an invalid section placement mode.");
    record.separateClips = bool(placement);
    const auto parts = StringArray::fromTokens(item.source, "/", "");
    const auto whole = [](const var& value) { return value.isInt() || value.isInt64(); };
    if (text(document, "format") != "Undercut section cue draft" || !document["version"].isInt() ||
        (version != 1 && !single) || text(document, "id") != file.getFileNameWithoutExtension() ||
        !cueDraftName(item.name) || item.created.toMilliseconds() <= 0 || !cueDraftToken(record.manifest) ||
        !projectMedia::portablePath(item.source) || parts.size() != 4 || parts[0] != "Sources" ||
        parts[1] != "Generations" || (parts[3] != "source.wav" && parts[3] != "source.mp3") ||
        !cueDraftHash(item.sourceSHA256) || !cueDraftHash(record.timing) ||
        !whole(document["sourceFrames"]) || !whole(document["sourceBytes"]) || item.sourceBytes <= 0 ||
        record.frames <= 0 || (!whole(document["sampleRate"]) && !document["sampleRate"].isDouble()) ||
        !(record.rate >= 4000. && record.rate <= 768000.) ||
        !whole(pitch) || std::abs(double(pitch)) > elastic::maxPitchSemitones ||
        !readCueTrim(document["clipTrimDb"], record.trim))
        return bad("The saved cue draft is invalid.");
    record.pitch = int(pitch);
    const auto* frames = document["boundaries"].getArray();
    if (!frames || frames->size() > 4097) return bad("The cue draft has invalid frame boundaries.");
    for (const auto& frame : *frames)
    {
        if (!whole(frame)) return bad("The cue draft has invalid frame boundaries.");
        record.boundaries.push_back(int64(frame));
    }
    if (!validCueDraftBoundaries(record.boundaries, record.frames, single))
        return bad("The cue draft has invalid frame boundaries.");
    if (const auto savedFades = document["cueEdgeFades"]; !savedFades.isVoid())
    {
        const auto* rows = savedFades.getArray();
        if (!rows || size_t(rows->size()) != record.boundaries.size() - 1)
            return bad("The cue draft has invalid edge fades.");
        for (const auto& row : *rows)
        {
            if (!row.isArray() || row.size() != 2 || !row[0].isInt() || !row[1].isInt())
                return bad("The cue draft has invalid edge fades.");
            record.edgeFades.push_back({int(row[0]), int(row[1])});
        }
        if (!validCueFades(record.edgeFades, record.boundaries.size() - 1))
            return bad("The cue draft has invalid edge fades.");
    }
    if (const auto savedOutput = document["cueOutputId"]; !savedOutput.isVoid())
    {
        if (!savedOutput.isString()) return bad("The cue draft has an invalid output group.");
        record.cueOutputId = savedOutput.toString();
    }
    if (const auto savedTrack = document["cueTargetTrackId"]; !savedTrack.isVoid())
    {
        if (!savedTrack.isString()) return bad("The cue draft has an invalid destination track.");
        record.cueTargetTrackId = savedTrack.toString();
        if (record.cueTargetTrackId.isNotEmpty() && record.cueOutputId.isNotEmpty())
            return bad("The cue draft has more than one selected destination.");
    }
    if (single)
    {
        record.sectionId = text(document, "sectionId");
        record.takeRecordSHA256 = text(document, "takeRecordSHA256");
        if (record.sectionId.isEmpty() || record.sectionId.length() > 128 ||
            !cueDraftHash(record.takeRecordSHA256) || !baseline.isObject() ||
            record.cueOutputId.isNotEmpty() || record.cueTargetTrackId.isNotEmpty())
            return bad("The saved replacement draft has an invalid cue or destination.");
    }
    if (!baseline.isVoid())
    {
        record.track = text(baseline, "trackId");
        record.clip = text(baseline, "clipId");
        record.baseline = text(baseline, "sha256");
        item.baselineReceipt = text(baseline, "receipt");
        if (!baseline.isObject() || !cueDraftToken(record.track) || !cueDraftToken(record.clip) ||
            !cueDraftHash(record.baseline))
            return bad("The cue draft has an invalid placed-fit baseline.");
        const auto root = cueWarpOriginalPath(record.clip).upToLastOccurrenceOf("/", true, false);
        const auto leaf = item.baselineReceipt.fromLastOccurrenceOf("/", false, false);
        const auto validLeaf = single ? leaf == "Cue.json" || isSingleCueRevisionName(leaf)
                                      : leaf == "Fit.json" || isCueWarpRevisionName(leaf);
        if (item.baselineReceipt != root + leaf || !validLeaf)
            return bad("The cue draft has an invalid placed-fit receipt.");
    }
    return Result::ok();
}
}

Result saveCueDraft(const Session& session, const Take& take, const CueWarpReview& review, const String& name,
                    CueDraft& output)
{
    const auto title = name.trim();
    if (!cueDraftName(title)) return bad("Enter a cue draft name of up to 80 characters.");
    if (!cueDraftToken(session.manifestName)) return bad("Save the project arrangement before saving a cue draft.");
    const bool single = review.replaceSingleCue;
    if (review.separateClips && (review.revision || single))
        return bad("Separate clips can only be placed from a new section fit.");
    std::vector<CueWarpSection> sections;
    if (single)
    {
        if (!matchesCueVariant(review, take) || review.cueTargetTrackId.isNotEmpty() || review.cueOutputId.isNotEmpty())
            return bad("Choose a take for the placed cue before saving a replacement draft.");
        CueWarpSection section;
        if (auto r = singleCueDestination(session, review.sections.front().id, section); r.failed()) return r;
        sections.push_back(std::move(section));
    }
    else
    {
        int existing = -1;
        if (auto r = validateCueDestination(session, review, existing); r.failed()) return r;
        if (auto r = cueDestinations(session, take, sections); r.failed()) return r;
    }
    if (review.audio != take.audio || review.conductor != cueConductor(session) ||
        sections.size() != review.sections.size() ||
        !std::equal(sections.begin(), sections.end(), review.sections.begin(), [](const auto& a, const auto& b) {
            return a.id == b.id && a.beats == b.beats;
        }))
        return bad("The source or destination timing changed. Reopen the cue review before saving.");
    float trim = 0.f;
    if (review.boundaries.size() != sections.size() + 1 ||
        !validCueDraftBoundaries(review.boundaries, review.source.frames, single) ||
        std::abs(double(review.pitchSemitones)) > elastic::maxPitchSemitones ||
        !readCueTrim(double(review.clipTrimDb), trim))
        return bad("Enter valid cue boundaries, transpose and clip gain before saving.");
    if (!validCueFades(review.cueEdgeFades, sections.size()))
        return bad("Choose valid edge fades before saving the cue draft.");
    ExcerptSource source;
    if (auto r = inspectExcerpt(session.folder, take, {review.source, {review.boundaries.front(), review.boundaries.back()}},
                                source); r.failed()) return r;
    CueDraft item;
    item.name = title;
    item.created = Time::getCurrentTime();
    item.source = projectRelativePath(session.folder, take.audio);
    if (!projectMedia::portablePath(item.source) ||
        (take.audio.getFileName() != "source.wav" && take.audio.getFileName() != "source.mp3"))
        return bad("Select an original take from this project's generation library.");
    item.sourceBytes = source.bytes;
    if (auto r = fingerprintTake(take.audio, source, item.sourceSHA256); r.failed()) return r;
    const auto metadata = take.directory.getChildFile("take.json");
    String takeRecordSHA256;
    if (single)
    {
        if (auto r = cueChoiceRecordHash(session, metadata, takeRecordSHA256); r.failed()) return r;
        Take current;
        if (!loadTake(take.directory, current) || current.audio != take.audio || current.requestId != take.requestId ||
            !matchesCueVariant(review, current))
            return bad("The saved take changed. Open the current take before saving a replacement draft.");
    }
    var baseline;
    if (review.revision)
    {
        const auto& expected = *review.revision;
        Take active;
        CueWarpReview current;
        if (auto r = reopenSectionCues(session, expected.trackId, expected.clipId, active, current); r.failed()) return r;
        const auto& origin = *current.revision;
        if (current.replaceSingleCue != single || origin.receipt != expected.receipt || origin.gain != expected.gain ||
            origin.audio != expected.audio || origin.sourceSHA256 != expected.sourceSHA256)
            return bad("The placed fit changed. Reopen the current clip before saving a revision draft.");
        const auto expectedSource = review.alternateSourceSHA256.isEmpty() ? origin.sourceSHA256 : review.alternateSourceSHA256;
        if (item.sourceSHA256 != expectedSource)
            return bad("The reviewed take audio changed. Reopen the cue review before saving.");
        item.baselineReceipt = projectRelativePath(session.folder, origin.receipt);
        const auto stamp = cueDraftBaseline(origin, single);
        if (stamp.isEmpty()) return bad("The placed-fit receipt is unavailable.");
        baseline = obj();
        set(baseline, "trackId", origin.trackId);
        set(baseline, "clipId", origin.clipId);
        set(baseline, "receipt", item.baselineReceipt);
        set(baseline, "sha256", stamp);
    }
    auto document = obj();
    const auto id = Uuid().toString();
    set(document, "format", "Undercut section cue draft");
    set(document, "version", single ? 2 : 1);
    set(document, "id", id);
    set(document, "name", item.name);
    set(document, "created", item.created.toISO8601(true));
    set(document, "manifest", session.manifestName);
    set(document, "source", item.source);
    set(document, "sourceSHA256", item.sourceSHA256);
    set(document, "sourceBytes", item.sourceBytes);
    set(document, "sourceFrames", source.frames);
    set(document, "sampleRate", source.sampleRate);
    set(document, "requestId", take.requestId);
    set(document, "destinationSHA256", cueDraftTiming(review));
    set(document, "pitchSemitones", review.pitchSemitones);
    set(document, "clipTrimDb", double(trim));
    if (single)
    {
        set(document, "sectionId", sections.front().id);
        set(document, "takeRecordSHA256", takeRecordSHA256);
    }
    if (review.cueOutputId.isNotEmpty()) set(document, "cueOutputId", review.cueOutputId);
    if (review.cueTargetTrackId.isNotEmpty()) set(document, "cueTargetTrackId", review.cueTargetTrackId);
    if (std::any_of(review.cueEdgeFades.begin(), review.cueEdgeFades.end(), [](auto fade) {
            return fade.inMs > 0 || fade.outMs > 0;
        }))
    {
        Array<var> fades;
        for (auto edge : review.cueEdgeFades) fades.add(encodeCueFades(edge));
        set(document, "cueEdgeFades", fades);
    }
    Array<var> boundaries;
    for (auto frame : review.boundaries) boundaries.add(var(frame));
    set(document, "boundaries", boundaries);
    if (review.separateClips) set(document, "separateClips", true);
    if (baseline.isObject()) set(document, "baseline", baseline);
    const auto relative = String(cueDraftsFolder) + "/" + id + ".json";
    if (auto r = projectMedia::resolvePath(session.folder, relative, item.file); r.failed()) return r;
    if (auto r = item.file.getParentDirectory().createDirectory(); r.failed()) return r;
    if (auto r = projectMedia::resolvePath(session.folder, relative, item.file); r.failed()) return r;
    if (single)
    {
        String latest;
        if (auto r = cueChoiceRecordHash(session, metadata, latest); r.failed()) return r;
        if (latest != takeRecordSHA256) return bad("The saved take changed while saving the replacement draft.");
    }
    TemporaryFile pending(item.file, TemporaryFile::useHiddenFile);
    if (!pending.getFile().replaceWithText(JSON::toString(document, false, 17), false, false, "\n") ||
        !publishNewFile(pending.getFile(), item.file))
        return bad("Could not publish a new section cue draft.");
    output = std::move(item);
    return Result::ok();
}

Result readCueDraft(const File& project, const File& file, CueDraft& output)
{
    CueDraftRecord saved;
    if (auto r = decodeCueDraft(project, file, saved); r.failed()) return r;
    output = std::move(saved.summary);
    return Result::ok();
}

std::vector<CueDraft> cueDrafts(const File& project)
{
    std::vector<CueDraft> found;
    File folder;
    if (projectMedia::resolvePath(project, cueDraftsFolder, folder).failed()) return found;
    for (const auto& file : folder.findChildFiles(File::findFiles, false, "*.json"))
    {
        CueDraft draft;
        if (readCueDraft(project, file, draft).wasOk()) found.push_back(std::move(draft));
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.created != b.created ? a.created > b.created : a.file.getFileName() < b.file.getFileName();
    });
    return found;
}

Result openCueDraft(const Session& session, const File& file, Take& outputTake, CueWarpReview& outputReview,
                    CueDraft* summary)
{
    CueDraftRecord saved;
    if (auto r = decodeCueDraft(session.folder, file, saved); r.failed()) return r;
    if (saved.manifest != session.manifestName)
        return bad("Open the project arrangement where this cue draft was saved.");
    File audio;
    if (auto r = projectMedia::resolvePath(session.folder, saved.summary.source, audio); r.failed()) return r;
    File metadata;
    const auto takePath = saved.summary.source.upToLastOccurrenceOf("/", true, false) + "take.json";
    if (auto r = projectMedia::resolvePath(session.folder, takePath, metadata); r.failed()) return r;
    const bool single = saved.sectionId.isNotEmpty();
    const auto checkMetadata = [&]() -> Result {
        if (!single) return Result::ok();
        String hash;
        if (auto r = cueChoiceRecordHash(session, metadata, hash); r.failed()) return r;
        return hash == saved.takeRecordSHA256 ? Result::ok()
            : bad("The saved take changed since this replacement draft was saved.");
    };
    if (auto r = checkMetadata(); r.failed()) return r;
    Take take;
    if (!metadata.existsAsFile() || !loadTake(audio.getParentDirectory(), take) ||
        take.audio != audio || take.requestId != saved.request)
        return bad("The source take for this cue draft is unavailable.");
    CueWarpReview review;
    if (auto r = single ? reviewSingleCue(session, take, saved.sectionId, review) : reviewSectionCues(session, take, review);
        r.failed()) return r;
    if (cueDraftTiming(review) != saved.timing || saved.boundaries.size() != review.sections.size() + 1)
        return bad("This cue draft's destination timing changed.");
    if (review.source.frames != saved.frames || review.source.sampleRate != saved.rate ||
        review.source.bytes != saved.summary.sourceBytes)
        return bad("This cue draft's source audio changed.");
    String hash;
    if (auto r = fingerprintTake(take.audio, review.source, hash); r.failed()) return r;
    if (hash != saved.summary.sourceSHA256) return bad("This cue draft's source audio changed.");
    if (saved.summary.baselineReceipt.isNotEmpty())
    {
        Take active;
        CueWarpReview base;
        if (auto r = reopenSectionCues(session, saved.track, saved.clip, active, base); r.failed()) return r;
        if (base.replaceSingleCue != single || (single && base.sections.front().id != saved.sectionId) ||
            projectRelativePath(session.folder, base.revision->receipt) != saved.summary.baselineReceipt ||
            cueDraftBaseline(*base.revision, single) != saved.baseline || !matchesCueVariant(base, take))
            return bad("The placed section fit changed since this cue draft was saved.");
        if (take.audio != active.audio) review.alternateSourceSHA256 = hash;
        review.revision = std::move(base.revision);
    }
    if (auto r = checkMetadata(); r.failed()) return r;
    review.scaledSuggestions = false;
    review.embeddedCueCount = -1;
    review.boundaries = std::move(saved.boundaries);
    review.pitchSemitones = saved.pitch;
    review.clipTrimDb = saved.trim;
    review.cueOutputId = std::move(saved.cueOutputId);
    review.cueTargetTrackId = std::move(saved.cueTargetTrackId);
    review.cueEdgeFades = std::move(saved.edgeFades);
    review.separateClips = saved.separateClips;
    outputTake = std::move(take);
    outputReview = std::move(review);
    if (summary) *summary = std::move(saved.summary);
    return Result::ok();
}

Result reopenComparedCueDraft(const Session& session, const File& file, const String& expectedRecord,
                              const String& sectionId, Take& take, CueWarpReview& review, CueDraft& draft)
{
    Take reopened;
    CueWarpReview checked;
    CueDraft saved;
    if (auto r = openCueDraft(session, file, reopened, checked, &saved); r.failed()) return r;
    if (!cueDraftHash(expectedRecord) || saved.recordSHA256 != expectedRecord)
        return bad("The saved draft changed after this comparison. Compare again to review its current version.");
    if (sectionId.isNotEmpty())
    {
        if (std::none_of(checked.sections.begin(), checked.sections.end(), [&](const auto& section) {
                return section.id == sectionId;
            }))
            return bad("The compared cue is unavailable in the saved draft.");
        if (!checked.replaceSingleCue)
            if (auto r = checkCuePlacementDestination(session, checked); r.failed()) return r;
    }
    take = std::move(reopened);
    review = std::move(checked);
    draft = std::move(saved);
    return Result::ok();
}

namespace
{
Result applyCueFades(Clip& clip, const ConductorMap& clock, CueEdgeFades fades)
{
    const double elapsed = clock.secondsBetween(clip.beat, clip.beat + clip.length);
    const auto localAt = [&](double seconds) {
        return jlimit(0., clip.length, clock.beatAfterSeconds(clip.beat, seconds) - clip.beat);
    };
    if (fades.inMs > 0)
    {
        const double end = localAt(std::min(elapsed * .25, fades.inMs * .001));
        if (end > 0.) clip.gain.fadeIn = {0., end, FadeLaw::smooth, true, {}};
    }
    if (fades.outMs > 0)
    {
        const double start = localAt(elapsed - std::min(elapsed * .25, fades.outMs * .001));
        if (start < clip.length) clip.gain.fadeOut = {start, clip.length, FadeLaw::smooth, true, {}};
    }
    return clipGain::validate(clip);
}

struct CuePlanSource
{
    std::vector<CueWarpSection> sections;
    ExcerptSource audio;
};

Result prepareCuePlanSource(const Session& session, const Take& take, const CueWarpReview& review,
                            const std::vector<int64>& boundaries, std::optional<size_t> selected,
                            CuePlanSource& prepared)
{
    auto& sections = prepared.sections;
    const bool replaceSingle = review.replaceSingleCue;
    if (replaceSingle)
    {
        if (!selected || *selected != 0 || !matchesCueVariant(review, take))
            return bad("Choose the placed cue and its reviewed alternate.");
        CueWarpSection target;
        if (auto r = singleCueDestination(session, review.sections.front().id, target); r.failed()) return r;
        sections.push_back(std::move(target));
    }
    else if (auto r = cueDestinations(session, take, sections); r.failed()) return r;
    if (review.audio != take.audio || review.conductor != cueConductor(session) ||
        sections.size() != review.sections.size() ||
        !std::equal(sections.begin(), sections.end(), review.sections.begin(), [](const auto& a, const auto& b)
        { return a.id == b.id && a.beats == b.beats; }))
        return bad("The source or destination timing changed. Reopen the section review.");
    if (boundaries.size() != sections.size() + 1 || boundaries.front() < 0 || boundaries.back() > review.source.frames ||
        std::adjacent_find(boundaries.begin(), boundaries.end(), std::greater_equal<int64>{}) != boundaries.end())
        return bad("Enter increasing source boundaries within the take.");
    if (selected && *selected >= sections.size()) return bad("Choose a reviewed section cue to place.");
    const auto first = selected.value_or(0);
    const auto last = selected ? first + 1 : sections.size();
    if (selected && !validCueFades(review.cueEdgeFades, sections.size()))
        return bad("Choose valid edge fades for the review.");
    return inspectExcerpt(session.folder, take, {review.source, {boundaries[first], boundaries[last]}}, prepared.audio);
}

Result planSectionCueFit(Session& session, const Take& take, const CueWarpReview& review,
                         const std::vector<int64>& boundaries, CueWarpFit& output, CueFitPurpose purpose,
                         std::optional<size_t> selected, const CuePlanSource* prepared = nullptr, int batchTrack = -1)
{
    CuePlanSource single;
    if (!prepared)
    {
        if (auto r = prepareCuePlanSource(session, take, review, boundaries, selected, single); r.failed()) return r;
        prepared = &single;
    }
    const auto& sections = prepared->sections;
    const auto& source = prepared->audio;
    const bool replaceSingle = review.replaceSingleCue;
    int existing = batchTrack;
    if (existing < 0 && selected && !replaceSingle)
        if (auto r = validateCueDestination(session, review, existing); r.failed()) return r;
    const auto firstCue = selected.value_or(0);
    const auto afterCue = selected ? firstCue + 1 : sections.size();
    const auto fades = selected && !review.cueEdgeFades.empty() ? review.cueEdgeFades[firstCue] : CueEdgeFades{};

    const ConductorMap clock(session);
    int trackIndex = existing >= 0 ? existing : int(session.tracks.size()), clipIndex = -1;
    Clip clip;
    bool replaceSource = false;
    if (review.revision)
    {
        const auto& revision = *review.revision;
        const auto [track, index] = cueClip(session, revision.trackId, revision.clipId);
        if (track < 0) return bad("The original section-fit clip is unavailable.");
        const auto& live = session.tracks[size_t(track)].clips[size_t(index)];
        File active;
        const auto current = matchingCueReceipt(session.folder, revision.trackId, live, active);
        if (!cueEditable(live, replaceSingle) || active != revision.receipt || live.gain != revision.gain ||
            text(current, "sourceSHA256") != revision.sourceSHA256 ||
            session.folder.getChildFile(live.file) != revision.audio ||
            !sameCuePosition(live.beat, sections.front().beats.getStart()) ||
            !sameCuePosition(live.beat + live.length, sections.back().beats.getEnd()))
            return bad("The clip changed after the section review was opened.");
        replaceSource = take.audio != revision.audio;
        if (replaceSource && (review.alternateSourceSHA256.length() != 64 ||
                              !review.alternateSourceSHA256.containsOnly("0123456789abcdef")))
            return bad("Open the alternate take in this section review before replacing the performance.");
        if (!selected || replaceSingle)
        {
            trackIndex = track;
            clipIndex = index;
            clip = live;
        }
    }
    const bool revision = clipIndex >= 0;
    const auto originalWarp = !revision ? String{} :
        replaceSingle ? cueWarpSingleRevisionPath(clip) : cueWarpRevisionPath(clip);
    clip.file = take.audio.getRelativePathFrom(session.folder).replaceCharacter('\\', '/');
    if (!revision)
    {
        clip.name = take.brief.title + " - " + (selected ? sections[firstCue].name : String("section fit"));
        clip.beat = sections[firstCue].beats.getStart();
        clip.length = sections[afterCue - 1].beats.getEnd() - clip.beat;
    }
    clip.elastic.enabled = true;
    std::vector<ElasticMarker> warp;
    Array<var> rows;
    for (size_t i = firstCue; i < afterCue; ++i)
    {
        const auto& section = sections[i];
        Clip segment;
        segment.file = clip.file;
        segment.beat = section.beats.getStart();
        segment.length = section.beats.getLength();
        if (auto r = elastic::enable(segment, clock); r.failed()) return r;
        auto& markers = segment.elastic.markers;
        fitElapsedMarkers(markers, double(boundaries[i]) / source.sampleRate, double(boundaries[i + 1]) / source.sampleRate);
        markers.pop_back();
        if (warp.size() + markers.size() >= elastic::maxMarkers)
            return bad("The section fit spans more warp anchors than one clip can hold.");
        for (auto marker : markers)
        {
            marker.beat += i == firstCue ? 0. : segment.beat - clip.beat;
            warp.push_back(marker);
        }
        auto row = obj();
        set(row, "sectionId", section.id);
        set(row, "name", section.name);
        set(row, "startBeat", section.beats.getStart());
        set(row, "endBeat", section.beats.getEnd());
        set(row, "firstFrame", boundaries[i]);
        set(row, "endFrame", boundaries[i + 1]);
        rows.add(std::move(row));
    }
    warp.push_back({clip.length, double(boundaries[afterCue]) / source.sampleRate});
    if (auto r = elastic::setMarkers(clip, std::move(warp)); r.failed()) return r;
    if (auto r = elastic::setPitch(clip, review.pitchSemitones); r.failed()) return r;
    if (auto r = clipGain::setTrim(clip, review.clipTrimDb); r.failed()) return r;
    if (replaceSingle) clip.gain.fadeIn = clip.gain.fadeOut = {};
    if (fades.inMs > 0 || fades.outMs > 0)
        if (auto r = applyCueFades(clip, clock, fades); r.failed()) return r;

    CueWarpFit fit;
    fit.track = trackIndex;
    fit.clip = clipIndex;
    fit.appendToTrack = existing >= 0;
    fit.audio = take.audio;
    fit.source = source;
    if (take.brief.provider == GenerationProvider::localAudio)
    {
        const auto originalHash = take.requestId.fromFirstOccurrenceOf("local-", false, false);
        if (!take.requestId.startsWith("local-") || !fullDigest(originalHash))
            return bad("The imported source identity is unavailable. Import the original audio again.");
        fit.expectedSourceSHA256 = originalHash;
    }
    const auto path = replaceSingle ? cueWarpSingleRevisionPath(clip) : selected ? cueWarpSinglePath(clip.id) :
        revision ? cueWarpRevisionPath(clip) : cueWarpOriginalPath(clip.id);
    if (revision && path == originalWarp && purpose != CueFitPurpose::audition)
        return bad("The draft timing, transpose and clip gain already match the placed clip.");
    if (auto r = projectMedia::resolvePath(session.folder, path, fit.receipt); r.failed()) return r;
    auto newTrack = revision || fit.appendToTrack ? Track{} : makeTrack("audio", clip.name, fit.track);
    if (selected && !revision && !fit.appendToTrack) newTrack.outputId = review.cueOutputId;
    fit.record = obj();
    set(fit.record, "format", "Undercut section cue fit");
    set(fit.record, "version", replaceSingle ? 3 : revision ? 2 : 1);
    set(fit.record, "source", clip.file);
    set(fit.record, "sourceBytes", source.bytes);
    set(fit.record, "sourceFrames", source.frames);
    set(fit.record, "sampleRate", source.sampleRate);
    set(fit.record, "requestId", take.requestId);
    set(fit.record, "clipId", clip.id);
    set(fit.record, "trackId", revision || fit.appendToTrack ? session.tracks[size_t(fit.track)].id : newTrack.id);
    set(fit.record, "cueRanges", std::move(rows));
    set(fit.record, "initialBpm", session.bpm);
    set(fit.record, "conductor", conductorSettings(session));
    set(fit.record, "warp", elastic::encode(clip));
    set(fit.record, "clipTrimDb", double(clip.gain.trimDb));
    if (replaceSingle) set(fit.record, "clipGain", clipGain::encode(clip.gain));
    if (selected && newTrack.outputId.isNotEmpty()) set(fit.record, "cueOutputId", newTrack.outputId);
    if (fit.appendToTrack) set(fit.record, "cueTargetTrackId", session.tracks[size_t(fit.track)].id);
    if (fades.inMs > 0 || fades.outMs > 0) set(fit.record, "edgeFadesMs", encodeCueFades(fades));
    if (review.revision)
    {
        fit.expectedSourceSHA256 = replaceSource ? review.alternateSourceSHA256 : review.revision->sourceSHA256;
        if (replaceSource) fit.previousSource = review.revision;
    }
    if (revision)
    {
        set(fit.record, "parentReceipt", review.revision->receipt.getFileName());
        File prior;
        const auto established = matchingCueReceipt(session.folder, review.revision->trackId, clip, prior, false);
        if (established.isObject() && text(established, "sourceSHA256") == fit.expectedSourceSHA256)
        {
            fit.receipt = prior;
            fit.reuseReceipt = true;
        }
        session.tracks[size_t(trackIndex)].clips[size_t(clipIndex)] = std::move(clip);
    }
    else if (fit.appendToTrack)
        session.tracks[size_t(fit.track)].clips.push_back(std::move(clip));
    else
    {
        newTrack.solo = std::any_of(session.tracks.begin(), session.tracks.end(), [](const auto& track) { return track.solo; });
        newTrack.clips.push_back(std::move(clip));
        session.tracks.push_back(std::move(newTrack));
    }
    output = std::move(fit);
    return Result::ok();
}
} // namespace

Result fitSectionCues(Session& session, const Take& take, const CueWarpReview& review,
                      const std::vector<int64>& boundaries, CueWarpFit& output, CueFitPurpose purpose)
{
    return planSectionCueFit(session, take, review, boundaries, output, purpose, {});
}

Result fitSectionCue(Session& session, const Take& take, const CueWarpReview& review,
                     const std::vector<int64>& boundaries, int selected, CueWarpFit& output, CueFitPurpose purpose)
{
    if (selected < 0) return bad("Choose a reviewed section cue to place.");
    return planSectionCueFit(session, take, review, boundaries, output, purpose, size_t(selected));
}

Result fitSectionClips(Session& session, const Take& take, const CueWarpReview& review,
                       const std::vector<int64>& boundaries, std::vector<CueWarpFit>& output)
{
    if (review.revision || review.replaceSingleCue)
        return bad("Open a new section review to place separate clips.");
    CuePlanSource prepared;
    if (auto r = prepareCuePlanSource(session, take, review, boundaries, {}, prepared); r.failed()) return r;
    if (!validCueFades(review.cueEdgeFades, prepared.sections.size()))
        return bad("Choose valid edge fades for the review.");
    int track = -1;
    if (auto r = validateCueDestination(session, review, track); r.failed()) return r;
    if (track >= 0)
    {
        const auto& channel = session.tracks[size_t(track)];
        const Range<double> span{prepared.sections.front().beats.getStart(), prepared.sections.back().beats.getEnd()};
        if (std::any_of(channel.clips.begin(), channel.clips.end(), [&](const auto& clip) {
            return span.intersects({clip.beat, clip.beat + clip.length});
        }))
            return bad("The section clips overlap material on " + channel.name + ". Choose a clear track or create a new one.");
    }
    auto next = session;
    if (track < 0)
    {
        track = int(next.tracks.size());
        auto channel = makeTrack("audio", take.brief.title + " - sections", track);
        channel.outputId = review.cueOutputId;
        channel.solo = std::any_of(next.tracks.begin(), next.tracks.end(), [](const auto& item) { return item.solo; });
        next.tracks.push_back(std::move(channel));
    }
    std::vector<CueWarpFit> fits;
    fits.reserve(prepared.sections.size());
    for (size_t i = 0; i < prepared.sections.size(); ++i)
    {
        CueWarpFit fit;
        if (auto r = planSectionCueFit(next, take, review, boundaries, fit, CueFitPurpose::edit, i, &prepared, track);
            r.failed()) return r;
        fits.push_back(std::move(fit));
    }
    session = std::move(next);
    output = std::move(fits);
    return Result::ok();
}

Result fingerprintCueWarpFit(CueWarpFit& fit)
{
    if (!fit.record.isObject()) return bad("The section fit has no receipt.");
    String digest;
    if (auto r = fingerprintTake(fit.audio, fit.source, digest); r.failed()) return r;
    if (fit.expectedSourceSHA256.isNotEmpty() && digest != fit.expectedSourceSHA256)
        return bad("The original take's audio bytes differ from the saved fit.");
    if (fit.previousSource)
    {
        const auto& previous = *fit.previousSource;
        String original;
        if (auto r = fingerprintTake(previous.audio, previous.source, original); r.failed()) return r;
        if (original != previous.sourceSHA256) return bad("The currently fitted take changed before the switch.");
    }
    set(fit.record, "sourceSHA256", digest);
    return Result::ok();
}

Result fingerprintCueWarpFits(std::vector<CueWarpFit>& fits)
{
    if (fits.empty()) return bad("No section clips were prepared.");
    auto& first = fits.front();
    if (auto r = fingerprintCueWarpFit(first); r.failed()) return r;
    const auto digest = text(first.record, "sourceSHA256");
    for (auto& fit : fits)
    {
        if (fit.audio != first.audio || fit.source.bytes != first.source.bytes ||
            fit.source.fileId != first.source.fileId || fit.source.modified != first.source.modified ||
            fit.expectedSourceSHA256 != first.expectedSourceSHA256 || fit.previousSource || !fit.record.isObject())
            return bad("The prepared sections do not share one original take.");
        set(fit.record, "sourceSHA256", digest);
    }
    return Result::ok();
}

Result publishCueWarpFit(const CueWarpFit& fit)
{
    if (fit.record["sourceSHA256"].toString().length() != 64 || fit.receipt == File{})
        return bad("The section fit has no verified source.");
    if (!fit.audio.existsAsFile() || fit.audio.getSize() != fit.source.bytes ||
        fit.audio.getLastModificationTime() != fit.source.modified || fit.audio.getFileIdentifier() != fit.source.fileId)
        return bad("The original audio changed during the section fit. Open the review again.");
    if (fit.previousSource)
    {
        const auto& old = *fit.previousSource;
        if (!old.audio.existsAsFile() || old.audio.getSize() != old.source.bytes ||
            old.audio.getLastModificationTime() != old.source.modified || old.audio.getFileIdentifier() != old.source.fileId)
            return bad("The currently fitted take changed during the switch.");
    }
    if (fit.reuseReceipt && !fit.receipt.isSymbolicLink() &&
        text(JSON::parse(fit.receipt), "sourceSHA256") == fit.expectedSourceSHA256) return Result::ok();
    if (auto r = fit.receipt.getParentDirectory().createDirectory(); r.failed()) return r;
    TemporaryFile staged(fit.receipt, TemporaryFile::useHiddenFile);
    if (!staged.getFile().replaceWithText(JSON::toString(fit.record, false, 17), false, false, "\n") ||
        !publishNewFile(staged.getFile(), fit.receipt))
        return bad("Could not publish the section fit receipt.");
    return Result::ok();
}

Result attachExcerptAsTake(Session& s, const Take& take, const TakeExcerpt& excerpt, const String& trackId,
                           const String& clipId, double anchorBeat, ExcerptLane& destination, ExcerptLaneAnchor alignment)
{
    destination = {};
    auto track = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto& t) { return t.id == trackId; });
    if (track == s.tracks.end() || track->type != "audio")
        return bad("The selected clip is no longer available.");
    if (track->freeze) return bad("Thaw this track before adding take lanes.");
    auto found = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& c) { return c.id == clipId; });
    if (found == track->clips.end()) return bad("The selected clip is no longer available.");
    const auto trackIndex = int(track - s.tracks.begin()), clipIndex = int(found - track->clips.begin());
    auto& clip = *found;
    if (clip.file.isEmpty()) return bad("Choose an audio clip with a collected source.");
    const auto atPlayhead = alignment == ExcerptLaneAnchor::playhead;
    if (atPlayhead && (clip.elastic.enabled || clip.elastic.pitchSemitones != 0.))
        return bad("Choose a clip without warp or pitch processing to keep the excerpt at its source speed.");
    const auto localBeat = atPlayhead ? anchorBeat - clip.beat : anchorBeat;
    if (!std::isfinite(localBeat) || localBeat < 0. || localBeat >= clip.length)
        return bad(atPlayhead ? "Set the arrangement playhead inside the selected clip."
                              : "Enter a take start inside the current clip.");
    ExcerptSource source;
    if (auto result = inspectExcerpt(s.folder, take, excerpt, source); result.failed()) return result;
    const ConductorMap clock(s);
    const double anchor = elastic::sourceAt(clip, localBeat, clock);
    const double offset = double(excerpt.frames.getStart()) / source.sampleRate;
    const double length = double(excerpt.frames.getLength()) / source.sampleRate;
    if (atPlayhead && length - clock.secondsBetween(anchorBeat, clip.beat + clip.length) > 1.e-9)
        return bad("This excerpt exceeds the remaining clip. Shorten In/Out or move the arrangement playhead earlier.");
    const auto file = take.audio.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    for (const auto& existing : clip.takes)
        if (existing.file == file && std::abs(existing.start - anchor) < 1.e-9 &&
            std::abs(existing.offset - offset) < 1.e-9 && std::abs(existing.length - length) < 1.e-9)
        {
            destination = {trackIndex, clipIndex, existing.id, false};
            return Result::ok();
        }

    auto proposal = clip;
    String candidateId;
    auto name = take.brief.title;
    if (take.outputCount > 1) name += " / " + String(take.outputOrdinal);
    if (auto result = comp::addTake(proposal, name + " - excerpt", file, localBeat, offset, length, clock, &candidateId);
        result.failed()) return result;
    if (auto result = comp::validate(proposal); result.failed()) return result;
    clip = std::move(proposal);
    destination = {trackIndex, clipIndex, std::move(candidateId), true};
    return Result::ok();
}

namespace
{
Result fittedTarget(const Session& s, const String& trackId, const String& clipId, Range<double> localBeats,
                    int& channel, int& region, Range<double>& seconds)
{
    const auto track = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto& t) { return t.id == trackId; });
    if (track == s.tracks.end() || track->type != "audio") return bad("The destination audio clip is no longer available.");
    if (track->freeze) return bad("Thaw the destination track before fitting a take.");
    const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& c) { return c.id == clipId; });
    if (clip == track->clips.end() || clip->file.isEmpty()) return bad("The destination audio clip is no longer available.");
    if (!std::isfinite(localBeats.getStart()) || !std::isfinite(localBeats.getEnd()) || localBeats.getStart() < 0. ||
        localBeats.isEmpty() || localBeats.getEnd() > clip->length)
        return bad("Choose a nonempty range inside the current destination clip.");
    const ConductorMap clock(s);
    const auto first = elastic::sourceAt(*clip, localBeats.getStart(), clock);
    const auto end = elastic::sourceAt(*clip, localBeats.getEnd(), clock);
    if (!std::isfinite(first) || !std::isfinite(end) || end <= first)
        return bad("The destination clip's warp has no usable span at those beats.");
    channel = int(track - s.tracks.begin());
    region = int(clip - track->clips.begin());
    seconds = {first, end};
    return Result::ok();
}

Result readFittedComp(const File& project, const File& wave, const var& expected, FittedCompMedia& out,
                      const String& expectedAudio = {}, String* checkedHash = nullptr)
{
    File resolvedAudio, metadata;
    const auto path = wave.getRelativePathFrom(project).replaceCharacter('\\', '/');
    if (auto resolved = projectMedia::resolvePath(project, path, resolvedAudio); resolved.failed()) return resolved;
    if (auto resolved = projectMedia::resolvePath(project, path.upToLastOccurrenceOf("/", true, false) + "Fit.json", metadata);
        resolved.failed()) return resolved;
    if (metadata.getSize() <= 0 || metadata.getSize() > 16384) return bad("The fitted take receipt is unavailable.");
    auto receipt = JSON::parse(metadata);
    const auto hash = text(receipt, "audioSHA256");
    const auto recorded = receipt.getProperty("recipe", {});
    ExcerptSource source;
    source.bytes = wave.getSize();
    source.modified = wave.getLastModificationTime();
    source.fileId = wave.getFileIdentifier();
    const auto count = receipt["audioBytes"];
    String actual;
    if (text(receipt, "format") != "Undercut fitted generation" || int(receipt["version"]) != 1 ||
        !recorded.isObject() || JSON::toString(recorded, true, 17) != JSON::toString(expected, true, 17) ||
        (!count.isInt() && !count.isInt64()) || int64(count) != source.bytes ||
        resolvedAudio != wave || fingerprintTake(wave, source, actual).failed() || actual != hash ||
        (expectedAudio.isNotEmpty() && actual != expectedAudio))
        return bad("The stored fitted take has changed. Reopen the original or restore its collected media.");
    auto input = wave.createInputStream();
    if (!input) return bad("The fitted take could not be opened.");
    std::unique_ptr<AudioFormatReader> reader(WavAudioFormat().createReaderFor(input.release(), true));
    if (!reader || reader->sampleRate != double(expected["sourceRate"]) ||
        reader->lengthInSamples != int64(expected["outputFrames"]) || !reader->usesFloatingPointData ||
        reader->numChannels != unsigned(int(expected["channels"])))
        return bad("The stored fitted take does not match the expected audio geometry.");
    out = {wave, source.bytes, source.modified, source.fileId};
    if (checkedHash) *checkedHash = std::move(actual);
    return Result::ok();
}
} // namespace

Result planFittedComp(const Session& s, const Take& take, const TakeExcerpt& excerpt, const String& trackId,
                     const String& clipId, Range<double> localBeats, FittedCompPlan& out)
{
    int channel = -1, region = -1;
    Range<double> seconds;
    if (auto target = fittedTarget(s, trackId, clipId, localBeats, channel, region, seconds); target.failed())
        return target;
    ExcerptSource source;
    if (auto read = inspectExcerpt(s.folder, take, excerpt, source); read.failed()) return read;
    out = {s.folder, take, excerpt, trackId, clipId, s.tracks[size_t(channel)].clips[size_t(region)].file,
           localBeats, seconds};
    return Result::ok();
}

namespace
{
Result validateVariationCompExcerpt(const TakeExcerpt& excerpt)
{
    if (!excerpt.fitAnchors.empty() || excerpt.pitchSemitones != 0.)
        return bad("The take lane follows the original clip's warp and pitch. Clear manual fit anchors and pitch to add it.");
    return Result::ok();
}

Result planAudioVariationCompImpl(const Session& session, const Take& take, const TakeExcerpt& excerpt,
                                 const AudioVariationTarget& target, std::optional<Range<double>> clipLocalBeats,
                                 FittedCompPlan& output)
{
    int track = -1, clip = -1;
    if (auto status = validateAudioVariationTarget(session, target, track, clip); status.failed()) return status;
    if (clip < 0 || !target.origin.canReturnToComp() || !isReviewedVariation(target, take))
        return bad("Choose the reviewed clip variation for this take lane.");
    if (auto fit = validateVariationCompExcerpt(excerpt); fit.failed()) return fit;
    const auto& original = session.tracks[size_t(track)].clips[size_t(clip)];
    const auto reference = target.origin.beats;
    const auto local = clipLocalBeats.value_or(Range<double>{0., reference.getLength()});
    if (local.isEmpty() || !std::isfinite(local.getStart()) || !std::isfinite(local.getEnd()) ||
        local.getStart() < 0. || local.getEnd() > reference.getLength())
        return bad("Choose In and Out inside the captured variation range.");
    FittedCompPlan plan;
    if (auto status = planFittedComp(session, take, excerpt, target.origin.trackId, target.origin.clipId,
                                     local + (reference.getStart() - original.beat), plan); status.failed()) return status;
    plan.variationTarget = std::make_shared<const AudioVariationTarget>(target);
    output = std::move(plan);
    return Result::ok();
}
} // namespace

Result planAudioVariationComp(const Session& session, const Take& take, const TakeExcerpt& excerpt,
                             const AudioVariationTarget& target, FittedCompPlan& output)
{
    return planAudioVariationCompImpl(session, take, excerpt, target, std::nullopt, output);
}

Result planAudioVariationComp(const Session& session, const Take& take, const TakeExcerpt& excerpt,
                             const AudioVariationTarget& target, Range<double> clipLocalBeats, FittedCompPlan& output)
{
    return planAudioVariationCompImpl(session, take, excerpt, target, clipLocalBeats, output);
}

StagedFittedComp::~StagedFittedComp()
{
    if (scratch == File{} || !scratch.isDirectory() || scratch.getFileIdentifier() != scratchId) return;
    File verified;
    const auto path = scratch.getRelativePathFrom(proposal.project).replaceCharacter('\\', '/');
    if (projectMedia::resolvePath(proposal.project, path, verified).wasOk() && verified == scratch)
        scratch.deleteRecursively();
}

bool StagedFittedComp::filesMatch() const
{
    ExcerptSource staged;
    staged.bytes = audio.bytes;
    staged.modified = audio.modified;
    staged.fileId = audio.id;
    return variationFileMatches(proposal.project, proposal.take.audio, source) &&
           variationFileMatches(proposal.project, audio.file, staged) &&
           variationFileMatches(proposal.project, audio.file.getSiblingFile("Fit.json"), receipt) &&
           (!proposal.variationTarget || proposal.variationTarget->source.filesMatch());
}

Result stageFittedComp(const FittedCompPlan& plan, std::shared_ptr<const StagedFittedComp>& out,
                       const std::function<bool()>& cancel)
{
    const auto stopped = [&] { return cancel && cancel(); };
    if (stopped()) return bad("Fitted take preparation canceled.");
    ExcerptSource source;
    if (auto read = inspectExcerpt(plan.project, plan.take, plan.excerpt, source); read.failed()) return read;
    const auto seconds = plan.stackSeconds.getLength();
    if (!std::isfinite(seconds) || seconds < .001 || seconds * source.sampleRate * source.channels * 4. >= 2147483648.)
        return bad("Choose a destination between 1 ms and the 2 GiB fitted-audio limit.");
    String sourceHash;
    if (auto fingerprint = fingerprintTake(plan.take.audio, source, sourceHash); fingerprint.failed()) return fingerprint;
    if (plan.variationTarget && (!isReviewedVariation(*plan.variationTarget, plan.take) ||
        sourceHash != plan.variationTarget->source.audioSHA256 || !plan.variationTarget->source.filesMatch()))
        return bad("The saved variation changed while preparing its fitted take lane.");
    if (plan.variationTarget)
        if (auto fit = validateVariationCompExcerpt(plan.excerpt); fit.failed()) return fit;
    const auto outFrames = int64(std::ceil(seconds * source.sampleRate - 1.e-7));
    auto recipe = obj();
    set(recipe, "source", plan.take.audio.getRelativePathFrom(plan.project).replaceCharacter('\\', '/'));
    set(recipe, "sourceSHA256", sourceHash);
    set(recipe, "sourceBytes", source.bytes);
    set(recipe, "requestId", plan.take.requestId);
    set(recipe, "sourceRate", source.sampleRate);
    set(recipe, "channels", source.channels);
    set(recipe, "firstFrame", plan.excerpt.frames.getStart());
    set(recipe, "endFrame", plan.excerpt.frames.getEnd());
    set(recipe, "outputFrames", outFrames);
    set(recipe, "trackId", plan.trackId);
    set(recipe, "clipId", plan.clipId);
    set(recipe, "clipSource", plan.clipSource);
    set(recipe, "clipInBeat", plan.beats.getStart());
    set(recipe, "clipOutBeat", plan.beats.getEnd());
    set(recipe, "stackInSeconds", plan.stackSeconds.getStart());
    set(recipe, "stackOutSeconds", plan.stackSeconds.getEnd());
    set(recipe, "renderVersion", "Undercut elastic fitted comp 1");
    const auto identity = JSON::toString(recipe, true, 17);
    const auto key = SHA256(identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
    const auto relative = "Sources/Generations/Fitted/" + key + "/Fitted.wav";
    File destination;
    if (auto path = projectMedia::resolvePath(plan.project, relative, destination); path.failed()) return path;
    if (stopped()) return bad("Fitted take preparation canceled.");

    std::shared_ptr<StagedFittedComp> trial(new StagedFittedComp);
    trial->proposal = plan;
    trial->recipe = recipe;
    trial->source = source;
    trial->key = key;
    const auto finish = [&](const File& wave) -> Result {
        const auto record = wave.getSiblingFile("Fit.json");
        trial->receipt = variationFileState(record);
        if (auto read = readFittedComp(plan.project, wave, recipe, trial->audio, {}, &trial->audioSHA256); read.failed())
            return read;
        if (auto hashed = fingerprintTake(record, trial->receipt, trial->receiptSHA256); hashed.failed()) return hashed;
        if (!trial->filesMatch()) return bad("The source or fitted audio changed during preparation.");
        if (stopped()) return bad("Fitted take preparation canceled.");
        out = std::move(trial);
        return Result::ok();
    };
    if (destination.getParentDirectory().exists()) return finish(destination);

    const auto scratchPath = "Sources/Generations/.variation-" + Uuid().toString();
    File scratch;
    if (auto path = projectMedia::resolvePath(plan.project, scratchPath, scratch); path.failed()) return path;
    if (scratch.exists()) return bad("Could not reserve a temporary fitted take directory.");
    if (auto ready = scratch.createDirectory(); ready.failed()) return ready;
    trial->scratch = scratch;
    trial->scratchId = scratch.getFileIdentifier();
    const auto wave = scratch.getChildFile("Fitted.wav");

    Session workspace;
    workspace.folder = plan.project;
    workspace.bpm = 60.;
    int index = -1;
    const auto duration = outFrames / source.sampleRate;
    if (auto fit = fitExcerpt(workspace, plan.take, {0., duration}, plan.excerpt, index); fit.failed()) return fit;
    const auto& clip = workspace.tracks[size_t(index)].clips.front();
    elasticAudio::Asset processed;
    if (auto rendered = elasticAudio::prepareTransient(workspace, ConductorMap(workspace), clip, processed,
                                                       scratch.getChildFile("Elastic"), cancel); rendered.failed())
        return rendered;
    if (processed.audio)
    {
        const auto rendered = processed.file;
        processed = {};
        if (!rendered.moveFileTo(wave)) return bad("Could not keep the temporary fitted audio.");
    }
    else
    {
        // A neutral fit still needs an independent, exactly cropped copy for the comp lane.
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(plan.take.audio));
        auto writer = openWav(wave, source.sampleRate, source.channels, 32);
        if (outFrames != plan.excerpt.frames.getLength() || !reader || !writer ||
            !writer->writeFromAudioReader(*reader, plan.excerpt.frames.getStart(), outFrames))
            return bad("Could not print the neutral fitted excerpt.");
    }
    String confirmed;
    if (auto fingerprint = fingerprintTake(plan.take.audio, source, confirmed); fingerprint.failed()) return fingerprint;
    if (confirmed != sourceHash) return bad("The source take changed while fitting the excerpt.");
    if (stopped()) return bad("Fitted take preparation canceled.");
    auto receipt = obj();
    set(receipt, "format", "Undercut fitted generation");
    set(receipt, "version", 1);
    set(receipt, "recipe", recipe);
    set(receipt, "audioSHA256", SHA256(wave).toHexString());
    set(receipt, "audioBytes", wave.getSize());
    if (!scratch.getChildFile("Fit.json").replaceWithText(JSON::toString(receipt, false, 17)))
        return bad("Could not write the temporary fitted take receipt.");
    return finish(wave);
}

Result publishFittedComp(const StagedFittedComp& trial, FittedCompMedia& out)
{
    if (!trial.filesMatch()) return bad("The temporary fitted take changed. Reopen the fit.");
    const auto& plan = trial.proposal;
    String confirmedSource, confirmedReceipt;
    if (fingerprintTake(plan.take.audio, trial.source, confirmedSource).failed() ||
        confirmedSource != text(trial.recipe, "sourceSHA256") ||
        fingerprintTake(trial.audio.file.getSiblingFile("Fit.json"), trial.receipt, confirmedReceipt).failed() ||
        confirmedReceipt != trial.receiptSHA256)
        return bad("The source or temporary fit receipt changed. Reopen the fit.");
    FittedCompMedia verified;
    if (auto read = readFittedComp(plan.project, trial.audio.file, trial.recipe, verified, trial.audioSHA256); read.failed())
        return read;

    const auto relative = "Sources/Generations/Fitted/" + trial.key + "/Fitted.wav";
    File destination;
    if (auto path = projectMedia::resolvePath(plan.project, relative, destination); path.failed()) return path;
    if (destination == verified.file)
    {
        out = std::move(verified);
        return Result::ok();
    }
    const auto directory = destination.getParentDirectory();
    if (auto parent = directory.getParentDirectory().createDirectory(); parent.failed()) return parent;
    InterProcessLock lock("Undercut-fitted-" + trial.key);
    if (!lock.enter(600)) return bad("This fitted media is being collected. Try the fit again.");
    const ScopeGuard unlock{[&] { lock.exit(); }};
    if (auto path = projectMedia::resolvePath(plan.project, relative, destination); path.failed()) return path;
    if (!directory.exists())
    {
        Scratch stage{directory.getSiblingFile(".fitted-" + Uuid().toString())};
        if (stage.folder.exists()) return bad("Could not reserve the fitted take publication directory.");
        if (auto ready = stage.folder.createDirectory(); ready.failed()) return ready;
        const auto wave = stage.folder.getChildFile("Fitted.wav");
        if (!verified.file.copyFileTo(wave) || !verified.file.getSiblingFile("Fit.json").copyFileTo(wave.getSiblingFile("Fit.json")))
            return bad("Could not collect the temporary fitted take.");
        FittedCompMedia candidate;
        if (auto read = readFittedComp(plan.project, wave, trial.recipe, candidate, trial.audioSHA256); read.failed()) return read;
        if (!trial.filesMatch() || SHA256(wave.getSiblingFile("Fit.json")).toHexString() != trial.receiptSHA256)
            return bad("The temporary fitted take changed before publication.");
        if (!publishNewFile(stage.folder, directory) && !directory.exists()) return bad("Could not publish the fitted take.");
    }
    return readFittedComp(plan.project, destination, trial.recipe, out, trial.audioSHA256);
}

Result prepareFittedComp(const FittedCompPlan& plan, FittedCompMedia& out)
{
    std::shared_ptr<const StagedFittedComp> trial;
    if (auto staged = stageFittedComp(plan, trial); staged.failed()) return staged;
    return publishFittedComp(*trial, out);
}

namespace
{
Result attachFittedCompImpl(Session& s, const FittedCompPlan& plan, const FittedCompMedia& media, ExcerptLane& output,
                            bool temporary)
{
    output = {};
    if (s.folder != plan.project) return bad("The project changed before the fitted take could be added.");
    int channel = -1, region = -1;
    if (plan.variationTarget)
    {
        if (!isReviewedVariation(*plan.variationTarget, plan.take) || plan.trackId != plan.variationTarget->origin.trackId ||
            plan.clipId != plan.variationTarget->origin.clipId)
            return bad("This fit no longer points to its reviewed variation and original clip.");
        if (auto status = validateAudioVariationTarget(s, *plan.variationTarget, channel, region); status.failed()) return status;
        if (region < 0) return bad("The original variation clip is no longer available.");
        if (auto fit = validateVariationCompExcerpt(plan.excerpt); fit.failed()) return fit;
    }
    Range<double> seconds;
    if (auto target = fittedTarget(s, plan.trackId, plan.clipId, plan.beats, channel, region, seconds); target.failed())
        return target;
    auto& clip = s.tracks[size_t(channel)].clips[size_t(region)];
    if (clip.file != plan.clipSource)
        return bad("The destination source changed. Reopen the fit on the current clip.");
    if (std::abs(seconds.getStart() - plan.stackSeconds.getStart()) > 1.e-8 ||
        std::abs(seconds.getEnd() - plan.stackSeconds.getEnd()) > 1.e-8)
        return bad("The destination timing changed. Reopen the fit to use the new tempo or warp.");
    const auto relative = media.file.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    File collected;
    const bool acceptedPath = relative.startsWith("Sources/Generations/Fitted/") ||
                              (temporary && relative.startsWith("Sources/Generations/.variation-"));
    if (!acceptedPath || media.file.getFileName() != "Fitted.wav" ||
        projectMedia::resolvePath(s.folder, relative, collected).failed() || collected != media.file ||
        !collected.existsAsFile() || !collected.getSiblingFile("Fit.json").existsAsFile() ||
        collected.getSize() != media.bytes || collected.getFileIdentifier() != media.id ||
        collected.getLastModificationTime() != media.modified)
        return bad("The collected fitted take is unavailable or has changed.");
    File receipt;
    if (auto resolved = projectMedia::resolvePath(s.folder, relative.upToLastOccurrenceOf("/", true, false) + "Fit.json", receipt);
        resolved.failed()) return resolved;
    if (receipt.getSize() <= 0 || receipt.getSize() > 16384)
        return bad("The fitted take receipt is unavailable.");
    const auto record = JSON::parse(receipt);
    const auto recipe = record["recipe"];
    const auto sourcePath = plan.take.audio.getRelativePathFrom(s.folder).replaceCharacter('\\', '/');
    if (text(record, "format") != "Undercut fitted generation" || int(record["version"]) != 1 ||
        int64(record["audioBytes"]) != media.bytes || text(recipe, "trackId") != plan.trackId ||
        text(recipe, "clipId") != plan.clipId || text(recipe, "clipSource") != plan.clipSource ||
        text(recipe, "requestId") != plan.take.requestId || text(recipe, "source") != sourcePath ||
        (plan.variationTarget && text(recipe, "sourceSHA256") != plan.variationTarget->source.audioSHA256) ||
        int64(recipe["firstFrame"]) != plan.excerpt.frames.getStart() || int64(recipe["endFrame"]) != plan.excerpt.frames.getEnd() ||
        double(recipe["clipInBeat"]) != plan.beats.getStart() || double(recipe["clipOutBeat"]) != plan.beats.getEnd() ||
        std::abs(double(recipe["stackInSeconds"]) - seconds.getStart()) > 1.e-8 ||
        std::abs(double(recipe["stackOutSeconds"]) - seconds.getEnd()) > 1.e-8)
        return bad("The collected audio belongs to a different fit. Reopen the excerpt.");
    for (const auto& item : clip.takes)
        if (item.file == relative && item.offset == 0. && std::abs(item.start - seconds.getStart()) < 1.e-9 &&
            std::abs(item.length - seconds.getLength()) < 1.e-9)
        {
            output = {channel, region, item.id, false};
            return Result::ok();
        }
    auto proposal = clip;
    String newId;
    if (auto added = comp::addTake(proposal, plan.take.brief.title + " - fitted excerpt", relative,
                                  plan.beats.getStart(), 0., seconds.getLength(), ConductorMap(s), &newId);
        added.failed()) return added;
    if (auto valid = comp::validate(proposal); valid.failed()) return valid;
    clip = std::move(proposal);
    output = {channel, region, std::move(newId), true};
    return Result::ok();
}
} // namespace

Result attachFittedComp(Session& session, const FittedCompPlan& plan, const FittedCompMedia& media, ExcerptLane& output)
{
    return attachFittedCompImpl(session, plan, media, output, false);
}

Result prepareStagedFittedCompScene(const Session& baseline, const StagedFittedComp& trial, Session& audition,
                                    ExcerptLane& output)
{
    if (&baseline == &audition) return bad("Use a separate session for the temporary fitted take audition.");
    if (!trial.filesMatch()) return bad("The temporary fitted take changed. Reopen the fit.");
    auto clone = baseline;
    if (auto attached = attachFittedCompImpl(clone, trial.plan(), trial.media(), output, true); attached.failed()) return attached;
    audition = std::move(clone);
    return Result::ok();
}

namespace
{
enum class PlacedSource { unrelated, original, fitted };

PlacedSource placedSource(const String& relative)
{
    if (!projectMedia::portablePath(relative)) return PlacedSource::unrelated;
    const auto parts = StringArray::fromTokens(relative, "/", "");
    if (parts.size() < 4 || parts[0] != "Sources" || parts[1] != "Generations") return PlacedSource::unrelated;
    if (parts.size() == 4 && !parts[2].startsWithChar('.') &&
        (parts[3] == "source.wav" || parts[3] == "source.mp3")) return PlacedSource::original;
    if (parts.size() == 5 && parts[2] == "Fitted" && parts[3].length() == 64 &&
        parts[3].containsOnly("0123456789abcdef") && parts[4] == "Fitted.wav") return PlacedSource::fitted;
    return PlacedSource::unrelated;
}

Result readCueSourcePin(const File& project, const Clip& clip, var& pin)
{
    if (!projectMedia::portablePath(clip.id) || clip.id.containsChar('/')) return Result::ok();
    if (clip.elastic.enabled)
    {
        File revision;
        if (auto result = projectMedia::resolvePath(project, cueWarpRevisionPath(clip), revision); result.failed())
            return result;
        if (revision.exists())
        {
            const auto record = JSON::parse(revision);
            if (text(record, "format") != "Undercut section cue fit" || int(record["version"]) != 2 ||
                text(record, "clipId") != clip.id || text(record, "source") != clip.file)
                return bad("Could not verify this clip's revised section-fit receipt.");
            pin = record;
            return Result::ok();
        }
        File prior;
        if (auto record = matchingCueReceipt(project, {}, clip, prior); record.isObject())
        {
            pin = record;
            return Result::ok();
        }
    }
    File receipt;
    if (auto result = projectMedia::resolvePath(project, cueWarpOriginalPath(clip.id), receipt); result.failed())
        return result;
    if (!receipt.exists())
        if (auto result = projectMedia::resolvePath(project, cueWarpSinglePath(clip.id), receipt); result.failed())
            return result;
    if (!receipt.exists()) return Result::ok();
    const auto record = JSON::parse(receipt);
    const bool single = receipt.getFileName() == "Cue.json";
    if (text(record, "format") != "Undercut section cue fit" || int(record["version"]) != 1 ||
        (single && (!record["cueRanges"].isArray() || record["cueRanges"].size() != 1)) ||
        text(record, "clipId") != clip.id || placedSource(text(record, "source")) != PlacedSource::original)
        return bad("Could not verify this clip's original section-fit receipt.");
    // Replacing a clip can keep its ID. The old receipt describes that earlier source.
    if (text(record, "source") == clip.file) pin = record;
    return Result::ok();
}
Result readTakeSource(const File& project, const String& sourcePath, const Clip* cueClip, Take& output)
{
    const auto kind = placedSource(sourcePath);
    if (kind == PlacedSource::unrelated) return bad("This audio has no identifiable saved generation source.");

    auto relative = sourcePath;
    var pin;
    if (kind == PlacedSource::fitted)
    {
        File wave, receipt;
        if (auto result = projectMedia::resolvePath(project, relative, wave); result.failed()) return result;
        if (auto result = projectMedia::resolvePath(project, relative.upToLastOccurrenceOf("/", true, false) + "Fit.json", receipt);
            result.failed()) return result;
        if (receipt.getSize() <= 0 || receipt.getSize() > 16384) return bad("The collected fitted source receipt is unavailable.");
        pin = JSON::parse(receipt)["recipe"];
        const auto identity = JSON::toString(pin, true, 17);
        const auto key = SHA256(identity.toRawUTF8(), identity.getNumBytesAsUTF8()).toHexString();
        if (!pin.isObject() || key != wave.getParentDirectory().getFileName())
            return bad("Could not verify the collected fit's source identity.");
        FittedCompMedia media;
        if (auto result = readFittedComp(project, wave, pin, media); result.failed()) return result;
        relative = text(pin, "source");
    }
    else if (cueClip)
        if (auto result = readCueSourcePin(project, *cueClip, pin); result.failed()) return result;

    if (placedSource(relative) != PlacedSource::original) return bad("The original take source path is invalid.");
    File audio, metadata;
    if (auto result = projectMedia::resolvePath(project, relative, audio); result.failed()) return result;
    if (auto result = projectMedia::resolvePath(project, relative.upToLastOccurrenceOf("/", true, false) + "take.json", metadata);
        result.failed()) return result;
    Take take;
    if (!metadata.existsAsFile() || !loadTake(metadata.getParentDirectory(), take) || take.audio != audio)
        return bad("The clip's original take is unavailable in the Generate library.");
    ExcerptSource source;
    if (auto result = inspectExcerptSource(project, take, source); result.failed()) return result;
    if (pin.isObject())
    {
        const bool fitted = kind == PlacedSource::fitted;
        const auto hash = text(pin, "sourceSHA256");
        if (take.requestId != text(pin, "requestId") || int64(pin["sourceBytes"]) != source.bytes ||
            source.sampleRate != double(pin[fitted ? "sourceRate" : "sampleRate"]) ||
            (fitted ? int64(pin["firstFrame"]) < 0 || int64(pin["endFrame"]) <= int64(pin["firstFrame"]) ||
                      int64(pin["endFrame"]) > source.frames || int(pin["channels"]) != source.channels
                    : int64(pin["sourceFrames"]) != source.frames) ||
            hash.length() != 64 || !hash.containsOnly("0123456789abcdef"))
            return bad("The original take no longer matches the saved fit.");
        String actual;
        if (auto result = fingerprintTake(audio, source, actual); result.failed()) return result;
        if (actual != hash) return bad("The original take's audio bytes differ from the saved fit.");
    }
    output = std::move(take);
    return Result::ok();
}
} // namespace

bool hasPlacedTakeSource(const Clip& clip)
{
    return placedSource(clip.file) != PlacedSource::unrelated;
}

Result readPlacedTakeSource(const File& project, const Clip& clip, Take& output)
{
    return readTakeSource(project, clip.file, &clip, output);
}

String placedTakeLaneSourcePath(const Clip& clip, const String& takeId)
{
    if (takeId.isEmpty())
        return clip.takes.empty() && hasPlacedTakeSource(clip) ? clip.file : String{};
    const auto lane = std::find_if(clip.takes.begin(), clip.takes.end(), [&](const auto& item) {
        return item.id == takeId;
    });
    return lane != clip.takes.end() && placedSource(lane->file) != PlacedSource::unrelated ? lane->file : String{};
}

Result readPlacedTakeLaneSource(const File& project, const Clip& clip, const String& takeId, Take& output)
{
    const auto relative = placedTakeLaneSourcePath(clip, takeId);
    if (relative.isEmpty()) return bad("This take lane has no identifiable saved generation source.");
    // The clip's cue receipt identifies its base source. A different lane must establish its own identity.
    return readTakeSource(project, relative, relative == clip.file ? &clip : nullptr, output);
}

namespace
{
bool completePartClip(const Clip& clip)
{
    return placedSource(clip.file) == PlacedSource::original && clip.elastic.enabled &&
           !clip.timeLocked && clip.elastic.viewStart == 0. && clip.takes.empty() && clip.compRanges.empty() &&
           clip.elastic.markers.size() >= 2 && clip.elastic.markers.front().beat == 0. &&
           std::abs(clip.elastic.markers.back().beat - clip.length) < 1.e-9 && elastic::validate(clip).wasOk();
}

bool reviewablePartClip(const Clip& clip)
{
    if (!clip.partFit) return completePartClip(clip);
    return placedSource(clip.file) == PlacedSource::original && elastic::validate(clip).wasOk() &&
           partFit::backingAnchors(clip).has_value();
}

Range<double> partClipDestination(const Clip& clip)
{
    return {clip.beat, clip.beat + clip.length};
}

bool samePartMap(const Clip& a, const Clip& b)
{
    const auto near = [](double first, double second) { return std::abs(first - second) < 1.e-9; };
    const auto& left = a.elastic.markers;
    const auto& right = b.elastic.markers;
    return a.file == b.file && near(a.beat, b.beat) && near(a.length, b.length) && near(a.offset, b.offset) &&
           a.elastic.pitchSemitones == b.elastic.pitchSemitones && left.size() == right.size() &&
           std::equal(left.begin(), left.end(), right.begin(), [&](const auto& x, const auto& y) {
               return near(x.beat, y.beat) && near(x.sourceSeconds, y.sourceSeconds) &&
                      near(x.tempoRatioToNext, y.tempoRatioToNext);
           });
}

String placedPartFingerprint(const Clip& clip, bool portable = false)
{
    MemoryOutputStream bytes;
    const auto number = [&](double value) {
        if (portable) bytes.writeString(savedPartNumber(value));
        else bytes.writeDouble(value);
    };
    const auto serialized = [&](const var& value) {
        return portable ? JSON::toString(value, true) : JSON::toString(value, true, 17);
    };
    bytes.writeString(clip.id);
    bytes.writeString(clip.file);
    number(clip.beat);
    number(clip.length);
    number(clip.offset);
    bytes.writeString(serialized(clipGain::encode(clip.gain)));
    bytes.writeString(serialized(elastic::encode(clip)));
    bytes.writeBool(clip.partFit.has_value());
    if (clip.partFit)
    {
        const auto& fit = *clip.partFit;
        bytes.writeString(fit.clipId);
        bytes.writeString(fit.source);
        bytes.writeString(fit.requestId);
        bytes.writeString(fit.audioSHA256);
        bytes.writeInt64(fit.frames.getStart());
        bytes.writeInt64(fit.frames.getEnd());
        bytes.writeInt64(fit.sourceFrames);
        bytes.writeInt64(fit.sourceBytes);
        number(fit.sampleRate);
        number(fit.pitchSemitones);
        bytes.writeInt(fit.channels);
        number(fit.destination.getStart());
        number(fit.destination.getEnd());
        for (const auto& anchor : fit.anchors)
        {
            bytes.writeInt64(anchor.sourceFrame);
            number(anchor.projectBeat);
        }
    }
    return SHA256(bytes.getData(), bytes.getDataSize()).toHexString();
}

PartFitMetadata makePartFitMetadata(const Clip& clip, const ComparedTake& source, const TakeExcerpt& excerpt)
{
    return {clip.id, clip.file, source.requestId, source.audioSHA256, excerpt.frames, source.source.frames,
            source.source.bytes, source.source.sampleRate, excerpt.pitchSemitones, source.source.channels,
            partClipDestination(clip), excerpt.fitAnchors};
}

Result legacyPartSource(const Session& session, const Clip& clip, const ComparedTake& source)
{
    const auto receipt = JSON::parse(source.audio.getSiblingFile("take.json"));
    const auto hash = text(receipt["audioDelivery"], "sha256");
    if (hash.isNotEmpty())
        return hash == source.audioSHA256 ? Result::ok() : bad("The original take audio changed on disk.");
    // Older Lyria receipts lack a source digest. Only earlier project verification can establish the original bytes.
    projectMedia::Audit audit;
    if (auto result = projectMedia::scan(session, audit); result.failed()) return result;
    if (std::none_of(audit.entries.begin(), audit.entries.end(), [&](const auto& entry) {
            return entry.path == clip.file && entry.status == projectMedia::Status::verified &&
                   entry.expectedSha256 == source.audioSHA256;
        }))
        return bad("The older fit has no verified original audio identity. Open the saved take to fit it again.");
    return Result::ok();
}

Result legacyPartExcerpt(const Clip& clip, const ConductorMap& clock, const ComparedTake& source, TakeExcerpt& excerpt)
{
    const auto& marks = clip.elastic.markers;
    const auto frameAt = [&](double seconds) -> std::optional<int64> {
        const auto native = seconds * source.source.sampleRate;
        if (!std::isfinite(native) || native < 0. || native > double(source.source.frames) + 1.e-4) return {};
        const auto frame = int64(std::llround(native));
        if (std::abs(native - double(frame)) > 1.e-4) return {};
        return frame;
    };
    const auto start = frameAt(marks.front().sourceSeconds), end = frameAt(marks.back().sourceSeconds);
    if (!start || !end || *end <= *start)
        return bad("The older warp does not preserve exact source frame boundaries.");
    TakeExcerpt recovered{source.source, {*start, *end}, {}, clip.elastic.pitchSemitones};
    for (size_t i = 1; i + 1 < marks.size(); ++i)
    {
        const auto& left = marks[i - 1];
        const auto& mark = marks[i];
        const auto& right = marks[i + 1];
        const auto beat = clip.beat + mark.beat;
        const auto before = clip.beat + left.beat, next = clip.beat + right.beat;
        const bool tempoBoundary = std::abs(clock.nextTempoBeat(before) - beat) < 1.e-9;
        const auto frame = frameAt(mark.sourceSeconds);
        if (tempoBoundary)
        {
            const auto expected = left.sourceSeconds + (right.sourceSeconds - left.sourceSeconds) *
                (clock.secondsBetween(before, beat) / clock.secondsBetween(before, next));
            if (std::abs(expected - mark.sourceSeconds) < 1.e-10)
            {
                if (frame) return bad("An older warp mark could be a tempo boundary or a fit anchor. Use Warp to edit it.");
                continue;
            }
        }
        if (!frame) return bad("The older warp has a mark outside the original source frame grid.");
        if (recovered.fitAnchors.size() >= maxTakeFitAnchors) return bad("The older warp has too many fit anchors to reopen.");
        recovered.fitAnchors.push_back({*frame, beat});
    }
    excerpt = std::move(recovered);
    return Result::ok();
}
} // namespace

bool isPlacedInstrumentFitCandidate(const Clip& clip)
{
    return reviewablePartClip(clip) && (clip.partFit.has_value() || clip.name.endsWith(" - excerpt"));
}

Result retainPlacedInstrumentFit(const Session& session, const Take& take, const TakeExcerpt& excerpt, Clip& clip)
{
    if (!completePartClip(clip)) return bad("Only a complete instrument fit can retain its reviewed settings.");
    ComparedTake source;
    Take authenticated;
    if (auto result = captureComparedTake(session, take, source, &authenticated); result.failed()) return result;
    if (!reviewedFitRole(authenticated.brief)) return bad("This original take has no reviewed audio fit.");
    Clip recreated;
    if (auto result = prepareExcerptFit(session, authenticated, partClipDestination(clip), excerpt, ConductorMap(session), recreated);
        result.failed()) return result;
    if (!samePartMap(clip, recreated) || (excerpt.clipTrimDb && clip.gain.trimDb != recreated.gain.trimDb) ||
        (excerpt.edgeFades && (!(clip.gain.fadeIn == recreated.gain.fadeIn) || !(clip.gain.fadeOut == recreated.gain.fadeOut))))
        return bad("The fitted clip no longer matches the reviewed source, timing, level or fades.");
    clip.partFit = makePartFitMetadata(clip, source, excerpt);
    return Result::ok();
}

Result reopenPlacedInstrumentFit(const Session& session, const String& trackId, const String& clipId,
                                 PlacedInstrumentFit& output)
{
    const auto [track, item] = cueClip(session, trackId, clipId);
    if (track < 0) return bad("This placed audio clip is unavailable or frozen.");
    const auto& clip = session.tracks[size_t(track)].clips[size_t(item)];
    if (!reviewablePartClip(clip)) return bad("This clip's current warp does not match an instrument fit. Use Warp for separate edits.");
    if (auto result = validateConductor(session); result.failed()) return result;
    const ConductorMap clock(session);
    PlacedInstrumentFit review;
    review.trackId = trackId;
    review.clipId = clipId;
    review.destination = partClipDestination(clip);
    auto& [take, target, excerpt] = review.reviewed;
    Take found;
    if (auto result = readPlacedTakeSource(session.folder, clip, found); result.failed()) return result;
    if (auto result = captureComparedTake(session, found, review.source, &take); result.failed()) return result;
    const auto role = reviewedFitRole(take.brief);
    if (!role || (!clip.partFit && *role == InstrumentRole::importedAudio))
        return bad("Open a reviewed fit or use Warp to edit this clip.");
    if (auto result = describeInstrumentPartClipFit(session, *role, {trackId, clipId}, target);
        result.failed()) return result;
    if (clip.partFit)
    {
        const auto fit = partFit::visibleFit(clip, clock);
        const auto& source = review.source.source;
        if (!fit || fit->requestId != take.requestId || fit->audioSHA256 != review.source.audioSHA256 ||
            fit->sampleRate != source.sampleRate || fit->sourceFrames != source.frames || fit->sourceBytes != source.bytes ||
            fit->channels != source.channels)
            return bad("The placed fit no longer matches its original audio or beat anchors.");
        excerpt = {source, fit->frames, fit->anchors, fit->pitchSemitones};
    }
    else
    {
        if (clip.name != take.brief.title + " - excerpt")
            return bad("The older clip has no identifiable reviewed part fit.");
        if (auto result = legacyPartSource(session, clip, review.source); result.failed()) return result;
        if (auto result = legacyPartExcerpt(clip, clock, review.source, excerpt); result.failed()) return result;
        Clip recreated;
        if (auto result = prepareExcerptFit(session, take, review.destination, excerpt, clock, recreated); result.failed()) return result;
        if (!samePartMap(clip, recreated)) return bad("The clip's current warp no longer matches the reviewed fit.");
    }
    excerpt.clipTrimDb = clip.gain.trimDb;
    excerpt.edgeFades = editablePartEdgeFades(clip, clock);
    if (!review.source.filesMatch()) return bad("The original take changed. Open the fit again.");
    review.conductor = cueConductor(session);
    review.fitSHA256 = placedPartFingerprint(clip);
    review.portableFitSHA256 = placedPartFingerprint(clip, true);
    review.trimBypassed = clip.gain.bypassed;
    output = std::move(review);
    return Result::ok();
}

Result validatePlacedInstrumentFit(const Session& session, const PlacedInstrumentFit& review, int& track, int& clip)
{
    const auto [channel, item] = cueClip(session, review.trackId, review.clipId);
    if (channel < 0) return bad("This placed audio clip is unavailable or frozen.");
    const auto& live = session.tracks[size_t(channel)].clips[size_t(item)];
    if (!reviewablePartClip(live) || review.destination != partClipDestination(live) ||
        review.fitSHA256 != placedPartFingerprint(live) || review.conductor != cueConductor(session))
        return bad("The placed clip or its tempo changed. Open the fit again.");
    if (session.folder.getChildFile(live.file) != review.source.audio || !review.source.filesMatch())
        return bad("The original take changed. Open the fit again.");
    track = channel;
    clip = item;
    return Result::ok();
}

bool canTryPlacedInstrumentAlternate(const PlacedInstrumentFit& review, const Take& candidate)
{
    const auto& brief = candidate.brief;
    if (candidate.audio == File{} || candidate.audio == review.source.audio || candidate.requestId.isEmpty()) return false;
    if (review.reviewed.target.role == InstrumentRole::importedAudio)
        return brief.provider == GenerationProvider::localAudio;
    if (!brief.instrumentPart)
        return reviewedFitRole(brief) == review.reviewed.target.role;
    return brief.provider == GenerationProvider::stableAudio &&
           brief.instrumentSource == InstrumentSource::loop &&
           validInstrumentPart(*brief.instrumentPart) && brief.instrumentPart->scope != InstrumentPartScope::song &&
           brief.instrumentPart->role == review.reviewed.target.role;
}

namespace
{
Result verifyOriginalPartIdentity(const Session& session, const ComparedTake& source)
{
    String audioHash, recordHash;
    if (auto result = fingerprintTake(source.audio, source.source, audioHash); result.failed()) return result;
    if (auto result = cueChoiceRecordHash(session, source.audio.getSiblingFile("take.json"), recordHash); result.failed())
        return result;
    if (audioHash != source.audioSHA256 || recordHash != source.takeRecordSHA256 || !source.filesMatch())
        return bad("The original take changed. Open the fit again.");
    return Result::ok();
}
} // namespace

Result capturePlacedInstrumentAlternate(const Session& session, const PlacedInstrumentFit& review, const Take& candidate,
                                        ComparedTake& output)
{
    int track = -1, clip = -1;
    if (auto result = validatePlacedInstrumentFit(session, review, track, clip); result.failed()) return result;
    if (!canTryPlacedInstrumentAlternate(review, candidate))
        return bad(review.reviewed.target.role == InstrumentRole::importedAudio ? "Choose a different imported take."
                       : "Choose a different saved Stable Audio instrument part with the same role.");

    ComparedTake source;
    Take authenticated;
    if (auto result = captureComparedTake(session, candidate, source, &authenticated); result.failed()) return result;
    if (!canTryPlacedInstrumentAlternate(review, authenticated))
        return bad("The saved alternative no longer matches the placed instrument role.");
    const auto delivery = JSON::parse(source.audio.getSiblingFile("take.json"))["audioDelivery"];
    if (text(delivery, "sha256") != source.audioSHA256 || int64(delivery["bytes"]) != source.source.bytes ||
        !source.filesMatch())
        return bad("The alternate audio does not match its original saved delivery.");
    output = std::move(source);
    return Result::ok();
}

Result revisePlacedInstrumentFit(Session& session, const PlacedInstrumentFit& review, const TakeExcerpt& excerpt,
                                 int& track, int& clip)
{
    return revisePlacedInstrumentFit(session, review, review.reviewed.take, excerpt, track, clip);
}

Result revisePlacedInstrumentFit(Session& session, const PlacedInstrumentFit& review, const Take& candidate,
                                 const TakeExcerpt& excerpt, int& track, int& clip, const ComparedTake* candidateProof)
{
    int channel = -1, item = -1;
    if (auto result = validatePlacedInstrumentFit(session, review, channel, item); result.failed()) return result;
    auto& live = session.tracks[size_t(channel)].clips[size_t(item)];
    const bool replacing = candidate.audio != review.source.audio || candidate.requestId != review.source.requestId;
    const auto& baseline = review.reviewed.excerpt;
    const bool refitting = replacing || excerpt.frames != baseline.frames || excerpt.fitAnchors != baseline.fitAnchors;
    const bool changeFades = excerpt.edgeFades && excerpt.edgeFades != baseline.edgeFades;
    if (changeFades && !baseline.edgeFades)
        return bad("Edit the existing clip fades from the arrangement before changing them in this fit.");
    if (!refitting && !changeFades &&
        excerpt.pitchSemitones == baseline.pitchSemitones && excerpt.clipTrimDb.value_or(live.gain.trimDb) == live.gain.trimDb)
        return bad("The reviewed fit has no changes.");
    auto changedAlternate = [] { return bad("The alternate take or its saved record changed. Review it again."); };
    if (replacing && candidateProof &&
        (candidateProof->audio != candidate.audio || candidateProof->requestId != candidate.requestId ||
         !candidateProof->filesMatch()))
        return changedAlternate();
    ComparedTake alternate;
    if (replacing)
    {
        if (auto result = capturePlacedInstrumentAlternate(session, review, candidate, alternate); result.failed()) return result;
        if (candidateProof && (candidateProof->audioSHA256 != alternate.audioSHA256 ||
                               candidateProof->takeRecordSHA256 != alternate.takeRecordSHA256 ||
                               !candidateProof->filesMatch()))
            return changedAlternate();
    }
    auto next = live;
    if (refitting)
    {
        const ConductorMap clock(session);
        Clip fitted;
        if (auto result = prepareExcerptFit(session, replacing ? candidate : review.reviewed.take, review.destination, excerpt,
                                            clock, fitted); result.failed()) return result;
        if (!replacing && fitted.file != live.file) return bad("The fit must keep its original audio source.");
        next.file = fitted.file;
        next.offset = fitted.offset;
        next.elastic = std::move(fitted.elastic);
        if (replacing)
            if (auto result = clipGain::transferForFittedSourceReplacement(live, next, clock); result.failed()) return result;
    }
    else
    {
        ExcerptSource source;
        if (auto audio = inspectExcerpt(session.folder, review.reviewed.take, excerpt, source); audio.failed()) return audio;
        if (auto pitch = elastic::setPitch(next, excerpt.pitchSemitones); pitch.failed()) return pitch;
    }
    if (auto result = verifyOriginalPartIdentity(session, review.source); result.failed()) return result;
    if (replacing && !alternate.filesMatch()) return changedAlternate();
    if (excerpt.clipTrimDb)
        if (auto level = clipGain::setTrim(next, *excerpt.clipTrimDb); level.failed()) return level;
    if (changeFades)
        if (auto fades = applyPartEdgeFades(next, ConductorMap(session), *excerpt.edgeFades); fades.failed()) return fades;
    if (refitting || !next.partFit)
        next.partFit = makePartFitMetadata(next, replacing ? alternate : review.source, excerpt);
    else
    {
        next.partFit->clipId = next.id;
        next.partFit->pitchSemitones = next.elastic.pitchSemitones;
    }
    live = std::move(next);
    track = channel;
    clip = item;
    return Result::ok();
}

Job::Job() : Thread("Lyria generation") {}
Job::~Job()
{
    cancelRequest();
    waitForThreadToExit(-1);
}
bool Job::start(const File &project, Brief input, String apiKey, Completion callback)
{
    if (isThreadRunning() || !lyriaSource(input))
        return false;
    folder = project;
    brief = std::move(input);
    key = std::move(apiKey);
    complete = std::move(callback);
    return startThread();
}
void Job::cancelRequest()
{
    {
        std::lock_guard<std::mutex> lock(networkMutex);
        signalThreadShouldExit();
    }
    networkWake.notify_all();
}

namespace
{
struct Progress final : WebInputStream::Listener
{
    explicit Progress(std::function<bool()> stop) : shouldStop(std::move(stop)) {}
    bool postDataSendProgress(WebInputStream &, int, int) override { return !shouldStop(); }
    std::function<bool()> shouldStop;
};

bool policyRefusal(const var &details)
{
    auto reason = text(details, "status") + " " + text(details, "message");
    return reason.containsIgnoreCase("prohibited_content") || reason.containsIgnoreCase("safety filter") ||
           reason.containsIgnoreCase("content policy") || reason.containsIgnoreCase("blocked for safety");
}
} // namespace

Result Job::perform(Take &out, Receipt &receipt)
{
    if (threadShouldExit())
        return bad("Generation canceled.");
    if (key.isEmpty() || key.length() > 512)
        return bad("Enter a valid Google AI Studio API key.");
    for (auto c : key)
        if (c < 33 || c > 126)
            return bad("The API key contains whitespace or an unsupported character.");
    if (brief.direction.trim().isEmpty() && brief.scoreGuide.trim().isEmpty() && brief.harmonyGuide.text.trim().isEmpty() &&
        brief.rhythmGuide.text.trim().isEmpty() && brief.arrangement.empty() && brief.images.empty())
        return bad("Describe the music you want to generate.");
    if (auto result = validateArrangement(brief); result.failed())
        return result;
    auto url = URL(endpoint).withPOSTData(std::exchange(receipt.payload, {}));
    auto stream = std::make_shared<WebInputStream>(url, true);
    stream->withCustomRequestCommand("POST")
        .withConnectionTimeout(240000)
        .withNumRedirectsToFollow(0)
        .withExtraHeaders("Content-Type: application/json\r\nApi-Revision: " + String(apiRevision) + "\r\nx-goog-api-key: " + key +
                          "\r\n");

    // The native connection timeout is per I/O operation. Enforce a total deadline
    // separately, and let the worker cancel blocking I/O without blocking the UI.
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::minutes(8);
    std::atomic<bool> timedOut{false};
    bool finished = false;
    std::thread watchdog([&] {
        std::unique_lock<std::mutex> lock(networkMutex);
        const auto signalled =
            networkWake.wait_until(lock, deadline, [&] { return finished || threadShouldExit(); });
        if (finished)
            return;
        timedOut.store(!signalled);
        lock.unlock();
        stream->cancel();
    });
    ScopeGuard joinWatchdog{[&] {
        {
            std::lock_guard<std::mutex> lock(networkMutex);
            finished = true;
        }
        networkWake.notify_all();
        watchdog.join();
    }};
    const auto stopping = [&] { return threadShouldExit() || timedOut.load() || Clock::now() >= deadline; };
    const auto stopped = [&] {
        return bad(threadShouldExit() ? "Generation canceled."
                                      : "Generation timed out. Check your Google project before retrying.");
    };
    Progress progress(stopping);
    if (!stream->connect(&progress))
    {
        if (stopping())
            return stopped();
        if (stream->getStatusCode() <= 0)
            return bad("Could not reach Google. Check the network connection.");
    }
    if (stopping())
        return stopped();
    const int status = stream->getStatusCode();
    if (status <= 0)
        return bad("Google did not return an HTTP response.");
    set(receipt.record, "httpStatus", status);
    bool success = status >= 200 && status < 300;
    var interaction;
    {
        const auto limit = success ? maximumResponse : int64(errorLimit);
        if (success && stream->getTotalLength() > limit)
            return bad("Google's response exceeded the supported take size.");
        MemoryOutputStream payload;
        std::array<char, 65536> chunk;
        while (int64(payload.getDataSize()) < limit)
        {
            if (stopping())
                break;
            const auto size = int(jmin(int64(chunk.size()), limit - int64(payload.getDataSize())));
            int n = stream->read(chunk.data(), size);
            if (n <= 0)
                break;
            payload.write(chunk.data(), size_t(n));
        }
        if (success && int64(payload.getDataSize()) == limit && stream->read(chunk.data(), 1) > 0)
            return bad("Google's response exceeded the supported take size.");
        const auto parse = JSON::parse(payload.toUTF8(), interaction);
        if (parse.failed() && stopping())
            return stopped();
        if (success && parse.failed())
            return bad("Google's response was incomplete or invalid.");
    }
    if (!success || interaction.getProperty("error", {}).isObject() ||
        (text(interaction, "status").isNotEmpty() && text(interaction, "status") != "completed"))
    {
        const auto details = errorDetails(interaction, status, key);
        set(receipt.record, "error", details);
        if (policyRefusal(details))
            set(receipt.record, "serviceOutcome", "rejected");
        else if (text(interaction, "status") == "cancelled")
            set(receipt.record, "serviceOutcome", "cancelled");
        return bad(serviceError(interaction, status, key));
    }
    // A complete response has arrived. Keep the delivered audio even if the
    // user presses Cancel while its outputs are being decoded and committed.
    {
        std::lock_guard<std::mutex> lock(networkMutex);
        finished = true;
    }
    networkWake.notify_all();
    const auto id = safeLine(text(interaction, "id"), key, 160);
    if (id.isNotEmpty())
        set(receipt.record, "interactionId", id);
    return receive(folder, brief, interaction, out, &receipt);
}

void Job::run()
{
    Receipt receipt;
    Take take;
    auto result = beginReceipt(folder, brief, receipt, key);
    if (result.wasOk())
    {
        try
        {
            result = perform(take, receipt);
        }
        catch (const std::exception &)
        {
            result = bad("The generation could not be processed on this computer.");
        }
        String status = "completed";
        if (result.failed())
        {
            const auto remote = text(receipt.record, "serviceOutcome");
            status = result.getErrorMessage() == "Generation canceled." ? "cancelled" :
                     remote.isNotEmpty() ? remote : "failed";
        }
        const auto saved =
            finishReceipt(receipt, status, result.getErrorMessage(), result.wasOk() ? &take : nullptr);
        if (saved.failed())
        {
            const auto audio =
                take.directory == File() ? String() : " The generated audio is saved in the project.";
            result = bad(saved.getErrorMessage() + audio);
        }
    }
    key.clear();
    MessageManager::callAsync([done = std::move(complete), result, t = std::move(take)]() mutable {
        if (done)
            done(result, std::move(t));
    });
}
} // namespace studio::lyria
