#include "SwitchyardSecondSignal.h"
#include "Switchyard.h"
#include "MidiComp.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include <algorithm>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;

constexpr double comparisonStart = 240., comparisonLength = 32.;
constexpr auto title = "Switchyard - Second Signal";
constexpr auto earlierTake = "Original Switchyard answer";

struct Hit { double onset, gate; int pitch; float velocity; };
constexpr Hit signal[]{{.487,.380,29,.96f}, {.914,.151,32,.72f}, {1.720,.334,36,.92f},
                       {2.540,.491,29,.94f}};
constexpr Hit glimpse[]{{.487,.380,29,.92f}, {.914,.151,32,.69f}, {1.720,.306,36,.84f}};
constexpr Hit reply[]{{.542,.314,39,.87f}, {1.301,.182,36,.79f}, {1.816,.224,34,.76f},
                      {2.552,.514,29,.93f}};
constexpr Hit held[]{{.487,2.583,29,.98f}, {2.978,.371,36,.88f}, {3.589,.183,32,.67f}};
constexpr Hit heldTension[]{{.487,2.518,30,.96f}, {2.938,.390,36,.86f}, {3.627,.183,29,.83f}};
constexpr Hit secondQuestion[]{{.487,.380,29,.96f}, {.914,.151,32,.72f}, {1.720,.334,36,.92f},
                               {2.540,.550,29,.93f}, {3.017,.388,36,.88f}};
constexpr Hit turn[]{{.542,.310,39,.88f}, {1.278,.186,37,.76f}, {1.822,.229,36,.83f},
                     {2.533,.520,29,.94f}, {3.641,.164,32,.68f}};
constexpr Hit close[]{{.542,.330,36,.89f}, {1.280,.181,34,.76f}, {1.819,.232,32,.81f},
                      {2.555,.447,29,.96f}};
constexpr Hit alternateReturn[]{{.487,.371,29,.96f}, {.914,.153,32,.72f}, {1.720,.323,36,.92f},
                                {2.544,.566,32,.93f}, {3.057,.344,29,.89f}};
constexpr Hit finalReply[]{{.542,.364,39,.93f}, {1.290,.236,36,.82f}, {1.816,.241,32,.77f},
                           {2.544,.432,29,.96f}};

template <size_t n>
void play(Clip& clip, const Hit (&shape)[n], double local, float touch = 1.f)
{
    for (const auto& hit : shape)
        clip.notes.push_back({hit.pitch, local + hit.onset, hit.gate, hit.velocity * touch});
}

void writeBridge(Clip& clip)
{
    constexpr Hit foundation[]{{.520,1.31,29,.54f}, {2.632,.453,32,.55f}, {5.772,.660,36,.56f},
        {8.518,.903,29,.58f}, {10.449,.667,36,.53f}};
    constexpr Hit relativeMajor[]{{.494,1.468,32,.69f}, {2.544,.625,36,.59f}, {3.408,.475,39,.67f},
        {4.526,1.145,32,.69f}, {6.505,.589,39,.68f}, {7.424,.411,36,.58f},
        {8.574,.898,39,.68f}, {10.543,.505,34,.58f}, {11.596,.220,31,.53f},
        {12.486,1.455,32,.71f}, {14.543,.471,36,.59f}, {15.436,.391,32,.66f}};
    constexpr Hit backToMinor[]{{.540,1.098,36,.66f}, {2.652,.462,28,.61f}, {4.517,1.565,29,.67f},
        {8.487,1.398,29,.73f}, {10.573,.494,36,.62f}, {13.720,.356,28,.61f}, {14.544,.730,29,.71f}};
    play(clip, foundation, 0.);
    play(clip, relativeMajor, 16., .76f);
    play(clip, backToMinor, 32.);
}

void writePhrases(Track& track)
{
    for (auto& clip : track.clips)
    {
        if (clip.beat == 160.)
        {
            clip.notes.clear();
            writeBridge(clip);
            continue;
        }
        clip.notes.clear();
        const auto firstBar = int(clip.beat / 4.);
        const auto afterBar = int((clip.beat + clip.length) / 4.);
        for (int bar = firstBar; bar < afterBar; ++bar)
        {
            const double local = bar * 4. - clip.beat;
            const int phrase = (bar - firstBar) % 4;
            if (bar < 6 || bar == 59 || bar > 92)
                continue;
            if (bar < 8 || (bar >= 88 && bar <= 92))
                play(clip, glimpse, local, .76f);
            else if (bar < 12)
            {
                if (bar % 2 == 0) play(clip, glimpse, local, .85f);
                else play(clip, close, local, .78f);
            }
            else if (bar == 62 || bar == 74)
                play(clip, held, local);
            else if (bar == 66 || bar == 82)
                play(clip, heldTension, local);
            else if (bar == 75 || bar == 87)
                play(clip, finalReply, local);
            else if (phrase == 0)
            {
                if (bar >= 76) play(clip, alternateReturn, local);
                else play(clip, signal, local, bar >= 60 ? 1.f : .88f);
            }
            else if (phrase == 1)
                play(clip, reply, local, bar >= 60 ? 1.f : .92f);
            else if (phrase == 2)
                play(clip, secondQuestion, local, bar >= 60 ? 1.f : .90f);
            else if (bar == 63 || bar == 71 || bar >= 76)
                play(clip, turn, local);
            else
                play(clip, close, local, bar >= 60 ? 1.f : .91f);
        }
    }
}

Track* findTrack(Session& song, const String& name)
{
    const auto found = std::find_if(song.tracks.begin(), song.tracks.end(),
                                   [&](const auto& track) { return track.name == name; });
    return found == song.tracks.end() ? nullptr : &*found;
}

Clip* drop(Track& track)
{
    const auto found = std::find_if(track.clips.begin(), track.clips.end(),
                                   [](const auto& clip) { return clip.beat == comparisonStart && clip.length == 64.; });
    return found == track.clips.end() ? nullptr : &*found;
}

void placeBridgeFloor(Track& floor)
{
    Clip clip;
    clip.name = "A-flat in the tunnel";
    clip.beat = 176.;
    clip.length = 16.;
    constexpr Hit pedal[]{{.508,3.29,32,.43f}, {4.556,.862,32,.40f},
        {8.585,.802,27,.36f}, {12.505,3.10,32,.46f}};
    play(clip, pedal, 0., .78f);
    const auto before = std::find_if(floor.clips.begin(), floor.clips.end(),
                                   [&](const auto& other) { return other.beat > clip.beat; });
    floor.clips.insert(before, std::move(clip));
}

Result collectAnswer(Clip& current, const Clip& original, String& oldTake)
{
    if (auto status = midiComp::create(current, "Second Signal hook"); status.failed())
        return status;
    MidiTake take;
    take.name = earlierTake;
    take.length = current.length;
    take.sourceStartBeat = current.beat;
    take.ticksPerQuarter = current.midiTicksPerQuarter;
    for (const auto& note : original.notes)
        if (note.beat < comparisonLength)
            take.notes.push_back(note);
    for (const auto& note : current.notes)
        if (note.beat >= comparisonLength)
            take.notes.push_back(note);
    for (const auto& control : original.controls)
        if (control.beat < comparisonLength)
            take.controls.push_back(control);
    for (const auto& control : current.controls)
        if (control.beat >= comparisonLength)
            take.controls.push_back(control);
    return midiComp::addTake(current, std::move(take), &oldTake);
}

Result publishGuide(const Session& song)
{
    return productionNotes::publish(song,
        "A full-length writing edit of Switchyard. The same low saw, drums and effects carry a new four-bar hook. "
        "Two answers change as the tune returns, and a brief A-flat passage gives the original F-minor pulse a way back in.",
        {{"Reveal the signal in pieces", "The first audible notes establish the F, A-flat, C contour. The same attacks "
          "become part of the full question when the groove settles.",
          7, 16, {"Deck kick", "Low saw", "Track bed"}, "Low saw", -1, "clip:notes"},
         {"Leave room for the rim", "Notice the holes after the low reply. The iron rim can answer in the space, "
          "especially just after beat four of the answer bar.",
          25, 32, {"Low saw", "Switch rim", "Rail echo", "Signal echo"}, "Low saw", -1, "clip:notes"},
         {"Take a short way out of F minor", "A-flat, C and E-flat give the tunnel a different center. "
          "An E-flat answer leads to A-flat on both tracks, before the later C and E natural prepare F again.",
          45, 50, {"Low saw", "Track bed", "Tunnel room"}, "Low saw", -1, "clip:notes"},
         {"Move the clap to the new entrance", "On the first full bar after the tunnel the clap lands with the kick. "
          "The later claps go back to the established backbeat.",
          52, 56, {"Palms", "Deck kick", "Low saw"}, "Palms", -1, ""},
         {"Compare the two answers in the whole groove", "Open the MIDI Take editor for the Low saw clip at bar 61. "
          "Select its first eight bars to hear Original Switchyard answer against Second Signal hook. "
          "The kit, sub, instrument and Echo automation are the same in that range.",
          61, 68, {"Low saw", "Track bed", "Deck kick", "Rail echo"}, "Low saw", -1, "clip:notes"},
         {"Return to the signal with a lower ending", "The opening F, A-flat and C remain in place. The answer "
          "changes below them, including the last descent to F before the DJ mix out.",
          77, 88, {"Low saw", "Track bed", "Deck kick"}, "Low saw", -1, "clip:notes"}});
}
}

juce::Result makeSwitchyardSecondSignal(const File& folder, Session& result)
{
    if (folder.isSymbolicLink())
        return Result::fail("Choose a fresh folder for Switchyard - Second Signal.");
    Session song;
    if (auto status = makeSwitchyard(folder, song); status.failed()) return status;
    const auto copiedManifest = sessionFile(song);
    const auto copiedGuide = productionNotes::file(song);
    const auto midi = folder.getChildFile("Sources/MIDI");
    const auto versions = savedVersions(song);
    if (copiedManifest.getParentDirectory() != folder || copiedGuide.getParentDirectory() != folder.getChildFile("Guides") ||
        !copiedManifest.existsAsFile() || copiedManifest.isSymbolicLink() ||
        !copiedGuide.existsAsFile() || copiedGuide.isSymbolicLink() || versions.size() != 2)
        return Result::fail("Could not identify the fresh Switchyard copy.");
    for (const auto& version : versions)
        if (version.getParentDirectory() != versionDirectory(song) || version.isSymbolicLink() ||
            (!version.getFileName().contains("Straight bass motion") && !version.getFileName().contains("Throws parked")))
            return Result::fail("The source copy has an unexpected saved comparison.");

    auto* hook = findTrack(song, "Low saw");
    auto* sub = findTrack(song, "Track bed");
    auto* clap = findTrack(song, "Palms");
    if (hook == nullptr || sub == nullptr || clap == nullptr || drop(*hook) == nullptr)
        return Result::fail("Could not find the original Switchyard musical tracks.");
    const auto originalDrop = *drop(*hook);
    writePhrases(*hook);
    placeBridgeFloor(*sub);
    const auto accent = std::find_if(clap->clips.begin(), clap->clips.end(),
                                    [](const auto& clip) { return std::abs(clip.beat - 209.014) < .00001; });
    if (accent == clap->clips.end())
        return Result::fail("The clap that marks the return is missing.");
    accent->beat = 208.017;
    song.name = title;

    String oldTake;
    if (auto status = collectAnswer(*drop(*hook), originalDrop, oldTake); status.failed()) return status;
    Session earlier = song;
    auto& earlierHook = earlier.tracks[size_t(hook - song.tracks.data())];
    if (auto status = midiComp::selectRange(*drop(earlierHook), oldTake, 0., comparisonLength); status.failed())
        return status;
    for (const auto& version : versions)
        if (!version.deleteFile()) return Result::fail("Could not replace a copied Switchyard comparison.");
    if (auto status = saveWorkingVersion(earlier, "Original answer in this mix"); status.failed()) return status;

    for (const auto* filename : {"Switchyard - score.mid", "Low saw.mid", "Track bed.mid"})
    {
        const auto copied = midi.getChildFile(filename);
        if (!copied.existsAsFile() || copied.isSymbolicLink() || !copied.deleteFile())
            return Result::fail("Could not replace the copied Switchyard MIDI score.");
    }
    if (auto status = exportMidiArrangement(song, midi.getChildFile(String(title) + " - score.mid")); status.failed())
        return status;
    for (const auto* track : {hook, sub})
        if (auto status = exportMidi(song, int(track - song.tracks.data()), midi.getChildFile(track->name + ".mid"));
            status.failed())
            return status;
    if (!copiedGuide.deleteFile()) return Result::fail("Could not replace the copied production guide.");
    if (auto status = publishGuide(song); status.failed()) return status;
    if (!copiedManifest.deleteFile()) return Result::fail("Could not replace the copied session with the new arrangement.");
    if (auto status = saveSession(song); status.failed()) return status;
    result = std::move(song);
    return Result::ok();
}
}
