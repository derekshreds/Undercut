#include "../Source/Model/PitchMidi.h"
#include "../Source/Model/Conductor.h"
#include "../Source/Model/ProjectTransfer.h"
#include "../Source/AI/StableAudio.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
constexpr int rate = 48000;
constexpr double fileOffset = .15;

void require(bool ok, const String& why)
{
    if (!ok) throw std::runtime_error(why.toStdString());
}
void expect(Result status) { require(status.wasOk(), status.getErrorMessage()); }

double sine(double frequency, double seconds)
{
    return std::sin(MathConstants<double>::twoPi * frequency * seconds);
}
MemoryBlock testStem()
{
    MemoryBlock out;
    std::unique_ptr<OutputStream> stream = std::make_unique<MemoryOutputStream>(out, false);
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions()
        .withSampleRate(rate).withNumChannels(2).withBitsPerSample(32));
    AudioBuffer<float> pcm(2, 4 * rate);
    struct Segment { double start, end; int midi; double level; bool rich; };
    const Segment notes[]{{.115, .37, 28, .36, true}, {.458, .65, 28, .16, true},
                          {.65, .855, 33, .3, true}, {.945, 1.255, 21, .31, false},
                          {1.38, 1.51, 81, .27, false}, {1.64, 1.78, 96, .26, false}};
    uint32_t noise = 509;
    for (int frame = 0; frame < pcm.getNumSamples(); ++frame)
    {
        const double t = double(frame) / rate - fileOffset;
        double value = 0.;
        for (const auto& note : notes)
        {
            if (t < note.start || t >= note.end) continue;
            const auto freq = 440. * std::exp2((note.midi - 69.) / 12.);
            const auto phase = t - note.start;
            const auto attack = std::min(1., phase / .004), release = std::min(1., (note.end - t) / .004);
            auto wave = sine(freq, phase);
            if (note.rich) wave = .47 * wave + .89 * sine(freq * 2., phase) + .33 * sine(freq * 3., phase) + .22 * sine(freq * 4., phase);
            value = note.level * wave * attack * release;
        }
        if (t >= 1.93 && t < 2.18)
        {
            noise = 1664525u * noise + 1013904223u;
            value = .29 * double(int32_t(noise)) / std::numeric_limits<int32_t>::max();
        }
        if (t >= 2.27 && t < 2.6) value = .23 * (sine(55., t) + sine(65.406391325, t));
        if (t >= 2.735 && t < 3.185)
        {
            const auto articulation = t < 2.915 ? .22 : t < 2.955 ? .09 : .27;
            value = articulation * (sine(82.40688923, t) + .47 * sine(82.40688923 * 2., t));
        }
        pcm.setSample(0, frame, float(value));
        pcm.setSample(1, frame, float(-.74 * value));
    }
    require(writer && writer->writeFromAudioSampleBuffer(pcm, 0, pcm.getNumSamples()), "Could not create the pitched test audio");
    writer.reset();
    return out;
}

String description(const pitchMidi::Review& review)
{
    String result;
    for (const auto& note : review.notes)
        result += String(note.pitch) + "@" + String(note.startSeconds, 3) + "–" + String(note.endSeconds, 3) +
                  " " + String(note.velocity, 3) + "  ";
    return result;
}
} // namespace

void checkPitchMidi()
{
    std::error_code error;
    auto temp = std::filesystem::temp_directory_path(error);
    require(!error, "Could not allocate the pitched fixture workspace");
    const auto scratch = File(String::fromUTF8(temp.u8string().c_str())).getChildFile("Undercut pitched checks " + Uuid().toString());
    const ScopeGuard cleanup{[&] { scratch.deleteRecursively(); }};
    Session song;
    song.name = "Offline monophonic pitch";
    song.folder = scratch.getChildFile("Project");
    song.bpm = 120.;
    song.bars = 8;
    song.tempos = {{4., 104., true}, {10., 144., false}};
    expect(createLayout(song.folder));
    const ConductorMap clock(song);
    const auto raw = testStem();
    Clip clip;
    clip.name = "Cropped analog phrase";
    clip.file = "Sources/Audio/Audio phrase.wav";
    clip.beat = 4.125;
    clip.offset = fileOffset;
    clip.length = clock.beatAfterSeconds(clip.beat, 3.30) - clip.beat;
    clip.gain.trimDb = -3.f;
    auto source = song.folder.getChildFile(clip.file);
    require(source.replaceWithData(raw.getData(), raw.getSize()), "Could not write the known analog phrase");
    const auto originalHash = SHA256(source).toHexString();
    auto audio = makeTrack("audio", "Audio source", 0);
    audio.pan = -1.f;
    audio.gain = 0.f;
    audio.mute = true;
    audio.clips.push_back(clip);
    auto midi = makeTrack("midi", "Editable destination", 1);
    song.tracks = {audio, midi};

    pitchMidi::Review review;
    const auto preview = scratch.getChildFile("Dry review.wav");
    expect(pitchMidi::analyse(song, 0, 0, review, {}, preview));
    require(preview.existsAsFile() && review.beats == Range<double>(clip.beat, clip.beat + clip.length),
            "Detector lost its exact dry preview or placed start");
    auto reader = std::unique_ptr<AudioFormatReader>(WavAudioFormat().createReaderFor(preview.createInputStream().release(), true));
    require(reader && reader->sampleRate == 48000. && reader->usesFloatingPointData && reader->numChannels == 2 &&
            reader->lengthInSamples == clock.beatToFrame(clip.beat + clip.length, rate) - clock.beatToFrame(clip.beat, rate),
            "Dry audition did not contain the exact source and intended PCM range");
    reader.reset();
    const std::array wanted{28, 28, 33, 21, 81, 96, 40, 40};
    const std::array starts{.115, .458, .65, .945, 1.38, 1.64, 2.735, 2.955};
    const std::array ends{.37, .65, .855, 1.255, 1.51, 1.78, 2.955, 3.185};
    require(review.notes.size() == wanted.size(), "Wrong pitched count or false pitch in noise/chord. " + description(review));
    for (size_t i = 0; i < wanted.size(); ++i)
    {
        const auto& actual = review.notes[i];
        require(actual.pitch == wanted[i] && std::abs(actual.startSeconds - starts[i]) <= .025 &&
                std::abs(actual.endSeconds - ends[i]) <= .03,
                "Sub, harmonics, note change, or timing deviated from the fixture. " + description(review));
    }
    require(review.notes[0].velocity > review.notes[1].velocity + .15f, "The lighter repeated note lost its measured accent");

    auto edited = review;
    edited.notes[1].pitch += 1;
    edited.notes[1].velocity = 57.f / 127.f;
    edited.notes[1].startSeconds = .474;
    edited.notes[5].enabled = false;
    edited.notes.push_back({1.66, 1.72, 94, .75f, 0.f});
    pitchMidi::Placement placed;
    const pitchMidi::Options options{midi.id, "Reviewed analog MIDI"};
    auto conflict = edited;
    conflict.notes.push_back({.25, .3, 60, .5f, 0.f});
    require(pitchMidi::insertReviewed(song, conflict, options, placed).failed() && song.tracks[1].clips.empty(),
            "Invalid overlapping notes changed the destination");
    auto stale = song;
    stale.tracks.front().clips.front().gain.trimDb = -5.f;
    require(pitchMidi::insertReviewed(stale, edited, options, placed).failed() && stale.tracks[1].clips.empty(),
            "Changed clip gain accepted an old dry-source review");
    stale = song;
    stale.tempos[0].bpm += 2.;
    require(pitchMidi::insertReviewed(stale, edited, options, placed).failed(), "Changed conductor accepted an old note review");
    require(pitchMidi::insertReviewed(song, edited, options, placed, [] { return true; }).failed() && song.tracks[1].clips.empty(),
            "Canceling insertion left a partial MIDI phrase");
    expect(pitchMidi::insertReviewed(song, edited, options, placed));
    require(placed.track == 1 && placed.clip == 0 && song.tracks[0].clips[0].id == clip.id &&
            SHA256(source).toHexString() == originalHash, "MIDI creation changed the original clip or PCM");
    const auto& converted = song.tracks[1].clips[0];
    require(converted.beat == clip.beat && converted.length == clip.length && converted.notes.size() == 8 &&
            converted.notes[1].pitch == 29 && converted.notes[1].velocity == 57.f / 127.f && converted.notes[5].pitch == 94,
            "Pitched MIDI did not use the edited notes, accent, or original arrangement span");
    require(std::abs(clock.secondsBetween(clip.beat, converted.beat + converted.notes[1].beat) - .474) < 1.e-10,
            "The editable note was quantized around the tempo ramp");
    require(pitchMidi::insertReviewed(song, edited, options, placed).failed() && song.tracks[1].clips.size() == 1,
            "A second phrase could overwrite the original MIDI destination");
    const auto archive = scratch.getChildFile("Pitched audio.undercutpack");
    const auto restored = scratch.getChildFile("Restored pitched audio");
    File manifest;
    Session recalled;
    expect(saveSession(song));
    expect(projectTransfer::pack(song, {}, archive, false));
    expect(projectTransfer::unpack(archive, restored, manifest));
    expect(loadSession(manifest, recalled));
    const auto& notes = recalled.tracks[1].clips[0].notes;
    require(notes.size() == converted.notes.size() && notes[1].pitch == 29 && notes[5].pitch == 94 &&
            std::abs(notes[1].beat - converted.notes[1].beat) < 1.e-12 &&
            SHA256(restored.getChildFile(clip.file)).toHexString() == originalHash,
            "Working recall changed the unquantized editable phrase or its audio source");

    lyria::Brief brief;
    brief.provider = lyria::GenerationProvider::stableAudio;
    brief.instrumentSource = lyria::InstrumentSource::oneShot;
    brief.seconds = 3;
    brief.title = "Saved local bass response";
    brief.direction = "One isolated bass sample.";
    stableAudio::Preview request;
    expect(stableAudio::preview(song.folder, brief, request));
    lyria::Receipt receipt;
    const auto job = String::repeatedString("a7", 32);
    expect(lyria::beginProviderReceipt(song.folder, brief,
        {stableAudio::model, request.endpointUrl, request.prompt, request.payloadSHA256}, receipt));
    expect(lyria::rememberProviderJob(receipt, job));
    lyria::Take take;
    expect(lyria::receiveProviderAudio(song.folder, brief, raw, "audio/wav", job, take, receipt));
    expect(lyria::finishReceipt(receipt, "completed", {}, &take, job));
    lyria::ExcerptSource takeSource;
    expect(lyria::inspectExcerptSource(song.folder, take, takeSource));
    const lyria::TakeExcerpt excerpt{takeSource, {int64(rate * fileOffset), int64(rate * (1.29 + fileOffset))}};
    Session reference;
    expect(lyria::prepareTakeTriggerReference(song, take, excerpt, 14.375, reference));
    pitchMidi::Review generated;
    expect(pitchMidi::analyse(reference, 0, 0, generated));
    require(generated.notes.size() == 4 && generated.notes.front().pitch == 28 && generated.notes.back().pitch == 21,
            "Saved take analysis altered the selected native range. " + description(generated));
    expect(pitchMidi::insertReviewedTake(song, reference, generated, options, placed));
    require(song.tracks[1].clips[1].beat == 14.375 && SHA256(take.audio).toHexString() == SHA256(raw).toHexString(),
            "The take-derived phrase did not keep its reviewed cursor or exact original return");
    const auto owned = scratch.getChildFile("Canceled preview.wav");
    int checks = 0;
    require(pitchMidi::analyse(song, 0, 0, generated, [&] { return ++checks > 5; }, owned).failed() && !owned.exists(),
            "Canceled analysis left a caller preview behind");
    auto changedBytes = raw;
    static_cast<char*>(changedBytes.getData())[changedBytes.getSize() - 1] ^= 1;
    auto spare = makeTrack("midi", "Unoccupied target", 2);
    song.tracks.push_back(spare);
    require(source.replaceWithData(changedBytes.getData(), changedBytes.getSize()) &&
            pitchMidi::insertReviewed(song, review, {spare.id, {}}, placed).failed() && song.tracks.back().clips.empty(),
            "Same-size source replacement accepted an old review");
}
} // namespace studio
