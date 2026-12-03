#include "AftertouchClub.h"
#include "BackPressureVoices.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "Meridian.h"
#include "ProductionNotes.h"
#include <array>
#include <cmath>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double mainTempo = 127., dubTempo = 124.;
enum Part
{
    roundBass,
    rubberBass,
    kitKick,
    kitTop,
    parts
};
struct Hit
{
    int pad;
    double beat, gate;
    float velocity;
    bool answer;
};
// A two-bar question beginning before the offbeat, a short double, and a longer low answer. The
// second pair of bars changes the last two stresses; the kick stays firm under both versions.
constexpr Hit a[]{{0, .24, .57, .94f, false},
                  {0, 1.50, .18, .81f, false},
                  {1, 1.802, .13, .62f, true},
                  {2, 2.395, .42, .88f, true},
                  {0, 3.50, .37, .87f, false}};
constexpr Hit reply[]{{8, .29, .50, .92f, true},
                      {2, .826, .14, .60f, true},
                      {0, 1.53, .39, .90f, false},
                      {3, 2.335, .56, .85f, true},
                      {0, 3.59, .28, .86f, false}};
constexpr Hit c[]{{0, .24, .56, .94f, false},
                  {9, 1.30, .15, .64f, true},
                  {0, 1.55, .21, .82f, false},
                  {1, 2.27, .62, .91f, true},
                  {0, 3.52, .34, .89f, false}};
constexpr Hit d[]{{0, .20, .68, .92f, true},
                  {2, 1.50, .21, .89f, false},
                  {3, 2.29, .47, .78f, true},
                  {0, 3.36, .17, .73f, false},
                  {0, 3.684, .21, .86f, false}};
constexpr Hit returnA[]{{0, .22, .64, .98f, true},
                        {6, 1.31, .14, .63f, false},
                        {1, 1.55, .15, .71f, true},
                        {0, 2.285, .59, .92f, false},
                        {2, 3.405, .21, .91f, true}};
constexpr Hit returnB[]{{8, .277, .41, .95f, false}, {0, .812, .16, .73f, true},  {1, 1.385, .41, .92f, true},
                        {0, 2.52, .33, .92f, false}, {3, 3.267, .18, .68f, true}, {0, 3.54, .30, .90f, true}};
struct Section
{
    const char *name;
    int bars;
    int intensity;
};
const std::vector<Section> hookSections{{"First pressure", 8, 3}, {"Second pressure", 8, 4}};
const std::vector<Section> recordSections{{"Pressure test", 8, 0},
                                          {"Seal", 8, 1},
                                          {"Compression", 16, 2},
                                          {"Contact", 16, 3},
                                          {"Negative space", 12, -1},
                                          {"Open valve", 4, -2},
                                          {"Rebound", 24, 4},
                                          {"Runout", 8, 5},
                                          {"Bleed", 8, 6}};
const std::vector<Section> dubSections{{"Air lock", 8, 0},    {"First pocket", 12, 1}, {"Baixo", 16, 3},
                                       {"Slip under", 8, -1}, {"Held breath", 8, -2},  {"Reflux", 20, 4},
                                       {"Open ground", 8, 5}, {"Pressure falls", 8, 6}};
void note(Clip &c, int p, double at, double length, float vel)
{
    if (at >= 0 && at < c.length && length > 0)
        c.notes.push_back({36 + p, at, std::min(c.length - at, length), std::clamp(vel, .01f, 1.f), 1, .41f});
}
void motion(Clip &c, double at, double length)
{
    for (auto v : std::initializer_list<std::pair<double, int>>{
             {0., 8192}, {.61, 8192}, {.78, 7240}, {.91, 5490}, {1., 8192}})
        if (at + v.first * length < c.length)
            c.controls.push_back({MidiControlType::pitchBend, 1, 0, v.second, at + v.first * length});
}
template <size_t N>
void played(std::array<Clip, parts> &lane, int local, double b, const Hit (&notes)[N], int intensity)
{
    for (size_t i = 0; i < N; ++i)
    {
        const auto &h = notes[i];
        if (intensity == 0 || (intensity == 1 && ((local < 2 && i > 0) || (i % 2 == 1))) ||
            (intensity == 6 && (i > 1 || local >= 4)))
            continue;
        if ((intensity == 2 || intensity == 5) && local % 8 == 7 && i + 1 == N)
            continue;
        const bool swap = intensity == 4 && local % 8 >= 4;
        auto &part = lane[(h.answer != swap) ? rubberBass : roundBass];
        int pad = h.pad;
        if (intensity == 2 && local % 8 == 6 && i == 0)
            pad = 3;
        if (intensity == 4 && local % 8 == 7 && i == 0)
            pad = 10;
        note(part, pad, b + h.beat, h.gate, h.velocity * (intensity == 1 ? .86f : intensity == 6 ? .77f : 1.f));
        if (i + 1 == N && local % 8 == 7)
            motion(part, b + h.beat, h.gate + .055);
    }
}
void drums(std::array<Clip, parts> &lane, int local, double b, int level, int count)
{
    auto &kick = lane[kitKick];
    auto &metal = lane[kitTop];
    const int rev = local % 8;
    const bool breakDown = level == -1, build = level == -2, exit = level == 6;
    for (int j = 0; j < 4; ++j)
    {
        if ((!breakDown || (local == 0 && j == 0) || (local >= count - 3 && j % 2 == 0)) &&
            (!build || local + 1 < count || j < 2) && (!exit || local < count - 1 || j == 0) &&
            !(rev == 7 && j == 3 && (level == 3 || level == 5)))
            note(kick, 0, b + j, .20, float(j == 0 ? .98 : j == 2 ? .945 : .91));
        if (!breakDown && (!build || local + 1 < count) && (!exit || local < count - 2) &&
            (level > 0 || local >= 4))
        {
            if (j == 1 || j == 3)
                note(metal, 2, b + j + .011 + .003 * ((local + j) % 3), .22, j == 1 ? .82f : .91f);
            if ((j + local) % 4 == 1 || level >= 3)
                note(metal, 4, b + j + .50 + (j % 2 ? .007 : 0.), .16, .60f + .052f * ((local + j) % 4));
            if (j == 3 && (local % 3 == 1 || rev == 6))
                note(metal, 5, b + j + .503, .26, .76f);
        }
        if ((level == 2 || level == 3 || level == 4 || level == 5) && local % 2 == 0 && j % 2 == 0)
            note(metal, 8, b + j + .277, .14, .49f + .043f * j);
    }
    if (breakDown)
    {
        if (rev % 2 == 1)
            note(metal, 3, b + 2.51, .29, .71f);
        if (local >= 6)
        {
            note(metal, 8, b + .78, .25, .52f);
            note(metal, 4, b + 3.51, .16, .56f);
        }
    }
    else if (build)
    {
        const auto step = local == 3 ? .25 : .50;
        for (double p = local > 1 ? .0 : 2.; p < (local == 3 ? 2.55 : 4.); p += step)
            note(metal, 9, b + p, .13, float(.34 + .075 * local + .024 * p));
    }
    else if (level >= 1 && !exit)
    {
        if (rev == 1 || rev == 5)
        {
            note(metal, 3, b + 1.785, .24, .71f);
            note(metal, 6, b + 3.286, .12, .66f);
        }
        if (rev == 3 || rev == 7)
        {
            note(metal, 7, b + .785, .26, .76f);
            if (level == 4)
                note(metal, 3, b + 2.795, .18, .69f);
        }
        if (rev == 7 && level >= 3)
        {
            note(metal, 9, b + 3.25, .14, .48f);
            note(metal, 9, b + 3.54, .11, .64f);
            note(metal, 9, b + 3.795, .10, .73f);
        }
        if (local == 0 && level >= 3)
            note(metal, 10, b, .68, .81f);
        if (rev == 6 && level >= 3)
            note(metal, 11, b + 3.53, .44, .74f);
    }
}
void bass(std::array<Clip, parts> &p, int local, double b, int level)
{
    if (level == -1 || level == -2)
    {
        if ((level == -1 && local % 4 == 0) || (level == -2 && local < 3))
        {
            auto &v = p[level == -1 ? roundBass : rubberBass];
            note(v, level == -1 ? 0 : 8, b + .29, level == -1 ? 1.54 : .63, level == -1 ? .74f : .88f);
            if (level == -2)
            {
                note(p[roundBass], 3, b + 2.53, .40, .71f);
                note(p[rubberBass], 9, b + 3.29, .21, .68f);
            }
        }
        return;
    }
    if (level == 0)
    {
        if (local == 2 || local == 6)
            note(p[roundBass], 0, b + 3.35, .49, .77f);
        if (local == 7)
            note(p[rubberBass], 9, b + 1.56, .23, .66f);
        return;
    }
    if (level == 4 && local % 4 == 0)
        played(p, local, b, returnA, level);
    else if (level == 4 && local % 4 == 1)
        played(p, local, b, returnB, level);
    else
        switch (local % 4)
        {
        case 0:
            played(p, local, b, a, level);
            break;
        case 1:
            played(p, local, b, reply, level);
            break;
        case 2:
            played(p, local, b, c, level);
            break;
        default:
            played(p, local, b, d, level);
            break;
        }
}
void dubGroove(std::array<Clip, parts> &lane, int bar, double b, int level, int bars)
{
    auto &low = lane[roundBass];
    auto &saw = lane[rubberBass];
    auto &k = lane[kitKick];
    auto &top = lane[kitTop];
    const bool breaking = level == -1 || level == -2, returning = level == 4 || level == 5;
    for (int j = 0; j < 4; ++j)
    {
        if ((!breaking || (level == -1 && bar == 0 && j == 0) ||
             (level == -2 && bar >= 4 && (bar < bars - 1 || j < 2))) &&
            !(level == 6 && bar == bars - 1 && j > 0) && !(bar == bars - 1 && j == 3 && level >= 3))
            note(k, 0, b + j, .21, j == 0 ? .97f : .92f);
        if ((!breaking || level == -2 && bar >= 3) && (bar > 1 || level > 0) &&
            (j == 1 || j == 3 || returning && bar % 2 == 0))
            note(top, (j == 3 && bar % 4 == 2) ? 5 : 4, b + j + .508, .17, j % 2 ? .74f : .53f);
        if (!breaking && level > 0 && level < 6 && (j == 3 || (j == 1 && bar % 4 == 2)))
            note(top, 2, b + j + .013, .21, j == 3 ? .78f : .57f);
    }
    if (breaking)
    {
        if (bar % 2 == 0)
        {
            note(low, level == -2 ? 8 : 0, b + .19, level == -1 ? 1.18 : .68, .83f);
            if (level == -2 && bar >= 4)
                note(saw, 3, b + 2.55, .34, .74f);
        }
        if (bar % 2 == 1)
            note(top, 7, b + 2.46, .36, .72f);
        if (bar == bars - 1)
            note(top, 11, b + 1.5, .65, .62f);
        return;
    }
    if (level == 0 && bar < 4)
    {
        if (bar % 2 == 1)
            note(top, 6, b + 3.255, .11, .6f);
        return;
    }
    if (level == 6 && bar >= 4)
        return;
    for (int j = 0; j < 4; ++j)
    {
        if ((bar % 4 == 3 && j == 2) || (level == 0 || level == 1 || level == 6) && j % 2 == 1)
            continue;
        const bool pickup = returning && bar % 4 == 1 && j == 3;
        const int pad = bar % 8 == 7 && j > 1 ? 3 : (returning && j == 2 && bar % 4 == 2 ? 1 : 0);
        note(low, pad, b + j + .105 + .012 * ((bar + j) % 3), pickup ? .48 : .72, .84f + .04f * ((bar + j) % 3));
        if (pickup)
        {
            note(saw, 2, b + j + .64, .20, .84f);
            note(low, 0, b + j + .856, .09, .56f);
        }
        else if ((bar % 4 == 1 && j == 1) || (bar % 4 == 2 && j == 3))
            note(saw, bar % 2 ? 9 : 2, b + j + .72, .21, .81f);
    }
    if (bar % 8 == 6)
    {
        note(saw, 10, b + 1.64, .28, .85f);
        note(saw, 3, b + 3.625, .24, .79f);
    }
    if (bar % 4 == 0)
        note(top, 3, b + 2.78, .26, .65f);
    if (bar % 4 == 3)
    {
        note(top, 7, b + .762, .19, .66f);
        note(top, 6, b + 3.28, .16, .57f);
    }
    if (level >= 3 && bar % 4 == 1)
        note(top, 8, b + 1.278, .15, .52f);
    if (level >= 3 && bar == 0)
        note(top, 10, b, .71, .64f);
}
void pump(std::vector<Point> &points, double beat, float depth, double peakTime)
{
    points.push_back({beat, depth, Interpolation::bezier, .03f, .27f});
    points.push_back({beat + .17, .32f, Interpolation::bezier, .12f, .94f});
    points.push_back({beat + peakTime, 1.f, Interpolation::bezier, .24f, .81f});
    points.push_back({beat + .79, .91f, Interpolation::linear});
    points.push_back({beat + .966, depth + .035f, Interpolation::linear});
}
Track channel(String name, PluginSlot instrument, uint32 colour, float level)
{
    auto t = makeTrack("midi", name, 0);
    t.instrument = "meridian";
    t.instrumentPlugin = std::move(instrument);
    t.colour = Colour(colour);
    t.gain = level;
    return t;
}
} // namespace
juce::Result makeAftertouchClub(const File &dir, Session &result, bool hookOnly, bool baixoDub)
{
    if (dir.exists() && (!dir.isDirectory() || dir.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose a new Back Pressure folder.");
    const double tempo = baixoDub ? dubTempo : mainTempo;
    Session s;
    s.folder = dir;
    s.name = baixoDub ? "Back Pressure - Baixo Dub" : hookOnly ? "Back Pressure - hook" : "Back Pressure";
    s.bpm = tempo;
    s.renderBits = 24;
    s.renderRate = 48000;
    s.measureMixdown = true;
    if (auto r = createLayout(dir); r.failed())
        return r;
    PluginSlot fm, saw, kit;
    if (auto r = pressure::instrument(dir, pressure::Bank::phaseBass, fm); r.failed())
        return r;
    if (auto r = pressure::instrument(dir, pressure::Bank::sawBass, saw); r.failed())
        return r;
    if (auto r = pressure::instrument(dir, pressure::Bank::drums, kit); r.failed())
        return r;
    auto p = channel("Pneumatic FM", fm, 0xff7fc9b1, 1.03f), q = channel("Rubber teeth", saw, 0xffa992db, 1.12f);
    auto k = channel("Piston kick", kit, 0xffd59c78, .88f);
    kit.instanceId = Uuid().toString();
    auto percussion = channel("Wire room", kit, 0xffd4ba74, .87f);
    auto low = makeTrack("group", "Manifold", 0), dr = makeTrack("group", "Housings", 1),
         verb = makeTrack("return", "Side room", 2);
    low.colour = Colour(0xff66ba9c);
    dr.colour = Colour(0xffcf9677);
    verb.colour = Colour(0xffbaa7d6);
    p.outputId = q.outputId = low.id;
    k.outputId = percussion.outputId = dr.id;
    low.inserts = {patch("compressor", "",
                         {{"threshold", -19}, {"ratio", 2.2f}, {"attack", 7}, {"release", 94}, {"mix", 56}})};
    low.inserts[0].sidechainTrackId = k.id;
    dr.inserts = {patch("compressor", "",
                        {{"threshold", -16}, {"ratio", 2.1f}, {"attack", 26}, {"release", 87}, {"mix", 55}})};
    verb.inserts = {
        patch("reverb", "Near reflections", {{"predelay", 19}, {"decay", .71f}, {"width", 97}, {"mix", 100}})};
    verb.postFx = {
        patch("eq", "",
              {{"bass", -17}, {"bassHz", 250}, {"mid", -1.3f}, {"midHz", 1100}, {"air", -4.1f}, {"airHz", 5000}})};
    verb.gain = .81f;
    percussion.sends = {{verb.id, .24f, false, true, {}}};
    q.sends = {{verb.id, .07f, false, true, {}}};
    const auto &scheme = hookOnly ? hookSections : baixoDub ? dubSections : recordSections;
    auto air = makeTrack("audio", "Return tube", 4);
    air.colour = Colour(0xff8b9cba);
    air.gain = .38f;
    air.sends = {{verb.id, .40f, false, true, {}}};
    std::vector<Point> roomDecay, pmAttack;
    const double tubeSeconds = 8. * 4. * 60. / tempo;
    if (!hookOnly)
        if (auto r = pressure::resonatorRoom(dir.getChildFile("Sources/Audio/Return tube.wav"), tubeSeconds);
            r.failed())
            return r;
    if (baixoDub)
    {
        p.gain = 1.27f;
        q.gain = .91f;
        percussion.gain = .81f;
        k.gain = .87f;
        verb.gain = .93f;
    }
    int start = 0;
    for (const auto &section : scheme)
    {
        SongSection m;
        m.name = section.name;
        m.beat = start * 4.;
        m.colour = Colour::fromHSV(std::fmod(.31f + .083f * float(s.sections.size()), 1.f), .46f, .88f, 1.f);
        s.sections.push_back(m);
        std::array<Clip, parts> regions;
        for (auto &c : regions)
        {
            c.beat = m.beat;
            c.length = 4. * section.bars;
            c.name = m.name;
        }
        for (int bar = 0; bar < section.bars; ++bar)
        {
            const double offset = 4. * bar;
            if (baixoDub)
            {
                dubGroove(regions, bar, offset, section.intensity, section.bars);
                for (int pulse = 0; pulse < 4; ++pulse)
                {
                    const double absolute = (start + bar) * 4. + pulse;
                    if (section.intensity >= 0)
                    {
                        pump(p.automation, absolute, .11f, .515 + (bar % 3) * .022);
                        pump(q.automation, absolute, .24f, .445 + (pulse % 2) * .025);
                    }
                    else
                    {
                        p.automation.push_back({absolute, .79f});
                        q.automation.push_back({absolute, .64f});
                    }
                }
            }
            else
            {
                drums(regions, bar, offset, section.intensity, section.bars);
                bass(regions, bar, offset, section.intensity);
                if (section.intensity == 0 && (bar == 1 || bar == 3))
                    note(regions[kitTop], 6, offset + 3.265, .16, .61f);
                if (section.intensity == 4 && bar % 8 == 6)
                {
                    note(regions[kitTop], 7, offset + 1.292, .2, .68f);
                    note(regions[kitTop], 3, offset + 3.515, .19, .71f);
                }
            }
            if (section.intensity == -1 && bar % 4 == 2)
                note(regions[kitTop], 11, offset + 1.51, .8, .63f);
        }
        std::array<Track *, parts> tracks{&p, &q, &k, &percussion};
        for (int i = 0; i < parts; ++i)
            if (!regions[i].notes.empty())
                tracks[i]->clips.push_back(std::move(regions[i]));
        if (!hookOnly)
        {
            const double b = start * 4., end = b + section.bars * 4.;
            const bool soft = section.intensity < 0;
            roomDecay.push_back({b, soft ? 2.65f : baixoDub ? 1.12f : .71f});
            roomDecay.push_back({end - 1.0, soft ? 3.14f : 1.32f});
            pmAttack.push_back({b, soft ? 38.f : baixoDub ? 24.f : 2.f, Interpolation::hold});
            pmAttack.push_back({end - 2., soft ? 8.f : baixoDub ? 46.f : 7.5f, Interpolation::linear});
            q.sends[0].automation.push_back({b, soft ? .28f : baixoDub ? .14f : .07f});
            q.sends[0].automation.push_back({end - 2., soft ? .42f : .13f});
            q.sends[0].automation.push_back({end - .55, soft ? .32f : .46f});
            if (section.intensity == -1 || section.intensity == 5)
            {
                Clip rub;
                rub.name = section.intensity == -1 ? "Friction and room air" : "Room tail";
                rub.file = "Sources/Audio/Return tube.wav";
                rub.beat = b;
                rub.length = section.intensity == -1 ? std::min(32., section.bars * 4.) : 8.;
                rub.offset = section.intensity == -1 ? 0. : tubeSeconds * .62;
                if (section.intensity == 5)
                {
                    rub.gain.trimDb = -7.f;
                    rub.gain.fadeOut = {
                        rub.offset + 2.8, rub.offset + rub.length * 60. / tempo, FadeLaw::smooth, false, {}};
                }
                air.clips.push_back(rub);
            }
        }
        start += section.bars;
    }
    s.bars = start;
    s.songEnd = start * 4.;
    s.loopStart = hookOnly ? 0. : baixoDub ? 52 * 4. : 32 * 4.;
    s.loopEnd = s.loopStart + 16 * 4.;
    s.exportTailSeconds = 1.6;
    s.master = .92f;
    s.masterPostFx = {
        patch("limiter", "", {{"ceiling", -1.1f}, {"drive", 4.4f}, {"release", 100}, {"truePeak", 1}})};
    if (!hookOnly)
    {
        const auto id = meridian::padID(0, "attack");
        if (!factorySound::lane(p, p.instrumentPlugin, id.toRawUTF8(), pmAttack) ||
            !factorySound::lane(verb, verb.inserts.front(), "decay", roomDecay))
            return Result::fail("Could not bind the authored pressure and room controls.");
        SectionOrder alternate;
        alternate.name = baixoDub ? "Dub cut" : "Booth cut";
        for (size_t index = 0; index < s.sections.size(); ++index)
            if (index != 1 && index != 3)
                alternate.sections.push_back(s.sections[index].id);
        s.sectionOrders = {alternate};
    }
    s.tracks = {std::move(p),   std::move(q),  std::move(k),   std::move(percussion),
                std::move(low), std::move(dr), std::move(verb)};
    if (!hookOnly)
        s.tracks.push_back(std::move(air));
    for (int i = 0; i < 4; ++i)
        if (auto r = exportMidi(s, i, dir.getChildFile("Sources/MIDI/" + s.tracks[size_t(i)].name + ".mid"));
            r.failed())
            return r;
    if (auto r = exportMidiArrangement(s, dir.getChildFile("Sources/MIDI/Back Pressure - full score.mid"));
        r.failed())
        return r;
    if (!hookOnly)
    {
        using Lesson = productionNotes::Lesson;
        const std::vector<Lesson> lessons =
            baixoDub
                ? std::vector<
                      Lesson>{{"When the low end arrives",
                               "The first four bars leave room for the kick. Then the PM bass enters early and its "
                               "fader rises into the offbeat. Compare its first two notes against the kick.",
                               1,
                               8,
                               {"Piston kick", "Pneumatic FM", "Wire room"},
                               "Pneumatic FM",
                               -1,
                               {}},
                              {"Shape the rebound",
                               "The fader curve has a low downbeat, a curved attack and a broad offbeat crest. Try "
                               "moving one peak earlier to hear the pocket tighten.",
                               9,
                               16,
                               {"Pneumatic FM", "Piston kick"},
                               "Pneumatic FM",
                               -1,
                               "track:volume"},
                              {"Short saw answers",
                               "The saw instrument answers selected PM notes with clipped higher attacks; the two "
                               "banks play different note lengths. Mute Rubber teeth for one pass to hear the "
                               "gaps.",
                               21,
                               28,
                               {"Pneumatic FM", "Rubber teeth", "Piston kick", "Wire room"},
                               "Rubber teeth",
                               -1,
                               {}},
                              {"Leave the chamber open",
                               "A filtered, rubbed tube resonates under sparse conga strokes while the room tail "
                               "grows. Lower the return to hear the dry room texture.",
                               37,
                               44,
                               {"Pneumatic FM", "Return tube", "Wire room", "Side room"},
                               "Side room",
                               0,
                               "decay"},
                              {"The low voice leads",
                               "On the return the phase-modulated root takes almost every strong offbeat; short "
                               "saw notes answer late in the cycle. Compare a bar with the sub alone and both "
                               "voices.",
                               53,
                               60,
                               {"Pneumatic FM", "Rubber teeth", "Piston kick"},
                               "Pneumatic FM",
                               -1,
                               meridian::padID(0, "attack")},
                              {"The last breath",
                               "The dub drops the small offbeat answers, then removes the bass. Shorten one "
                               "remaining gate and compare the space before the following quarter.",
                               81,
                               88,
                               {"Pneumatic FM", "Piston kick", "Wire room"},
                               "Pneumatic FM",
                               -1,
                               "clip:notes"}}
                : std::vector<Lesson>{
                      {"Seat the kick",
                       "The drum starts with a fast pitched skin and a shorter contact transient. The first rim "
                       "pickup anticipates the next downbeat. Bring the rim forward briefly before comparing the "
                       "full groove.",
                       1,
                       8,
                       {"Piston kick", "Wire room"},
                       "Piston kick",
                       -1,
                       {}},
                      {"Two players, one line",
                       "The round F and the upper saw answer alternate inside one two-bar figure. Shorten the "
                       "second bass pickup and listen for the clap just behind it.",
                       17,
                       24,
                       {"Pneumatic FM", "Rubber teeth", "Wire room"},
                       "Rubber teeth",
                       -1,
                       {}},
                      {"Open the rubber edge",
                       "The recorded saw attacks open a nonlinear filter as they decay. A longer note exposes the "
                       "middle of that sweep. Compare the long F with the clipped C shape.",
                       33,
                       40,
                       {"Rubber teeth", "Pneumatic FM", "Piston kick"},
                       "Rubber teeth",
                       -1,
                       {}},
                      {"Inside the tube",
                       "Noise and bow friction excite three related resonances in the original Return tube "
                       "recording. Temporarily mute the reverb return and listen to the difference between the "
                       "recording and the room.",
                       49,
                       56,
                       {"Return tube", "Pneumatic FM", "Wire room", "Side room"},
                       "Side room",
                       0,
                       "decay"},
                      {"Turn the figure around",
                       "The rebound alternates the order of the two bass colors and adds an earlier "
                       "upper-register answer. Hear the pitch scoops against the straight kick before editing one "
                       "gate.",
                       65,
                       72,
                       {"Pneumatic FM", "Rubber teeth", "Piston kick", "Wire room"},
                       "Pneumatic FM",
                       -1,
                       meridian::padID(0, "attack")},
                      {"Make a mix-out",
                       "Short bass entries leave the last bars to percussion. Listen to the decay on the final "
                       "clap and try a slightly shorter chamber tail.",
                       97,
                       104,
                       {"Pneumatic FM", "Rubber teeth", "Piston kick", "Wire room", "Side room"},
                       "Side room",
                       0,
                       "decay"}};
        if (auto r = productionNotes::publish(
                s,
                baixoDub ? "The minimal dub puts the springing PM voice on the offbeat and leaves shorter answers "
                           "to the rubber saw."
                         : "A 127 BPM club record built from original phase-modulated bass, nonlinear saw "
                           "recordings, modeled skin and metal, and a rubbed resonator.",
                lessons);
            r.failed())
            return r;
    }
    if (auto r = saveSession(s); r.failed())
        return r;
    result = std::move(s);
    return Result::ok();
}
} // namespace studio
