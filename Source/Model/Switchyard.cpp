#include "Switchyard.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "SendThrows.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::lane;
using factorySound::patch;

constexpr double bpm = 126., rate = 48000., secondsPerBeat = 60. / bpm;
constexpr auto kit = "Sources/Audio/Switchyard kit";

enum class Voice { kick, clap, hat, shaker, rim, reverse };
struct Hit { Voice voice; const char* name; double seconds; float peak; };
constexpr Hit shoe{Voice::kick, "Deck striker", .235, .94f};
constexpr Hit hand{Voice::clap, "Palm slap", .223, .85f};
constexpr Hit foil{Voice::hat, "Closed foil", .191, .65f};
constexpr Hit shake{Voice::shaker, "Loose chain", .156, .67f};
constexpr Hit pipe{Voice::rim, "Iron rim", .153, .75f};
constexpr Hit air{Voice::reverse, "Signal draw", 1.12, .58f};

double sine(double cycles) { return std::sin(MathConstants<double>::twoPi * cycles); }
double decay(double time, double speed) { return std::exp(-time / speed); }
double burst(double time, double at, double speed) { return time < at ? 0. : decay(time - at, speed); }

double waveform(const Hit& sound, double time, double mid, double high)
{
    switch (sound.voice)
    {
    case Voice::kick:
    {
        const auto phase = 49.5 * time + 95. * .015 * (1. - decay(time, .015))
                           + 249. * .0026 * (1. - decay(time, .0026));
        return std::tanh(1.65 * sine(phase) * decay(time, .052)
                         + .30 * sine(2.021 * phase) * decay(time, .024)
                         + (.36 * mid + .28 * high) * decay(time, .0038));
    }
    case Voice::clap:
    {
        const auto rolls = .83 * burst(time, 0., .007) + .52 * burst(time, .015, .009)
                         + .53 * burst(time, .029, .044);
        return std::tanh((.88 * mid + .59 * high) * rolls
                         + .15 * sine(316. * time) * burst(time, .027, .031));
    }
    case Voice::hat:
        return (.69 * high + .25 * mid + .12 * sine(6781. * time)
                      + .11 * sine(8191. * time)) * (.84 + .16 * sine(43. * time)) * decay(time, .038);
    case Voice::shaker:
        return (.55 * high + .41 * mid) * (.72 + .28 * sine(36. * time))
               * (.84 * burst(time, 0., .021) + .40 * burst(time, .023, .024));
    case Voice::rim:
        return std::tanh((.58 * sine(731. * time) + .29 * sine(1379. * time) + .16 * sine(2821. * time))
                         * decay(time, .024) + (.38 * mid + .19 * high) * decay(time, .007));
    case Voice::reverse:
    {
        const auto remaining = sound.seconds - time;
        return (.49 * mid + .30 * high + .19 * sine(183. * remaining + 43. * remaining * remaining))
               * decay(remaining, .179) * (.79 + .21 * sine(22. * time));
    }
    }
    return 0.;
}

Result writeKit(const File& directory)
{
    if (auto status = directory.createDirectory(); status.failed()) return status;
    for (const auto& sound : {shoe, hand, foil, shake, pipe, air})
    {
        const auto frames = roundToInt(rate * sound.seconds);
        AudioBuffer<float> audio(1, frames);
        Random random(int64(0xba70c244) + int(sound.voice) * 21979);
        double low = 0., upper = 0.;
        for (int i = 0; i < frames; ++i)
        {
            const auto noise = 2. * random.nextFloat() - 1.;
            low += .069 * (noise - low);
            upper += .54 * (noise - upper);
            const auto edge = std::min({1., i / 17., (frames - i - 1) / 116.});
            audio.setSample(0, i, float(edge * waveform(sound, i / rate, upper - low, noise - upper)));
        }
        audio.applyGain(sound.peak / audio.getMagnitude(0, frames));
        std::unique_ptr<OutputStream> stream = directory.getChildFile(String(sound.name) + ".wav").createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
            .withNumChannels(1).withBitsPerSample(24));
        if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, frames) || !writer->flush())
            return Result::fail("Could not write " + String(sound.name) + ".");
    }
    return Result::ok();
}

Track strip(const char* type, const char* name, uint32 colour, float gain, float pan = 0.f)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(colour);
    track.gain = gain;
    track.pan = pan;
    return track;
}

void instrument(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}

void strike(Track& track, const Hit& source, double at, float trim, double gate = 1.)
{
    Clip clip;
    clip.name = source.name;
    clip.file = String(kit) + "/" + source.name + ".wav";
    clip.beat = at;
    const auto seconds = source.seconds * gate;
    clip.length = seconds / secondsPerBeat;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut = {seconds - .008, seconds, FadeLaw::smooth, false, {}};
    track.clips.push_back(std::move(clip));
}

enum class Part { intro, pocket, push, break_, rebuild, drop, second, exit };
struct Section { Part part; const char* name; int first, after; uint32 colour; };
constexpr Section sections[]{
    {Part::intro, "Approach", 0, 8, 0xff8c9185}, {Part::pocket, "Under the bridge", 8, 24, 0xffae986e},
    {Part::push, "Switch points", 24, 40, 0xffbc9980}, {Part::break_, "Signal down", 40, 52, 0xff8398a5},
    {Part::rebuild, "Clear the line", 52, 60, 0xffa6a092}, {Part::drop, "Switchyard", 60, 76, 0xffc89471},
    {Part::second, "Wrong track", 76, 88, 0xffad8b95}, {Part::exit, "Last carriage", 88, 96, 0xff7f958c}};

Clip phrase(const Section& section)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = section.first * 4.;
    clip.length = (section.after - section.first) * 4.;
    return clip;
}

struct BassNote { double start, hold; int pitch; float velocity; };
constexpr BassNote call[]{{.471,.390,29,.96f}, {1.279,.167,36,.74f}, {1.642,.264,29,.89f},
    {2.481,.728,32,.92f}, {3.043,.380,36,.90f}, {3.621,.184,29,.82f}};
constexpr BassNote answer[]{{.514,.369,29,.93f}, {1.310,.211,34,.74f}, {1.790,.162,32,.76f},
    {2.511,.661,36,.94f}, {2.955,.359,30,.84f}, {3.591,.271,29,.90f}};
constexpr BassNote shortened[]{{.479,.478,29,.84f}, {1.659,.347,29,.84f}, {2.533,.321,32,.77f}};
constexpr BassNote twisted[]{{.470,.391,29,.95f}, {1.290,.168,35,.73f}, {1.670,.295,31,.87f},
    {2.473,.795,29,.96f}, {2.983,.391,36,.88f}, {3.638,.191,29,.87f}};
constexpr BassNote reverseAnswer[]{{.496,.424,32,.94f}, {1.305,.173,35,.73f}, {1.813,.183,29,.84f},
    {2.526,.708,32,.92f}, {2.987,.422,28,.91f}, {3.586,.267,29,.87f}};
constexpr BassNote floorA[]{{.490,.378,29,.96f}, {1.658,.255,29,.85f}, {2.498,.340,29,.91f}, {3.436,.291,32,.78f}};
constexpr BassNote floorB[]{{.532,.351,29,.93f}, {1.811,.164,34,.73f}, {2.510,.381,29,.92f},
    {3.354,.219,30,.77f}, {3.640,.224,29,.88f}};

template <size_t count>
void place(Clip& clip, const BassNote (&pattern)[count], double local, float touch = 1.f)
{
    for (const auto& note : pattern)
        clip.notes.push_back({note.pitch, local + note.start, note.hold, note.velocity * touch});
}

void addSwell(Clip& hook, std::vector<Point>& opening, double local, double beat, int root)
{
    const auto at = beat + .472;
    hook.notes.push_back({root, local + .472, 3.066, .96f});
    hook.notes.push_back({root + 5, local + 3.280, .503, .88f});
    opening.insert(opening.end(), {{at, 10}, {at + .46, 20, Interpolation::bezier, .25f, .76f},
        {at + 1.55, 69, Interpolation::bezier, .31f, .83f}, {at + 2.07, 100},
        {at + 2.55, 97}, {at + 2.94, 73}, {at + 3.24, 16}});
}

void addSlide(std::vector<Point>& curve, double beat, bool delayed)
{
    curve.push_back({beat, delayed ? -65.f : 70.f, Interpolation::hold});
}

void echoShape(std::vector<Point>& balance, std::vector<Point>& colour, const std::vector<sendThrows::Window>& gates,
               bool leftFirst)
{
    for (size_t i = 0; i < gates.size(); ++i)
    {
        const auto at = gates[i].beats.getStart();
        const float side = (i % 2 == 0) == leftFirst ? -1.f : 1.f;
        balance.push_back({at - .10, side * 58.f, Interpolation::hold});
        colour.push_back({at - .10, 0, Interpolation::hold});
        colour.push_back({at + .96, side * 66.f, Interpolation::hold});
    }
}
}

juce::Result makeSwitchyard(const File& folder, Session& result)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Switchyard.");
    if (auto status = createLayout(folder); status.failed()) return status;
    if (auto status = writeKit(folder.getChildFile(kit)); status.failed()) return status;

    Session song;
    song.name = "Switchyard";
    song.folder = folder;
    song.bpm = bpm;
    song.bars = 96;
    song.songEnd = 384.;
    song.loopStart = 240.;
    song.loopEnd = 272.;
    song.exportTailSeconds = 2.8;
    song.master = .95f;

    auto kick = strip("audio", "Deck kick", 0xffbd9c7f, .86f);
    auto clap = strip("audio", "Palms", 0xffb59081, .63f);
    auto hats = strip("audio", "Foil hats", 0xffaa9b84, .52f, -.12f);
    auto shakers = strip("audio", "Loose chain", 0xffa6a094, .47f, -.18f);
    auto rims = strip("audio", "Switch rim", 0xffb4a38e, .65f, .17f);
    auto build = strip("audio", "Signal swell", 0xff959fab, .48f);
    auto sub = strip("midi", "Track bed", 0xff849b89, 1.39f);
    auto saw = strip("midi", "Low saw", 0xffd2a271, 1.74f);
    auto drums = strip("group", "Drum bed", 0xffb19a85, .94f);
    auto bass = strip("group", "Saw body", 0xffb59680, 1.24f);
    auto echoes = strip("return", "Rail echo", 0xff8e9eac, 1.27f);
    auto rimEcho = strip("return", "Signal echo", 0xffa39aba, 1.14f);
    auto room = strip("return", "Tunnel room", 0xff8998a9, .91f);

    instrument(sub, patch("vector", "Bass / Velvet Current", {{"voiceMode", 1}, {"oscAShape", 3},
        {"oscATune", 0}, {"oscALevel", 97}, {"oscAUnison", 1}, {"oscBLevel", 0}, {"layerBLevel", 0},
        {"cutoff", 151}, {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 4.3f}, {"ampDecay", 164},
        {"ampSustain", 82}, {"ampRelease", 54}, {"delayMix", 0}, {"output", -7.7f}}));
    instrument(saw, patch("vector", "Bass / Low Ripple", {{"voiceMode", 2}, {"glideMode", 0},
        {"glideTime", 132}, {"glideCurve", 0}, {"legatoRetrigger", 0}, {"macro1", 0},
        {"cutoff", 214}, {"stackPM", 27}, {"layerBLevel", 21}, {"output", -3.9f}}));
    clap.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 143}})};
    sub.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 4.3f}, {"attack", 2.0f},
        {"hold", 18}, {"recovery", 112}, {"shape", 40}, {"threshold", -28}, {"duckBelowHz", 156}})};
    sub.inserts[0].sidechainTrackId = kick.id;
    drums.inserts = {patch("compressor", "", {{"threshold", -18}, {"ratio", 1.48f}, {"attack", 24},
        {"release", 101}, {"keyHP", 65}, {"mix", 36}})};
    bass.inserts = {patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 103}, {"band3_hz", 248},
        {"band3_q", .81f}, {"band3_gain", 1.45f}, {"band8_enabled", 1}, {"band8_hz", 2270}}),
        patch("saturator", "Bass Density", {{"drive", 3.4f}, {"bias", 12}, {"tone", -3.6f}, {"mix", 58},
        {"match", 1}, {"bassProtect", 1}, {"bassCutoff", 125}, {"voicing", 1},
        {"driveEnvelopeDepth", 5.3f}, {"driveEnvelopeAttack", 29}, {"driveEnvelopeRelease", 103},
        {"driveEnvelopeSense", -24}})};
    echoes.inserts = {patch("echo", "Dub dusk", {{"sync", 1}, {"dualClock", 1}, {"dualFree", 0}, {"pingPong", 0},
        {"leftDivision", 3}, {"rightDivision", 5}, {"crossfeed", 91}, {"feedback", 40},
        {"lowCut", 464}, {"highCut", 3410}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
        {"duckSource", 1}, {"ducking", 4.3f}, {"duckRelease", 112}, {"duckAttackMs", 8}, {"bassMonoHz", 0}})};
    rimEcho.inserts = {patch("echo", "Quarter throw", {{"sync", 1}, {"dualClock", 1}, {"dualFree", 0}, {"pingPong", 0},
        {"leftDivision", 2}, {"rightDivision", 4}, {"crossfeed", 82}, {"feedback", 35},
        {"lowCut", 516}, {"highCut", 4480}, {"width", 100}, {"mix", 100}, {"diffusion", 0},
        {"duckSource", 1}, {"ducking", 2.4f}, {"duckRelease", 92}, {"duckAttackMs", 7}, {"bassMonoHz", 0}})};
    echoes.inserts[0].sidechainTrackId = rimEcho.inserts[0].sidechainTrackId = kick.id;
    room.inserts = {patch("reverb", "Vocal plate", {{"predelay", 38}, {"decay", 1.71f}, {"size", 49},
        {"diffusion", 85}, {"balance", 63}, {"lowCross", 366}, {"highCross", 3850}, {"bass", .36f},
        {"air", .55f}, {"width", 104}, {"lateWidth", 89}, {"motion", 15}, {"mix", 100}, {"ducking", 2.6f}})};
    song.masterInserts = {patch("compressor", "", {{"threshold", -17.2f}, {"ratio", 1.48f}, {"attack", 27},
        {"release", 121}, {"keyHP", 71}, {"mix", 42}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.1f}, {"truePeak", 1}, {"ceiling", -1.15f}, {"release", 109}})};

    if (sub.instrumentPlugin.state.isEmpty() || saw.instrumentPlugin.state.isEmpty())
        return Result::fail("Could not prepare the Switchyard bass voices.");
    for (const auto* track : {&clap, &sub, &drums, &bass, &echoes, &rimEcho, &room})
        for (const auto& device : track->inserts)
            if (device.state.isEmpty()) return Result::fail("Could not prepare " + track->name + ".");
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Switchyard master.");

    for (auto* track : {&kick, &clap, &hats, &shakers, &rims}) track->outputId = drums.id;
    saw.outputId = bass.id;
    saw.sends.push_back({room.id, .075f, false, true,
        {{0., .075f}, {151., .07f}, {161., .28f}, {195., .44f}, {207., .30f}, {225., .11f}, {240., .063f}}});
    build.sends.push_back({room.id, .37f});
    clap.sends.push_back({room.id, .052f});
    std::vector<Point> opening{{0., 0}}, glide{{0., 0, Interpolation::hold}};
    std::vector<sendThrows::Window> bassGates, rimGates;

    for (const auto& section : sections)
    {
        const auto part = section.part;
        song.sections.push_back({Uuid().toString(), section.name, section.first * 4., Colour(section.colour)});
        auto floor = phrase(section), hook = phrase(section);
        for (int bar = section.first; bar < section.after; ++bar)
        {
            const auto at = bar * 4., local = (bar - section.first) * 4.;
            const bool odd = (bar & 1) != 0, last = bar + 1 == section.after;
            const bool drop = part == Part::drop || part == Part::second;
            const bool quiet = part == Part::break_;
            const bool empty = bar == 59;
            if (!quiet && !empty)
                for (int beat = 0; beat < (last && !drop && part != Part::exit ? 3 : 4); ++beat)
                    strike(kick, shoe, at + beat, beat % 2 == 0 ? 0.f : -.52f);
            if (empty)
            {
                strike(kick, shoe, at, -1.1f);
                strike(kick, shoe, at + 1.035, -3.6f, .77);
            }
            if (quiet && bar >= 48)
                strike(kick, shoe, at + (odd ? 2. : 0.), -14.f + float(bar - 48), .77);

            if (!quiet && !empty && bar >= 3 && bar < 95)
            {
                strike(clap, hand, at + 1.014, drop ? -2.6f : -4.4f);
                if (!last) strike(clap, hand, at + 3.024, -3.8f, .92);
                if (odd && drop) strike(clap, hand, at + 2.563, -15.5f, .46);
            }
            if (bar >= 2 && (!quiet || bar >= 49) && !empty)
                for (const auto beat : {.5, 1.5, 2.5, 3.5})
                    if ((!last || beat < 3.) && (!quiet || beat == 1.5))
                        strike(hats, foil, at + beat + (beat == 3.5 && odd ? .038 : 0.),
                               beat == 1.5 ? -5.7f : -10.4f, drop && beat == 1.5 ? .89 : .53);
            if (!quiet && !empty && bar >= 6 && bar < 92)
            {
                strike(shakers, shake, at + (odd ? 1.789 : .790), -9.6f, .63);
                if (bar >= 16 && !last) strike(shakers, shake, at + 2.784, -12.8f, .54);
            }
            if (drop || (!quiet && !empty && bar >= 8 && bar < 88 && odd))
            {
                const auto rimAt = at + (odd ? 3.173 : 1.271);
                strike(rims, pipe, rimAt, drop ? -6.1f : -9.8f, .86);
                if (drop || bar % 4 == 3) rimGates.push_back({rims.id, {rimAt + .012, rimAt + .160}});
            }
            if (last && part != Part::exit)
                strike(build, air, at + (empty ? .402 : 1.45), empty ? -3.6f : -9.1f, empty ? .80 : 1.);

            if (!quiet && !empty && bar >= 4 && bar < 93)
            {
                const float touch = bar < 8 || part == Part::exit ? .76f : 1.f;
                if (last && !drop) place(floor, shortened, local, .74f);
                else if (odd) place(floor, floorB, local, touch);
                else place(floor, floorA, local, touch);
            }
            if (quiet)
            {
                if (bar % 4 == 0)
                {
                    hook.notes.push_back({29, local + .506, 1.68, .64f});
                    hook.notes.push_back({32, local + 2.426, .79, .54f});
                }
                if (bar % 4 == 2) hook.notes.push_back({36, local + 1.079, 2.04, .61f});
                continue;
            }
            if (bar < 6 || empty || bar > 92) continue;
            if (bar == 62 || bar == 66 || bar == 74 || bar == 82)
                addSwell(hook, opening, local, at, bar == 66 || bar == 82 ? 30 : 29);
            else if (part == Part::intro || part == Part::exit || (last && part == Part::rebuild))
                place(hook, shortened, local, .79f);
            else
            {
                if (part == Part::second)
                {
                    if (odd) place(hook, reverseAnswer, local);
                    else place(hook, twisted, local);
                }
                else if (odd) place(hook, answer, local, drop ? 1.f : .92f);
                else place(hook, call, local, drop ? 1.f : .93f);
                if (drop || part == Part::push)
                    opening.insert(opening.end(), {{at + 2.44, 15}, {at + 2.63, 37, Interpolation::bezier, .28f, .69f},
                        {at + 3.17, drop ? 87.f : 58.f}, {at + 3.59, 64}, {at + 3.93, 10}});
            }

            if (drop || part == Part::push)
                addSlide(glide, at + 2.365, odd);
            if (drop || (part == Part::push && odd))
            {
                const auto sendAt = at + (odd ? 2.675 : 2.596);
                bassGates.push_back({saw.id, {sendAt, sendAt + .147}});
            }
        }
        if (!floor.notes.empty()) sub.clips.push_back(std::move(floor));
        if (!hook.notes.empty()) saw.clips.push_back(std::move(hook));
    }

    const std::vector<Point> cutoff{{0, 198}, {30, 218}, {62, 262}, {98, 315}, {157, 242}, {163, 276},
        {193, 475}, {207, 295}, {230, 335}, {239.2, 216}, {240, 306}, {252, 378}, {260, 313},
        {276, 380}, {300, 305}, {304, 364}, {346, 322}, {360, 219}, {384, 190}};
    const std::vector<Point> phaseMod{{0, 23}, {36, 29}, {94, 25}, {137, 33}, {160, 23}, {207, 37},
        {236, 23}, {241, 36}, {269, 41}, {294, 30}, {315, 39}, {348, 35}, {372, 23}};
    std::vector<Point> echoBalance{{0, 0, Interpolation::hold}}, echoTone = echoBalance;
    std::vector<Point> rimBalance = echoBalance, rimTone = echoBalance;
    echoShape(echoBalance, echoTone, bassGates, false);
    echoShape(rimBalance, rimTone, rimGates, false);
    if (!lane(saw, saw.instrumentPlugin, "cutoff", cutoff) || !lane(saw, saw.instrumentPlugin, "stackPM", phaseMod) ||
        !lane(saw, saw.instrumentPlugin, "macro1", opening) ||
        !lane(room, room.inserts[0], "lateWidth", {{0, 84}, {150, 84}, {170, 112}, {200, 141}, {226, 98}, {240, 87}}) ||
        !lane(echoes, echoes.inserts[0], "feedbackBalance", echoBalance) ||
        !lane(echoes, echoes.inserts[0], "feedbackToneSpread", echoTone) ||
        !lane(rimEcho, rimEcho.inserts[0], "feedbackBalance", rimBalance) ||
        !lane(rimEcho, rimEcho.inserts[0], "feedbackToneSpread", rimTone))
        return Result::fail("Could not write the bass and Echo motions.");

    const auto railId = echoes.id, signalId = rimEcho.id;
    constexpr size_t sawIndex = 7;
    song.tracks = {std::move(kick), std::move(clap), std::move(hats), std::move(shakers), std::move(rims),
        std::move(build), std::move(sub), std::move(saw), std::move(drums), std::move(bass),
        std::move(echoes), std::move(rimEcho), std::move(room)};
    bool added = false;
    if (auto status = sendThrows::write(song, bassGates, railId, 0., .88f, added, .98f); status.failed()) return status;
    if (auto status = sendThrows::write(song, rimGates, signalId, 0., .78f, added, .98f); status.failed()) return status;
    if (auto status = saveWorkingVersion(song, "Straight bass motion"); status.failed()) return status;
    auto& hook = song.tracks[sawIndex];
    if (!lane(hook, hook.instrumentPlugin, "glideCurve", glide) ||
        !lane(hook, hook.instrumentPlugin, "legatoRetrigger", {{0., 0, Interpolation::hold},
            {96., 1, Interpolation::hold}, {160., 0, Interpolation::hold}, {240., 1, Interpolation::hold},
            {352., 0, Interpolation::hold}}))
        return Result::fail("Could not write the Switchyard legato performance.");

    auto parked = song;
    for (auto& track : parked.tracks)
        track.sends.erase(std::remove_if(track.sends.begin(), track.sends.end(),
            [&](const auto& send) { return send.targetId == railId || send.targetId == signalId; }), track.sends.end());
    if (auto status = saveWorkingVersion(parked, "Throws parked"); status.failed()) return status;

    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Switchyard - score.mid")); status.failed())
        return status;
    for (const auto index : {6, int(sawIndex)})
        if (auto status = exportMidi(song, index, midi.getChildFile(song.tracks[size_t(index)].name + ".mid")); status.failed())
            return status;
    if (auto status = productionNotes::publish(song,
        "A 126 BPM bass-led club track. The dry kick and Track bed set the pocket. One low saw phrase moves from "
        "short offbeat attacks to held notes and bent answers. Filtered replies land in separate stereo clocks.",
        {{"Start with the pocket", "The quarter kick stays in the middle. The sine arrives between kicks and follows a "
          "shorter pattern than the low saw. The hats keep time while loose chain and rim lag behind.",
          9, 16, {"Deck kick", "Track bed", "Low saw", "Loose chain"}, "Track bed", 0, "depth"},
         {"Leave the kick out of the tunnel", "The pulse drops away and the short hook stretches out. "
          "Tunnel room opens behind it. The kick rebuilds from spare taps rather than adding a new lead.",
          41, 52, {"Deck kick", "Low saw", "Tunnel room"}, "Tunnel room", 0, "lateWidth"},
         {"Rip through one low note", "The saw opens across the held F and G-flat notes through the drop. "
          "The centered floor keeps playing its own offbeats.",
          61, 68, {"Low saw", "Track bed", "Saw body"}, "Low saw", -1, "macro1"},
         {"Play into the next note", "Let the notes overlap and watch the Glide curve. "
          "The filter opens on the answer. Compare Straight bass motion in Previous saves.",
          61, 68, {"Low saw", "Track bed"}, "Low saw", -1, "glideCurve"},
         {"Pass the answers across the room", "The two Echo sends have different clocks. "
          "A saw hit leaves one side while the rim takes the other. Compare Throws parked in Previous saves.",
          61, 68, {"Low saw", "Switch rim", "Rail echo", "Signal echo"}, "Rail echo", 0, "feedbackToneSpread"},
         {"Leave the last eight to the drums", "The dry bass fragments stop first. Hats, clap and kick carry the last bars for a mix out.",
          89, 96, {"Deck kick", "Palms", "Foil hats", "Low saw"}, "Low saw", -1, "clip:notes"}}); status.failed())
        return status;
    if (auto status = saveSession(song); status.failed()) return status;
    result = std::move(song);
    return Result::ok();
}
}
