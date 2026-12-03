#include "../Source/AI/ScoreGuide.h"
#include "../Source/AI/Lyria.h"
#include <stdexcept>
namespace studio
{
void checkScoreGuide()
{
    using namespace juce;
    auto check = [](bool ok, String why) {
        if (!ok)
            throw std::runtime_error(("MIDI score guide: " + why).toStdString());
    };
    Session s;
    s.name = "Studio test";
    s.bpm = 120;
    s.bars = 4;
    s.loopStart = 4.;
    s.loopEnd = 8.;
    auto keys = makeTrack("midi", "Electric piano", 0);
    Clip c;
    c.beat = 2;
    c.length = 7;
    c.name = "Chorus voices";
    c.file = "Sources/MIDI/private-name.mid";
    c.notes = {
        {60, 1, 4, .6f, 4}, {64, 1, 4, .5f, 5}, {67, 1, 4, .7f, 6}, {71, 1, 4, .5f, 7}, {90, 6.5, .4, .7f}};
    c.controls = {{MidiControlType::cc, 4, 1, 13, .25},
                  {MidiControlType::cc, 4, 1, 87, 3.},
                  {MidiControlType::pitchBend, 4, 0, 4096, 2.5},
                  {MidiControlType::polyPressure, 5, 64, 97, 2.7}};
    keys.clips.push_back(c);
    s.tracks.push_back(keys);
    auto hidden = keys;
    hidden.name = "Muted reference";
    hidden.mute = true;
    s.tracks.push_back(hidden);
    const auto loop = lyria::scoreGuide(s, -1, -1, true);
    check(loop.contains("4 quarter-note beats (2 s)") && loop.contains("Cmaj7") &&
              loop.contains("C4/3@76 held") && loop.contains("mod wheel 13 to 87") &&
              loop.contains("pitch bend -4096") && loop.contains("key pressure 97"),
          "Selected range, held-note crop, harmony, dynamics or expression was wrong: " + loop);
    check(!loop.contains("Muted reference") && !loop.contains("private-name") && !loop.contains("F#6"),
          "Unselected material or path included");
    auto whole = lyria::scoreGuide(s, 1, 0, false);
    check(whole.contains("Muted reference") && whole.contains("F#6") && whole.contains("Chorus voices"),
          "Explicitly chosen clip unavailable");
    check(lyria::scoreGuide(s, 2, 0, false).isEmpty(), "Invalid clip supplied a reference");
    s.loopStart = 12;
    s.loopEnd = 15;
    check(lyria::scoreGuide(s, -1, -1, true).isEmpty(), "Empty section supplied text");
    for (int i = 0; i < 2048; ++i)
        s.tracks[0].clips[0].notes.push_back({40 + (i % 50), double(i) / 400., .03, .8f, 1 + i % 16});
    auto large = lyria::scoreGuide(s, 0, 0, false);
    check(large.length() <= lyria::maxScoreCharacters && large.contains("excerpt"),
          "Dense input was not bounded and labeled");
    lyria::Brief b;
    b.direction = "An instrumental variation";
    b.scoreGuide = "Only the producer's edited text";
    check(lyria::requestBody(b)["input"].toString().contains(b.scoreGuide), "Edited guide missing");
    b.scoreGuide.clear();
    check(!lyria::requestBody(b)["input"].toString().contains("producer's MIDI score"),
          "Removing a guide still sends it");
}
} // namespace studio
