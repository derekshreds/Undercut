#include "Builtins.h"
#include "PublishFile.h"
#include "Session.h"
#include <array>
#include <cmath>
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio
{
namespace
{
using namespace juce;
constexpr double rate = 44100.0, tempo = 108.0, secondsPerBeat = 60.0 / tempo;
constexpr double tau = MathConstants<double>::twoPi;
constexpr std::array<int, 4> roots{38, 34, 41, 36}; // Dm9, Bbmaj9, Fmaj9, Cadd9
using Audio = AudioBuffer<float>;

struct Phrase
{
    const char *name;
    double beat, length;
};

// Hits use beat-relative positions so pickups and swung subdivisions stay aligned when exported as stems.
template <typename Sound> void addHit(Audio &audio, double beat, double seconds, Sound &&sound)
{
    const int first = roundToInt(beat * secondsPerBeat * rate);
    if (first < 0 || first >= audio.getNumSamples())
        return;
    const int n = jmin(audio.getNumSamples() - first, roundToInt(seconds * rate));
    auto *left = audio.getWritePointer(0, first);
    auto *right = audio.getWritePointer(1, first);
    for (int i = 0; i < n; ++i)
    {
        const auto sample = sound(i / rate);
        const float edge = (float)jmin(1., (n - 1 - i) / 90.);
        left[i] += sample[0] * edge;
        right[i] += sample[1] * edge;
    }
}

void kick(Audio &audio, double beat, double velocity)
{
    addHit(audio, beat, .38,
           [velocity](double t)
           {
               const double phase = 46. * t + 2.4 * (1. - std::exp(-39. * t));
               const auto value = (float)(velocity * .82 * std::exp(-11.5 * t) * std::sin(tau * phase));
               return std::array<float, 2>{value, value};
           });
}

void snare(Audio &audio, double beat, double velocity, Random &random)
{
    double last = 0;
    addHit(audio, beat, .22,
           [&](double t)
           {
               const auto noise = random.nextDouble() * 2. - 1.;
               const auto crack = (noise - .67 * last) * .38;
               last = noise;
               const auto body = .18 * std::sin(tau * (165. * t + .7 * (1. - std::exp(-35. * t))));
               const auto env = velocity * (1. - std::exp(-2400. * t)) * std::exp(-23. * t);
               return std::array<float, 2>{(float)((body + crack) * env), (float)((body + .92 * crack) * env)};
           });
}

void drums(Audio &audio, const Phrase &p, Random &random)
{
    if (p.beat == 15.5)
    {
        snare(audio, 0., .38, random);
        snare(audio, .25, .58, random);
        return;
    }
    for (int beat = 0; beat < p.length; ++beat)
    {
        const int time = (int)p.beat + beat;
        kick(audio, beat, time % 4 == 0 ? 1. : .88);
        if (time % 2 == 1)
            snare(audio, beat + .014, time % 4 == 3 ? .96 : .87, random);
        if (p.beat >= 16 && time % 8 == 6)
            kick(audio, beat + .75, .52);
        if (p.beat >= 16 && time % 8 == 3)
            snare(audio, beat + .77, .22, random);
        if (time == 31)
            snare(audio, beat + .5, .46, random);
    }
}

void hat(Audio &audio, double beat, double velocity, bool open, int side, Random &random)
{
    double last = 0;
    addHit(audio, beat, open ? .20 : .075,
           [&](double t)
           {
               const auto noise = random.nextDouble() * 2. - 1.;
               const auto high = (noise - last) * .56 + .10 * std::sin(tau * 7121. * t);
               last = noise;
               const auto x = (float)(high * velocity * .38 * (1. - std::exp(-3200. * t)) *
                                      std::exp(-(open ? 22. : 85.) * t));
               return std::array<float, 2>{x * (side ? .73f : .91f), x * (side ? .91f : .73f)};
           });
}

void hats(Audio &audio, const Phrase &p, Random &random)
{
    for (int eighth = 0; eighth * .5 < p.length; ++eighth)
    {
        const int time = (int)(2. * p.beat) + eighth;
        const bool offbeat = (time % 2) != 0;
        const bool open = offbeat && (time % 8 == 7 || (p.beat >= 16 && time % 4 == 3));
        const double beat = eighth * .5 + (offbeat ? .023 : 0.);
        hat(audio, beat, offbeat ? .85 : .51, open, time % 4 < 2, random);
        if (time % 8 == 6 || (p.beat == 12 && offbeat))
            hat(audio, beat + .265, .35, false, time % 4 >= 2, random);
    }
}

void bass(Audio &audio, const Phrase &p)
{
    constexpr int intervals[]{0, 0, 7, 0, 0, 12, 7, 3, 0, 0, 7, 0, 0, 3, 7, 10};
    for (int eighth = 0; eighth * .5 < p.length; ++eighth)
    {
        const auto beat = eighth * .5;
        const int time = (int)(p.beat * 2.) + eighth;
        const int chord = jlimit(0, 3, time / 16);
        auto interval = intervals[time % 16];
        if (chord != 0 && interval == 3)
            interval = 4;
        if ((chord == 1 || chord == 2) && interval == 10)
            interval = 11;
        if (p.beat < 16. && time % 8 == 5)
            continue;
        const double frequency = MidiMessage::getMidiNoteInHertz(roots[(size_t)chord] + interval);
        const auto duration = (time % 4 == 0 ? .49 : .40) * secondsPerBeat;
        addHit(audio, beat, duration,
               [=](double t)
               {
                   const auto phase = tau * frequency * t;
                   const auto env =
                       (1. - std::exp(-155. * t)) * std::exp(-9.8 * t) * jlimit(0., 1., (duration - t) * 70.);
                   const auto x =
                       (float)((std::sin(phase) + .23 * std::sin(2. * phase) + .10 * std::sin(3. * phase)) *
                               env * .54);
                   return std::array<float, 2>{x, x};
               });
    }
}

Result addAudio(Track &track, const File &project, int sound, std::initializer_list<Phrase> phrases)
{
    for (const auto &phrase : phrases)
    {
        const auto relative = "Sources/Audio/" + String(phrase.name) + ".wav";
        const auto file = project.getChildFile(relative);
        if (!file.existsAsFile())
        {
            Audio audio(2, roundToInt(phrase.length * secondsPerBeat * rate));
            audio.clear();
            Random random(83277 + sound * 331 + (int)(phrase.beat * 37.));
            if (sound == 0)
                drums(audio, phrase, random);
            else if (sound == 1)
                hats(audio, phrase, random);
            else
                bass(audio, phrase);
            StagingFile temporary(file);
            std::unique_ptr<OutputStream> output = temporary.getFile().createOutputStream();
            const auto options =
                AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24);
            auto writer = output ? WavAudioFormat().createWriterFor(output, options) : nullptr;
            if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) ||
                !writer->flush())
                return Result::fail("Could not write demo source " + file.getFileName());
            writer.reset();
            if (!temporary.overwriteTargetFileWithTemporary())
                return Result::fail("Could not save " + relative);
        }
        Clip clip;
        clip.name = phrase.name;
        clip.beat = phrase.beat;
        clip.length = phrase.length;
        clip.file = relative;
        track.clips.push_back(std::move(clip));
    }
    return Result::ok();
}

void addKeys(Track &track, const Phrase &phrase)
{
    constexpr int notes[][8]{{74, 69, 65, 64, 72, 69, 77, 76},
                             {74, 69, 65, 62, 72, 69, 77, 74},
                             {72, 69, 67, 64, 76, 72, 79, 77},
                             {72, 67, 64, 62, 74, 67, 76, 72}};
    Clip clip;
    clip.name = phrase.name;
    clip.beat = phrase.beat;
    clip.length = phrase.length;
    for (int i = 0; i * .5 < phrase.length; ++i)
    {
        const int eighth = roundToInt(2. * phrase.beat) + i;
        if (eighth % 8 == 3 || eighth % 8 == 5 || (eighth >= 16 && eighth < 32 && eighth % 4 == 2))
            continue;
        const int chord = jmin(3, eighth / 16);
        const auto onset = i * .5 + (eighth % 2 ? .025 : 0.);
        const auto length = jmin(phrase.length - onset, eighth % 8 == 2 ? .69 : .31);
        if (length > 0)
            clip.notes.push_back({notes[chord][eighth % 8], onset, length, eighth % 4 == 0 ? .77f : .55f});
    }
    track.clips.push_back(std::move(clip));
}

void addPad(Track &track, const Phrase &phrase)
{
    constexpr int voicings[][4]{{53, 57, 60, 64}, {53, 57, 60, 62}, {52, 55, 57, 60}, {52, 55, 62, 67}};
    Clip clip;
    clip.name = phrase.name;
    clip.beat = phrase.beat;
    clip.length = phrase.length;
    for (int part = 0; part < 2; ++part)
    {
        const int chord = (int)(phrase.beat / 8.) + part;
        const double beat = part * 8.;
        for (int voice = 0; voice < 4; ++voice)
        {
            const auto start = beat + voice * .035;
            clip.notes.push_back({voicings[chord][voice], start, jmin(phrase.length - .55, beat + 7.55) - start,
                                  .54f + voice * .023f});
        }
    }
    track.clips.push_back(std::move(clip));
}
} // namespace

juce::Result makeDemo(const juce::File &directory, Session &destination, bool grouped)
{
    using namespace juce;
    Session s;
    s.folder = directory;
    s.name = "After Hours";
    s.artwork = "builtin:after-hours";
    s.bpm = tempo;
    s.bars = 8;
    s.loopStart = 16.;
    s.loopEnd = 32.;
    s.master = .81f;
    if (auto result = createLayout(directory); result.failed())
        return result;
    const StringArray names{"Kick & snare", "Top loop", "Sub bass", "Glass keys", "Night pad"};
    constexpr float gains[]{.66f, .46f, .56f, .38f, .40f};
    constexpr float pans[]{0.f, .22f, 0.f, -.18f, .10f};
    for (int i = 0; i < names.size(); ++i)
    {
        auto track = makeTrack(i < 3 ? "audio" : "midi", names[i], i);
        track.gain = gains[i];
        track.pan = pans[i];
        s.tracks.push_back(std::move(track));
    }
    if (auto r = addAudio(
            s.tracks[0], directory, 0,
            {{"Backbeat", 0, 14}, {"Snare pickup", 15.5, .5}, {"Full pocket", 16, 12}, {"Turnaround", 28, 4}});
        r.failed())
        return r;
    if (auto r = addAudio(s.tracks[1], directory, 1,
                          {{"Closed hats", 2, 10}, {"Hat lift", 12, 3}, {"Open shuffle", 16, 15.5}});
        r.failed())
        return r;
    if (auto r = addAudio(
            s.tracks[2], directory, 2,
            {{"Low pulse", 4, 4}, {"Walking bass", 8, 6.5}, {"Octave line", 16, 8}, {"Bass return", 24, 7.5}});
        r.failed())
        return r;
    auto &keys = s.tracks[3];
    keys.instrument = "vector";
    auto synth = createBuiltin(keys.instrument);
    for (int i = 0; i < synth->getNumPrograms(); ++i)
        if (synth->getProgramName(i) == "Layers / Copper Halo")
        {
            synth->setCurrentProgram(i);
            break;
        }
    juce::MemoryBlock patch;
    synth->getStateInformation(patch);
    keys.instrumentPlugin = {keys.instrument, patch.toBase64Encoding(), false};
    for (auto *param : synth->getParameters())
    {
        auto *cutoff = dynamic_cast<juce::RangedAudioParameter *>(param);
        if (!cutoff || cutoff->getParameterID() != "cutoff")
            continue;
        ParameterLane motion;
        motion.instanceId = keys.instrumentPlugin.instanceId;
        motion.deviceName = synth->getName();
        motion.parameterName = cutoff->getName(128);
        motion.parameterId = cutoff->getParameterID();
        motion.parameterIndex = cutoff->getParameterIndex();
        motion.initialValue = cutoff->convertTo0to1(1150.f);
        for (auto point : std::array<Point, 7>{
                 {{0, 1150}, {5.5, 1580}, {10, 3600}, {15.5, 1080}, {20, 7200}, {26, 2400}, {31.5, 1200}}})
            motion.points.push_back({point.beat, cutoff->convertTo0to1(point.value)});
        keys.parameterLanes.push_back(std::move(motion));
        break;
    }
    addKeys(keys, {"First light", 5.5, 2.5});
    addKeys(keys, {"Glass answer", 8, 6});
    addKeys(keys, {"Night refrain", 16, 15.5});
    auto &pad = s.tracks[4];
    pad.instrument = "pad";
    addPad(pad, {"Slow bloom", 0, 15.25});
    addPad(pad, {"Afterglow", 16, 14.5});
    pad.automation = {{0, .59f}, {4, .87f}, {12, .81f}, {15.5, 1.f}, {18, .90f}, {28, .79f}, {31.75, .53f}};
    auto configured =
        [](const String &id, int program, std::initializer_list<std::pair<const char *, float>> changes)
    {
        auto processor = createBuiltin(id);
        processor->setCurrentProgram(program);
        for (const auto &change : changes)
            for (auto *candidate : processor->getParameters())
            {
                auto *parameter = dynamic_cast<RangedAudioParameter *>(candidate);
                if (parameter && parameter->getParameterID() == change.first)
                {
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(change.second));
                    break;
                }
            }
        juce::MemoryBlock state;
        processor->getStateInformation(state);
        return PluginSlot{id, state.toBase64Encoding(), false};
    };
    s.tracks[0].inserts.push_back(configured("compressor", 2, {{"mix", 68}}));
    s.tracks[1].inserts.push_back({"eq", {}, false});
    auto duck =
        configured("compressor", 3, {{"threshold", -19}, {"ratio", 3.5f}, {"attack", 4}, {"release", 110}});
    duck.sidechainTrackId = s.tracks[0].id;
    s.tracks[2].inserts.push_back(std::move(duck));
    s.tracks[3].inserts.push_back(
        configured("spectral-eq", 0, {{"band3_dynamic", 1}, {"band3_threshold", -30}, {"band3_range", -3}}));
    s.tracks[3].postFx.push_back({"compressor", {}, false});
    s.masterInserts.push_back(configured("multiband", 1, {{"b1.ratio", 1.5f}, {"b1.threshold", -20}}));
    s.masterPostFx.push_back(configured("limiter", 0, {{"truePeak", 1}, {"ceiling", -1}, {"margin", .15f}}));
    auto room = makeTrack("return", "Chamber", int(s.tracks.size()));
    room.gain = 1.f;
    room.inserts.push_back(configured("reverb", 0, {}));
    s.tracks[1].sends.push_back({room.id, Decibels::decibelsToGain(-18.f), false, true});
    s.tracks[3].sends.push_back({room.id, Decibels::decibelsToGain(-13.f), false, true});
    auto &keySend = s.tracks[3].sends.back();
    const auto normal = keySend.gain;
    keySend.automation = {{0,normal},{14.75,normal},{15.0,.58f},{15.75,.58f},{16.0,normal},
                          {29.75,normal},{30.0,.46f},{31.5,.46f},{32.0,normal}};
    s.tracks.push_back(std::move(room));
    if (grouped)
    {
        auto drums = makeTrack("group","Drum bus",int(s.tracks.size()));
        drums.gain = 1.f;
        drums.inserts.push_back(configured("compressor",2,{{"threshold",-21.f},{"mix",74.f},{"makeup",1.5f}}));
        s.tracks[0].outputId=drums.id;
        s.tracks[1].outputId=drums.id;
        s.tracks.push_back(std::move(drums));
        auto instruments = makeTrack("group","Keys & space",int(s.tracks.size()));
        instruments.gain = .89f;
        instruments.inserts.push_back(configured("eq",0,{{"airHz",7800.f},{"air",1.4f},{"bass",-1.f}}));
        for (auto i : {3,4,5}) s.tracks[size_t(i)].outputId=instruments.id;
        s.tracks.push_back(std::move(instruments));
        s.name="After Hours - Bus mix";
    }
    const auto result = saveSession(s);
    if (result.wasOk())
        destination = std::move(s);
    return result;
}
} // namespace studio
