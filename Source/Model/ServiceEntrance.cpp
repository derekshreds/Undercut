#include "ServiceEntrance.h"
#include "BassSafeHeat.h"
#include "CounterweightKit.h"
#include "DuckedPlate.h"
#include "GrooveEcho.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "RmsGlue.h"
#include "VectorSynth.h"
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double tempo = 128., secondsPerBeat = 60. / tempo;
constexpr const char* media = "Sources/Audio/Service kit";

struct Sample { const char* file; double seconds; };
constexpr Sample heel{"Pneumatic", .43}, palmsA{"Palm A", .44}, palmsB{"Palm B", .44},
    closedA{"Pedal A", .12}, closedB{"Pedal B", .12}, openMetal{"Washer B", .42},
    rim{"Rim", .18}, hinge{"Hinge", .18};

Track channel(const char* type, const char* name, uint32_t colour, float gain, float pan = 0.f)
{
    auto t = makeTrack(type, name, 0);
    t.colour = Colour(colour);
    t.gain = gain;
    t.pan = pan;
    return t;
}

void hit(Track& track, Sample sound, double at, float trim, double fraction = 1.)
{
    const auto seconds = sound.seconds * fraction;
    Clip clip;
    clip.name = sound.file;
    clip.file = String(media) + "/" + sound.file + ".wav";
    clip.beat = at;
    clip.length = seconds / secondsPerBeat;
    clip.gain.trimDb = trim;
    clip.gain.fadeOut.start = seconds - .007;
    clip.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(clip));
}

void synth(Track& target, PluginSlot slot)
{
    target.instrument = slot.identifier;
    target.instrumentPlugin = std::move(slot);
}

bool nameLift(Track& track)
{
    auto voice = createBuiltin("vector");
    auto* vector = dynamic_cast<VectorSynth*>(voice.get());
    MemoryBlock state;
    if (vector == nullptr || !state.fromBase64Encoding(track.instrumentPlugin.state) || state.isEmpty()) return false;
    vector->setStateInformation(state.getData(), int(state.getSize()));
    vector->setMacroName(0, "Open the rail");
    vector->getStateInformation(state);
    track.instrumentPlugin.state = state.toBase64Encoding();
    return true;
}

struct Section { const char* title; int start, end; uint32_t colour; };
constexpr Section form[]{
    {"Street", 0, 8, 0xff90a1ae}, {"Latch", 8, 20, 0xffaea184}, {"Low room", 20, 32, 0xff8b90a5},
    {"Blue strip", 32, 48, 0xff78aaa9}, {"Service floor", 48, 56, 0xffc78b72}, {"Out the back", 56, 64, 0xffa3998f}
};

Clip phrase(const Section& form)
{
    Clip c;
    c.name = form.title;
    c.beat = form.start * 4.;
    c.length = (form.end - form.start) * 4.;
    return c;
}

struct Onset { double when, length; int offset; float velocity; };
constexpr Onset square[]{ {.422,.21,0,.89f}, {.826,.133,0,.58f}, {1.53,.257,0,.81f},
    {2.286,.16,0,.68f}, {2.622,.25,0,.85f}, {3.543,.239,-2,.71f} };
constexpr Onset trip[]{ {.549,.252,0,.88f}, {1.284,.13,0,.67f}, {1.557,.19,0,.80f},
    {2.527,.316,0,.88f}, {3.271,.19,3,.68f}, {3.606,.199,0,.77f} };
constexpr Onset reduced[]{ {.463,.272,0,.85f}, {1.531,.248,0,.71f}, {2.544,.313,0,.83f} };

template <size_t N>
void bassNotes(Clip& sub, Clip& saw, const Onset (&pulse)[N], double at, double limit, bool broad)
{
    for (const auto& item : pulse)
    {
        if (item.when >= limit) break;
        const auto duration = std::min(item.length, limit - item.when);
        const int key = 36 + item.offset;
        sub.notes.push_back({key, at + item.when, duration, item.velocity});
        if (broad || item.velocity > .72f)
            saw.notes.push_back({key + 12, at + item.when + .007, duration * .83, item.velocity});
    }
}

void chord(Clip& clip, double at, std::array<int, 3> pitches, double duration, float velocity)
{
    for (size_t i = 0; i < pitches.size(); ++i)
        clip.notes.push_back({pitches[i], at + .013 * i, duration * (1. - .065 * i), velocity - .039f * float(i)});
}
}

Result makeServiceEntrance(const File& folder, Session& output)
{
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Service Entrance.");
    if (auto ready = createLayout(folder); ready.failed()) return ready;
    if (auto kit = counterweight::printKit(folder.getChildFile(media)); kit.failed()) return kit;
    Session song;
    song.name = "Service Entrance";
    song.folder = folder;
    song.bpm = tempo;
    song.bars = 64;
    song.songEnd = 256;
    song.loopStart = 128;
    song.loopEnd = 160;
    song.exportTailSeconds = 2.45;
    song.master = .96f;

    auto kick = channel("audio", "Rubber heel", 0xffc38877, .78f);
    auto clap = channel("audio", "Palm relay", 0xffb98a82, .53f);
    auto cap = channel("audio", "Light metal", 0xffa2b2a0, .56f, -.11f);
    auto latch = channel("audio", "Latch taps", 0xff98a9b4, .52f, .14f);
    auto sub = channel("midi", "C sub", 0xff89aa86, 1.34f);
    auto saw = channel("midi", "Rail bass", 0xff90b39b, 1.18f);
    auto stabs = channel("midi", "Wire chords", 0xffc5a57c, .82f);
    auto vent = channel("midi", "Air on the stairs", 0xff9a9caf, 1.26f);
    auto drumBus = channel("group", "Door drums", 0xffab8d7e, .99f);
    auto bassBus = channel("group", "Rail bus", 0xff809683, 1.08f);
    auto plate = channel("return", "Curtain plate", 0xff9b86a0, 1.17f);
    auto delay = channel("return", "Latch echo", 0xff7a9eb6, 1.02f);

    synth(sub, patch("vector", "Bass / Velvet Current", {{"oscAShape", 3}, {"oscATune", 0},
        {"oscAUnison", 1}, {"oscALevel", 100}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"cutoff", 179},
        {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 5.8f}, {"ampDecay", 142}, {"ampSustain", 81},
        {"ampRelease", 83}, {"lfoFilter", 0}, {"lfoPitch", 0}, {"delayMix", 0}, {"output", -4.7f}}));
    synth(saw, patch("vector", "Motion / Accent Wings", {{"voiceMode", 1}, {"cutoff", 245},
        {"resonance", 19}, {"envAmount", 13}, {"filterAttack", 5.3f}, {"filterDecay", 141},
        {"filterSustain", 15}, {"ampAttack", 5}, {"ampDecay", 158}, {"ampSustain", 61}, {"ampRelease", 108},
        {"stackMix", 69}, {"stackSub", 2}, {"stackWidth", 13}, {"stackDetune", 18}, {"stackDrive", 7},
        {"stackHarmonyDepth", 14}, {"rippleWheelDepth", 0}, {"layerBLevel", 4}, {"layerBCutoff", 283},
        {"layerBResonance", 13}, {"layerBEnvAmount", 0}, {"oscCShape", 0}, {"oscCTune", 12},
        {"oscCUnison", 7}, {"oscCDetune", 21}, {"oscCWidth", 96}, {"oscCLevel", 78}, {"oscDLevel", 0},
        {"layerBAmpAttack", 9}, {"layerBAmpSustain", 68}, {"layerBAmpRelease", 150},
        {"layerBNoise", 10}, {"layerBNoiseColour", 36}, {"voiceLfoSync", 5},
        {"route1MacroSource", 1}, {"route1Target", 0}, {"route1Depth", 43}, {"route2MacroSource", 1},
        {"route2Target", 7}, {"route2Depth", 72}, {"route3MacroSource", 1}, {"route3Target", 10},
        {"route3Depth", 100}, {"route4Source", 13}, {"route4Target", 7}, {"route4Depth", 8.5f},
        {"route5Source", 13}, {"route5Target", 10}, {"route5Depth", 14},
        {"lfoFilter", 0}, {"lfoPitch", 0}, {"delayMix", 0}, {"output", -5.6f}}));
    if (!nameLift(saw)) return Result::fail("Could not name the Rail bass performance macro.");
    synth(stabs, patch("vector", "Stack / Slow Bloom", {{"oscAShape", 0}, {"oscBShape", 2},
        {"oscBTune", 0}, {"oscBLevel", 24}, {"stackMix", 57}, {"stackWidth", 36}, {"stackDetune", 14},
        {"stackSub", 0}, {"stackPM", 4}, {"stackDrive", 5.4f}, {"cutoff", 612}, {"resonance", 22},
        {"envAmount", 10}, {"filterAttack", 6}, {"filterDecay", 214}, {"ampAttack", 14}, {"ampDecay", 280},
        {"ampSustain", 22}, {"ampRelease", 198}, {"lfoPitch", 0}, {"lfoFilter", 1}, {"delayMix", 0},
        {"layerANoise", 3.4f}, {"layerANoiseColour", 37}, {"output", -8.2f}}));
    synth(vent, patch("vector", "Bass / Velvet Current", {{"oscALevel", 0}, {"oscBLevel", 0},
        {"layerBLevel", 0}, {"cutoff", 1207}, {"filterMode", 1}, {"resonance", 34}, {"envAmount", 8},
        {"filterAttack", 171}, {"filterDecay", 410}, {"ampAttack", 226}, {"ampDecay", 660}, {"ampSustain", 49},
        {"ampRelease", 293}, {"layerANoise", 64}, {"layerANoiseColour", 46},
        {"lfoPitch", 0}, {"lfoFilter", 2.7f}, {"delayMix", 0}, {"output", -1.8f}}));

    kick.inserts = {patch("transient", "Tight Kick", {{"attack", 1.2f}, {"body", -5.3f}, {"mix", 76}})};
    drumBus.inserts = {rmsGlue::patch()};
    bassBus.inserts = {patch("pulse-duck", "Kick Room", {{"depth", 5.6f}, {"attack", 1.1f}, {"hold", 15},
        {"recovery", 176}, {"shape", 13}, {"threshold", -26}}), bassSafeHeat::patch()};
    bassBus.inserts[0].sidechainTrackId = kick.id;
    plate.inserts = {duckedPlate::patch()};
    delay.inserts = {grooveEcho::pocketSwing()};
    stabs.inserts = {patch("chorus", "Half-note sway", {{"depth", 3.2f}, {"mix", 28}, {"lowCut", 300}})};
    song.masterInserts = {patch("compressor", "", {{"threshold", -14}, {"ratio", 1.36f}, {"attack", 28}, {"release", 105}, {"mix", 32}})};
    song.masterPostFx = {patch("limiter", "", {{"drive", 4.2f}, {"truePeak", 1}, {"ceiling", -1}, {"release", 91}})};
    for (const auto* t : {&sub, &saw, &stabs, &vent})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    for (const auto* t : {&kick, &drumBus, &bassBus, &plate, &delay, &stabs})
        for (const auto& slot : t->inserts)
            if (slot.state.isEmpty()) return Result::fail("Could not prepare " + t->name);
    if (song.masterInserts[0].state.isEmpty() || song.masterPostFx[0].state.isEmpty())
        return Result::fail("Could not prepare the Service Entrance master.");

    for (auto* t : {&kick, &clap, &cap, &latch}) t->outputId = drumBus.id;
    sub.outputId = saw.outputId = bassBus.id;
    clap.sends.push_back({plate.id, .11f});
    stabs.sends.push_back({plate.id, .45f});
    vent.sends.push_back({plate.id, .57f});
    std::vector<Point> throws{{0., 0.f}};
    cap.panAutomation.push_back({0, .445f});

    for (size_t section = 0; section < std::size(form); ++section)
    {
        const auto& row = form[section];
        song.sections.push_back({Uuid().toString(), row.title, row.start * 4., Colour(row.colour)});
        auto floor = phrase(row), rail = phrase(row), chords = phrase(row), air = phrase(row);
        for (int bar = row.start; bar < row.end; ++bar)
        {
            const auto at = 4. * bar;
            const auto local = at - row.start * 4.;
            const bool walkIn = bar < 3, breakDown = section == 2 && bar >= 24 && bar < 30;
            const bool main = section == 3 || section == 4;
            const bool last = bar == row.end - 1, fade = bar >= 60;
            if (!breakDown)
                for (int q = 0; q < (last && section > 0 ? 3 : 4); ++q)
                    hit(kick, heel, at + q, q == 0 ? 0.f : -.33f, .70);
            if (!walkIn && (!breakDown || bar % 2 == 0))
            {
                hit(clap, bar % 2 ? palmsA : palmsB, at + 1.019 - .002 * (bar % 4), -2.1f, .61);
                if (!last) hit(clap, bar % 2 ? palmsB : palmsA, at + 3.008, -1.f, .67);
                if (main && bar % 8 == 6) hit(clap, palmsA, at + 3.795, -16.f, .35);
            }
            constexpr double hats[]{.285, .529, .804, 1.284, 1.791, 2.384, 2.776, 3.268, 3.790};
            if (!breakDown || bar % 2 != 0)
                for (size_t i = 0; i < std::size(hats); ++i)
                {
                    if ((walkIn && i % 3 != 1) || (fade && i > 4) || (last && i > 5) || (i == 1 && bar % 3 == 1)) continue;
                    const float db = i % 3 == 1 ? -5.3f : -10.7f;
                    hit(cap, (bar + int(i)) % 3 == 1 ? closedB : closedA,
                        at + hats[i] + .0017 * ((bar + int(i)) % 4), db - .31f * (bar % 4), .85);
                }
            if (main && !last)
            {
                hit(cap, openMetal, at + 1.544, -9.7f, .51);
                if (bar % 2) hit(cap, openMetal, at + 3.555, -8.4f, .58);
            }
            if (main)
            {
                cap.panAutomation.push_back({at + .5, bar % 2 ? .64f : .32f, Interpolation::bezier, .17f, .78f});
                cap.panAutomation.push_back({at + 2.81, bar % 2 ? .39f : .59f, Interpolation::bezier, .21f, .79f});
            }
            if (!walkIn && !fade)
            {
                hit(latch, bar % 3 ? hinge : rim, at + (bar % 2 ? .796 : 1.282), -5.4f, .78);
                if (!last && bar % 4 >= 1) hit(latch, rim, at + 2.782, -8.8f, .93);
            }
            if (last || (section == 2 && bar % 3 == 1) || (main && bar % 8 == 5))
            {
                const double beat = at + (last ? 2.827 : 3.292);
                hit(latch, hinge, beat, -3.8f);
                throws.insert(throws.end(), {{beat - .040, 0.f}, {beat - .005, .61f}, {beat + .349, .61f}, {beat + .48, 0.f}});
            }
            if (!walkIn && !breakDown && !fade)
            {
                const double limit = last ? 2.85 : 4.;
                if (section == 0 || last || bar % 8 == 0) bassNotes(floor, rail, reduced, local, limit, false);
                else if (bar % 2) bassNotes(floor, rail, trip, local, limit, main);
                else bassNotes(floor, rail, square, local, limit, main);
            }
            if ((main || section == 2 || (section == 1 && bar >= 12)) && bar % 4 == 1)
                chord(chords, local + 1.817, {48, 55, 63}, breakDown ? .9 : .41, .64f);
            if ((main || section == 2) && bar % 4 == 3)
                chord(chords, local + 2.333, {51, 55, 62}, .37, .57f);
            if (main && bar % 8 == 6)
                chord(chords, local + 3.328, {50, 55, 58}, .31, .53f);
            if ((breakDown && bar % 2 == 0) || (main && bar % 8 == 3))
                air.notes.push_back({55, local + .712, last ? .95 : 2.27, .62f});
        }
        if (!floor.notes.empty()) sub.clips.push_back(std::move(floor));
        if (!rail.notes.empty()) saw.clips.push_back(std::move(rail));
        if (!chords.notes.empty()) stabs.clips.push_back(std::move(chords));
        if (!air.notes.empty()) vent.clips.push_back(std::move(air));
    }
    cap.panAutomation.insert(cap.panAutomation.begin() + 1, {128, .445f});
    cap.panAutomation.push_back({224, .445f});
    latch.sends.push_back({delay.id, 0.f, false, true, std::move(throws)});
    if (!factorySound::lane(saw, saw.instrumentPlugin, "macro1", {
        {0, 0}, {47, 0}, {71, 17}, {79, 40, Interpolation::bezier, .20f, .74f}, {84, 8}, {96, 0}, {128, 0},
        {133, 16}, {139, 60, Interpolation::bezier, .19f, .74f}, {144, 23}, {151, 72}, {156, 87}, {160, 26},
        {175, 9}, {185, 84, Interpolation::bezier, .28f, .77f}, {191, 18}, {197, 39}, {215, 67}, {222, 0}, {256, 0}}))
        return Result::fail("Could not bind the Rail bass performance.");
    song.tracks = {std::move(kick), std::move(clap), std::move(cap), std::move(latch), std::move(sub), std::move(saw),
        std::move(stabs), std::move(vent), std::move(drumBus), std::move(bassBus), std::move(plate), std::move(delay)};
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto result = exportMidiArrangement(song, midi.getChildFile("Service Entrance - score.mid")); result.failed()) return result;
    for (int n : {4, 5, 6, 7})
        if (auto result = exportMidi(song, n, midi.getChildFile(song.tracks[size_t(n)].name + ".mid")); result.failed()) return result;
    if (auto result = productionNotes::publish(song,
        "A 128 BPM rolling tech house session in C minor with moved sixteenths, a centered sub and a saw that opens across the field.", {
        {"At the door", "A shortened Counterweight kick sits under a different percussion pocket. The metal knocks lean into the next beat while the heel stays on the floor.",
            1, 8, {"Rubber heel", "Light metal", "Latch taps"}, "Rubber heel", 0, "body"},
        {"Keep the bass under the rail", "The kick keys Pulse Duck before Alloy. Bass Protect keeps low frequencies close to the latency-aligned dry signal while drive changes the upper harmonics.",
            9, 20, {"Rubber heel", "C sub", "Rail bass", "Rail bus"}, "Rail bus", 1, "bassCutoff"},
        {"Air in the break", "Vector's noise feeds the filter and envelope on the Air track. Its longer attacks emerge in the gap between the short latch echoes.",
            25, 32, {"Air on the stairs", "Latch taps", "Latch echo", "Curtain plate"}, "Air on the stairs", -1, "layerANoise"},
        {"Open the rail", "The Rail bass macro opens both filters and brings in the detuned layer. The independent C sub keeps the weight. Listen to the edge of the saw open over the alternating metal.",
            33, 40, {"Rail bass", "C sub", "Light metal"}, "Rail bass", -1, "macro1"},
        {"Move the metal", "The pan curve answers itself from left to right inside every bar. The separate swing echo replies to taps across the stereo field.",
            41, 56, {"Light metal", "Latch taps", "Latch echo"}, "Light metal", 0, "track:pan"},
        {"Leave the key to the next track", "The last eight bars thin out into just the heel, metal and the last filtered reply. The drum bus uses the linked RMS detector.",
            57, 64, {"Rubber heel", "Light metal", "Door drums"}, "Door drums", 0, "detectorMode"}
        }); result.failed()) return result;
    if (auto result = saveSession(song); result.failed()) return result;
    output = std::move(song);
    return Result::ok();
}
}
