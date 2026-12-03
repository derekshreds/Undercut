#include "CounterweightLowRipple.h"
#include "Counterweight.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include <algorithm>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::lane;
using factorySound::patch;

Track* findTrack(Session& song, const String& name)
{
    const auto track = std::find_if(song.tracks.begin(), song.tracks.end(),
        [&](const auto& strip) { return strip.name == name; });
    return track == song.tracks.end() ? nullptr : &*track;
}

struct BassAutomation
{
    std::vector<Point> opening{{0., 14.f}};
    std::vector<Point> roomSend{{0., 0.f}};
};

BassAutomation shapeBass(const Track& bass)
{
    BassAutomation automation;
    for (const auto& clip : bass.clips)
        for (const auto& note : clip.notes)
        {
            const auto at = clip.beat + note.beat;
            const auto length = note.length;
            const auto pairBeat = std::fmod(at, 8.);
            const bool main = at >= 288. && at < 384.;
            const bool windup = at >= 256. && at < 288.;
            const bool tail = at >= 384.;
            const bool held = length >= .63;
            const bool accent = note.velocity > .87f;
            const bool answer = pairBeat > 4.;
            const float strike = (main ? 19.f : (windup ? 15.f : 10.f)) + (accent ? 8.f : 0.f);
            const float peak = main ? (held ? 96.f : 74.f) :
                               (windup ? (held ? 84.f : 65.f) :
                                (tail ? 55.f : (held ? 71.f : 54.f)));
            const float top = peak - (1.f - note.velocity) * (held ? 20.f : 47.f);
            const double shoulder = accent ? .12 : .24;
            const double crest = held ? (answer ? .71 : .53) : (accent ? .46 : .57);
            const double fall = answer && held ? .91 : .83;
            automation.opening.insert(automation.opening.end(),
                {{at, strike}, {at + length * shoulder, strike + (held ? 7.f : 14.f),
                                Interpolation::bezier, accent ? .21f : .41f, answer ? .89f : .69f},
                 {at + length * crest, top}, {at + length * fall, top * (held ? .82f : .62f)},
                 {at + length, 14.f}});

            if (held && ((main && pairBeat > 4. && pairBeat < 7.5) ||
                         ((windup || (at >= 128. && at < 192.)) && pairBeat > 4. && pairBeat < 6.)))
            {
                const float level = main ? .98f : .59f;
                automation.roomSend.insert(automation.roomSend.end(),
                    {{at, 0.f}, {at + length * .42, level * .22f},
                     {at + length * .61, level}, {at + length * .96, level},
                     {at + length + .055, 0.f}});
            }
        }
    return automation;
}

Track makeSub(const Track& bass)
{
    auto floor = makeTrack("midi", "Sub foundation", 0);
    floor.colour = Colour(0xff85998f);
    floor.gain = 1.01f;
    floor.outputId = bass.outputId;
    floor.clips = bass.clips;
    for (auto& clip : floor.clips)
    {
        clip.id = Uuid().toString();
        clip.clipGroupId.clear();
        for (auto& note : clip.notes)
            if (note.pitch > 39)
                note.pitch -= 12;
    }
    floor.instrumentPlugin = patch("vector", "Bass / Velvet Current", {{"oscAShape", 3},
        {"oscAUnison", 1}, {"oscALevel", 91}, {"oscBLevel", 0}, {"layerBLevel", 0}, {"voiceMode", 1},
        {"cutoff", 160}, {"resonance", 0}, {"envAmount", 0}, {"ampAttack", 4.2f},
        {"ampDecay", 198}, {"ampSustain", 81}, {"ampRelease", 55}, {"delayMix", 0}, {"output", -10.9f}});
    floor.instrument = floor.instrumentPlugin.identifier;
    return floor;
}

Result publishGuide(const Session& song)
{
    return productionNotes::publish(song,
        "Counterweight's original 126 BPM performance and kit with a driven low saw on its original bass notes. "
        "Each swell has an audible start and stop inside the old pocket. Selected note endings feed a filtered "
        "Halo return, while the extra sine follows the rhythm in mono.",
        {{"The old bass pocket", "The first bass note still starts half a beat after the kick. The short notes "
          "stay short, and the weaker pickups still sit slightly behind the sixteenth grid.",
          1, 8, {"Pneumatic kick", "Counterweight bass", "Sub foundation"}, "Counterweight bass", -1, "clip:notes"},
         {"The original hook answers", "Flywheel retains its original pitch and length. It rises a fifth, "
          "then falls away so the bass can finish the phrase.",
          9, 16, {"Flywheel saw", "Counterweight bass", "Pneumatic kick"}, "Flywheel saw", -1, "cutoff"},
         {"Sub through the swell", "The sine follows the same attacks, releases and pitch dives. High answer notes "
          "fold down an octave here, so the bottom stays at a consistent register.",
          33, 40, {"Sub foundation", "Counterweight bass", "Low end"}, "Sub foundation", -1, "clip:notes"},
         {"Space before the return", "The original breakdown leaves a gap in the bass. Open fifths and the reversed "
          "Vector print carry that gap into Windup. The low saw arrives on the same offbeat as the original.",
          49, 72, {"Open fifths", "Reverse print", "Pneumatic kick", "Counterweight bass"}, "Open fifths", -1, "layerBLevel"},
         {"Swell on the same notes", "The original cutoff and phase modulation still shape the attack. Open low saw rises "
          "inside the held bass gates and drops back for the next attack. Compare Original Counterweight mix in Previous saves.",
          73, 88, {"Counterweight bass", "Sub foundation", "Flywheel saw"}, "Counterweight bass", -1, "macro1"},
         {"The tail goes around the kick", "Only selected bass endings reach the filtered Halo return. Compare "
          "Low Ripple still room in Previous saves to isolate the Late orbit motion.",
          73, 88, {"Counterweight bass", "Wall reflections", "Sub foundation"}, "Wall reflections", 1, "lateOrbitDepth"}});
}
}

juce::Result makeCounterweightLowRipple(const File& folder, Session& result)
{
    if (folder.isSymbolicLink())
        return Result::fail("Choose a fresh folder for Counterweight - Low Ripple.");
    Session song;
    if (auto status = makeCounterweight(folder, song); status.failed()) return status;
    const auto copiedManifest = sessionFile(song);
    const auto copiedGuide = productionNotes::file(song);
    if (copiedManifest.getParentDirectory() != folder || copiedGuide.getParentDirectory() != folder.getChildFile("Guides") ||
        !copiedManifest.existsAsFile() || copiedManifest.isSymbolicLink() ||
        !copiedGuide.existsAsFile() || copiedGuide.isSymbolicLink())
        return Result::fail("Could not identify the fresh local Counterweight files.");
    if (auto status = saveWorkingVersion(song, "Original Counterweight mix"); status.failed()) return status;
    song.name = "Counterweight - Low Ripple";

    auto* bass = findTrack(song, "Counterweight bass");
    auto* backing = findTrack(song, "Saw bus");
    auto* lowEnd = findTrack(song, "Low end");
    if (bass == nullptr || backing == nullptr || lowEnd == nullptr)
        return Result::fail("Could not find Counterweight's original bass and buses.");
    auto sub = makeSub(*bass);
    const auto bassInstance = bass->instrumentPlugin.instanceId;
    bass->instrumentPlugin = patch("vector", "Bass / Low Ripple", {{"cutoff", 235}, {"macro1", 14}, {"output", -5.8f}});
    bass->instrumentPlugin.instanceId = bassInstance;
    bass->instrument = bass->instrumentPlugin.identifier;
    bass->gain = 1.63f;
    bass->inserts = {patch("spectral-eq", "", {{"band2_hz", 109}, {"band2_gain", .8f},
        {"band3_hz", 246}, {"band3_gain", 1.2f}, {"band3_q", .81f}})};
    if (bass->instrumentPlugin.state.isEmpty() || bass->inserts[0].state.isEmpty() || sub.instrumentPlugin.state.isEmpty())
        return Result::fail("Could not prepare the Low Ripple saw and sine.");

    auto shade = patch("spectral-eq", "", {{"band7_hz", 960}, {"band7_gain", -2.6f}});
    if (shade.state.isEmpty())
        return Result::fail("Could not make room for the bass in the saw bus.");
    backing->inserts.push_back(std::move(shade));
    backing->automation = {{0., backing->gain}, {264., backing->gain}, {281., 1.10f}, {288., 1.02f},
                           {384., 1.02f}, {402., 1.15f}, {414., backing->gain}};

    auto foundation = patch("spectral-eq", "", {{"band2_hz", 118}, {"band2_gain", 1.8f},
        {"band3_hz", 219}, {"band3_gain", 1.5f}, {"band3_q", .62f}});
    if (foundation.state.isEmpty())
        return Result::fail("Could not prepare the bass bus tone.");
    lowEnd->inserts.push_back(std::move(foundation));

    auto wall = makeTrack("return", "Wall reflections", 0);
    wall.colour = Colour(0xff9386a4);
    wall.gain = 1.28f;
    wall.inserts = {
        patch("spectral-eq", "", {{"band1_enabled", 1}, {"band1_hz", 233},
            {"band8_enabled", 1}, {"band8_hz", 2230}}),
        patch("reverb", "Vocal plate", {{"predelay", 31}, {"size", 62}, {"decay", 1.51f},
            {"diffusion", 78}, {"bass", .35f}, {"air", .49f}, {"lowCross", 382}, {"highCross", 4300},
            {"motion", 15}, {"balance", 88}, {"width", 100}, {"lateWidth", 111}, {"mix", 100},
            {"lateOrbitDepth", 0}, {"lateOrbitPeriod", 2}, {"lateOrbitPhase", 0}})};
    if (wall.inserts[0].state.isEmpty() || wall.inserts[1].state.isEmpty())
        return Result::fail("Could not prepare the Wall reflections return.");

    auto envelope = shapeBass(*bass);
    if (!lane(*bass, bass->instrumentPlugin, "macro1", envelope.opening))
        return Result::fail("Could not write the Open low saw curve.");
    bass->sends.push_back({wall.id, 0.f, false, true, std::move(envelope.roomSend)});

    const std::vector<Point> period{{0., 3, Interpolation::hold}, {285., 2, Interpolation::hold},
        {352., 1, Interpolation::hold}, {400., 2, Interpolation::hold}};
    const std::vector<Point> phase{{0., 0, Interpolation::hold}, {285., 0, Interpolation::hold},
        {352., 180, Interpolation::hold}, {400., 0, Interpolation::hold}};
    if (!lane(wall, wall.inserts[1], "lateOrbitPeriod", period) ||
        !lane(wall, wall.inserts[1], "lateOrbitPhase", phase))
        return Result::fail("Could not write the Late orbit rhythm.");
    const auto subIndex = int(song.tracks.size());
    song.tracks.push_back(std::move(sub));
    song.tracks.push_back(std::move(wall));
    if (auto status = saveWorkingVersion(song, "Low Ripple still room"); status.failed()) return status;
    auto& tail = song.tracks.back();
    const std::vector<Point> depth{{0., 0}, {128., 0}, {133., 62}, {186., 66}, {192., 0},
        {263., 0}, {269., 56}, {282., 51}, {285., 0}, {288., 0}, {292., 99}, {340., 96},
        {350., 0}, {352., 0}, {356., 96}, {378., 92}, {384., 0}};
    if (!lane(tail, tail.inserts[1], "lateOrbitDepth", depth))
        return Result::fail("Could not write the Late orbit depth.");

    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto status = exportMidiArrangement(song, midi.getChildFile("Counterweight - Low Ripple - score.mid")); status.failed())
        return status;
    if (auto status = exportMidi(song, subIndex, midi.getChildFile("Sub foundation.mid")); status.failed())
        return status;
    if (!copiedGuide.deleteFile()) return Result::fail("Could not replace the copied production guide.");
    if (auto status = publishGuide(song); status.failed()) return status;
    if (!copiedManifest.deleteFile()) return Result::fail("Could not replace the copied session with the remix.");
    if (auto status = saveSession(song); status.failed()) return status;
    result = std::move(song);
    return Result::ok();
}
}
