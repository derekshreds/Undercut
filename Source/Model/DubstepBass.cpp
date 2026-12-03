#include "DubstepBass.h"
#include "Builtins.h"
#include <array>

namespace studio
{
namespace
{
using namespace juce;
using Setting = std::pair<const char *, float>;
using Settings = std::initializer_list<Setting>;
RangedAudioParameter *parameter(AudioProcessor &p, const String &id)
{
    for (auto *item : p.getParameters())
        if (auto *r = dynamic_cast<RangedAudioParameter *>(item); r && r->getParameterID() == id)
            return r;
    return nullptr;
}
PluginSlot patch(const char *id, Settings values)
{
    auto p = createBuiltin(id);
    PluginSlot slot;
    slot.identifier = id;
    for (auto [name, value] : values)
        if (auto *r = parameter(*p, name))
            r->setValueNotifyingHost(r->convertTo0to1(value));
    MemoryBlock data;
    p->getStateInformation(data);
    slot.state = data.toBase64Encoding();
    return slot;
}
Track bass(const String &name, int index, uint32 colour, float gain, Settings values)
{
    auto track = makeTrack("midi", name, index);
    track.instrument = "vector";
    track.instrumentPlugin = patch("vector", values);
    track.colour = Colour(colour);
    track.gain = gain;
    return track;
}
void automate(Track &track, AudioProcessor &device, const char *id, const std::vector<Point> &source)
{
    auto *p = parameter(device, id);
    if (!p || source.empty())
        return;
    ParameterLane lane;
    lane.instanceId = track.instrumentPlugin.instanceId;
    lane.deviceName = device.getName();
    lane.parameterId = id;
    lane.parameterName = p->getName(128);
    lane.parameterIndex = p->getParameterIndex();
    lane.initialValue = p->convertTo0to1(source.front().value);
    for (auto point : source)
    {
        point.value = p->convertTo0to1(point.value);
        lane.points.push_back(point);
    }
    track.parameterLanes.push_back(std::move(lane));
}
enum Voice
{
    sub,
    mouth,
    reese
};
// Sixteenth-note positions in one 4/4 bar. The two mid voices trade phrases above a separately played sub.
struct Hit
{
    int step;
    float duration;
    int semitones;
    Voice timbre;
    float velocity;
};
constexpr Hit a[]{{1, 3.65f, 0, mouth, .98f}, {5, .72f, 0, mouth, .76f},  {7, .72f, 12, mouth, .72f},
                  {9, 2.6f, 0, reese, .95f},  {12, .72f, 7, reese, .83f}, {14, 1.53f, 0, mouth, .89f}};
constexpr Hit b[]{{1, 1.55f, 0, mouth, .95f}, {3, 1.6f, 0, mouth, .81f},  {5, 1.5f, 3, reese, .86f},
                  {9, 3.53f, 0, reese, .99f}, {14, .63f, 7, mouth, .77f}, {15, .73f, 3, mouth, .77f}};
constexpr Hit c[]{{1, 4.42f, 0, reese, .99f},
                  {7, .73f, 7, mouth, .8f},
                  {9, 1.57f, 0, mouth, .92f},
                  {11, 1.62f, 3, mouth, .9f},
                  {14, 1.52f, -2, reese, .86f}};
constexpr Hit d[]{{1, 2.5f, 0, mouth, .95f},  {4, 1.5f, 0, reese, .86f},  {7, .72f, 0, mouth, .85f},
                  {9, 2.52f, 0, reese, .98f}, {12, .65f, 5, mouth, .78f}, {13, .65f, 3, mouth, .80f}};
constexpr Hit e[]{{1, 1.6f, 0, mouth, .98f}, {4, .75f, 0, mouth, .85f}, {5, .72f, 12, mouth, .77f},
                  {7, .68f, 0, reese, .89f}, {9, 1.5f, 0, reese, .92f}, {12, 3.50f, 0, mouth, .99f}};
constexpr Hit f[]{{1, 1.64f, 0, reese, .91f}, {4, 1.5f, 0, mouth, .94f},  {7, .73f, 3, mouth, .78f},
                  {9, 1.55f, 0, reese, .94f}, {12, .73f, 7, mouth, .81f}, {14, .65f, 3, reese, .85f},
                  {15, .66f, 0, reese, .75f}};
constexpr Hit g[]{{1, 1.51f, 0, reese, .99f},
                  {4, 2.50f, 0, reese, .93f},
                  {9, 1.57f, 0, mouth, .96f},
                  {12, .72f, 12, mouth, .78f},
                  {13, 2.58f, 7, reese, .97f}};
constexpr Hit h[]{{1, 1.50f, 0, mouth, .97f},
                  {4, 1.63f, 0, mouth, .90f},
                  {7, .65f, 7, reese, .82f},
                  {9, 1.54f, 0, reese, .96f},
                  {12, 1.6f, 0, mouth, .95f}};
struct Figure
{
    const Hit *data;
    size_t count;
};
template <size_t n> constexpr Figure figure(const Hit (&hits)[n]) { return {hits, n}; }
constexpr Figure shape[]{figure(a), figure(b), figure(c), figure(d),
                         figure(e), figure(f), figure(g), figure(h)};
const char *sectionTitle(int bar)
{
    if (bar < 8)
        return "Transmission";
    if (bar < 16)
        return "Charge";
    if (bar < 32)
        return "Pressure";
    if (bar < 40)
        return "Afterimage";
    if (bar < 48)
        return "Ignition";
    if (bar < 64)
        return "Overdrive";
    return "Undertow";
}
void note(Clip &c, int pitch, double beat, double length, float vel)
{
    c.notes.push_back({pitch, beat, length, vel});
}
void bend(Clip &clip, double beat, int value)
{
    clip.controls.push_back({MidiControlType::pitchBend, 1, 0, value, beat});
}
// These are the two drop kick phrases. Leave the first pressure cycle of each kick to the drum.
void subAgainstKick(Clip &clip, int bar, double barStart, int pitch, double on, double length, float velocity)
{
    const bool second = bar >= 48;
    const int beatPattern = bar % 4;
    const std::array<double, 3> kicks{0.,
                                      beatPattern == 0   ? (second ? .75 : 1.5)
                                      : beatPattern == 2 ? 1.25
                                                         : 1.5,
                                      beatPattern == 0   ? (second ? 2.75 : 3.25)
                                      : beatPattern == 1 ? 3.
                                      : beatPattern == 2 ? (second ? 2.75 : 3.5)
                                                         : 5.};
    double start = on;
    const double end = on + length;
    for (double k : kicks)
    {
        const double release = barStart + k - .0625, returnAt = barStart + k + .18;
        if (end <= release || start >= returnAt)
            continue;
        if (release - start >= .125)
            note(clip, pitch, start, release - start, velocity);
        start = returnAt;
    }
    if (end - start >= .125)
        note(clip, pitch, start, end - start, velocity);
}
void dropBar(std::array<Clip, 3> &p, int bar, double at, std::vector<Point> &vowel)
{
    const bool second = bar >= 48;
    const int local = (bar - (second ? 48 : 16)) % 16;
    constexpr int firstRoots[]{29, 29, 29, 27, 29, 29, 25, 27, 29, 29, 32, 27, 29, 25, 27, 24};
    constexpr int secondRoots[]{29, 29, 27, 29, 25, 25, 27, 29, 29, 32, 29, 27, 25, 27, 29, 29};
    const int root = (second ? secondRoots : firstRoots)[local];
    constexpr int firstPhrase[]{0, 1, 0, 3, 0, 2, 1, 3, 2, 0, 1, 3, 2, 1, 3, 3};
    constexpr int secondPhrase[]{4, 5, 4, 7, 6, 5, 6, 7, 4, 6, 5, 7, 6, 4, 5, 7};
    const auto phrase = shape[(second ? secondPhrase : firstPhrase)[local]];
    for (size_t i = 0; i < phrase.count; ++i)
    {
        const auto &hit = phrase.data[i];
        if ((local == 7 || local == 15) && hit.step >= (local == 15 ? 11 : 13))
            continue;
        const double on = at + hit.step * .25, length = hit.duration * .25;
        int subNote = root;
        if ((hit.step >= 12 && i + 1 == phrase.count) || (second && hit.step == 7))
            subNote += hit.semitones == 12 ? 0 : hit.semitones;
        // Sparse shorter sub notes leave genuine release space for kick doubles and the half-time snare.
        if (length > .2 || i % 2 == 0)
            subAgainstKick(p[sub], bar, at, jlimit(24, 39, subNote), on, length * .96,
                           .89f + .09f * (hit.velocity - .75f) / .25f);
        const int pitch = root + 12 + hit.semitones;
        note(p[hit.timbre], pitch, on, length, hit.velocity);
        if (hit.timbre == mouth)
        {
            const double absolute = p[mouth].beat + on;
            const float opened =
                second ? 1310.f + 55.f * float(hit.step % 5) : 870.f + 70.f * float(hit.step % 5);
            if (length > .30 && (i + local) % 3 == 0)
            {
                vowel.push_back({absolute, opened, Interpolation::linear});
                vowel.push_back({absolute + length * .79, 330.f, Interpolation::linear});
            }
            else
            {
                vowel.push_back({absolute, second ? 320.f : 250.f, Interpolation::linear});
                vowel.push_back({absolute + length * .63, opened, Interpolation::linear});
            }
        }
        if (hit.timbre == reese && length > .47 && (local % 4 == 2 || local % 4 == 3))
        {
            bend(p[reese], on, 8192);
            bend(p[reese], on + length * .68, 7990);
            bend(p[reese], on + length * .82, 6550);
            bend(p[reese], on + length * .96, 4400);
            bend(p[reese], on + length + .012, 8192);
        }
    }
}
void quietBar(std::array<Clip, 3> &p, int bar, double at)
{
    const int local = bar % 8;
    constexpr int harmony[]{29, 29, 25, 25, 32, 32, 27, 27};
    int root = harmony[local];
    const bool breakdown = bar >= 32 && bar < 40;
    if (bar < 4 || bar >= 70 || bar == 15 || bar == 47)
        return;
    if (bar == 14 || bar == 46)
    {
        for (int i = 0; i < 3; ++i)
            note(p[sub], 29, at + .25 + i * .95, .40 - i * .07, .69f + i * .065f);
        note(p[reese], 41, at + .25, .74, .72f);
        note(p[mouth], 53, at + 1.75, .37, .79f);
        return;
    }
    if (breakdown || bar < 8 || bar >= 64)
    {
        if (bar == 32 || bar == 33 || bar == 69)
            return;
        if (local % 2 == 0 || bar == 67)
            note(p[sub], root, at + .5, breakdown ? 2.40 : 1.48, breakdown ? .65f : .76f);
        if ((local % 2) == 1)
            note(p[reese], root + 12, at + .75, bar >= 64 ? 1.42 : 2.27, breakdown ? .57f : .66f);
        return;
    }
    note(p[sub], root, at + .25, 1.16, .82f);
    note(p[sub], root, at + 2.35, .86, .74f);
    note(p[reese], root + 12, at + .50, local < 3 ? 1.18 : .82, .71f);
    if (local > 2)
        note(p[mouth], root + 12, at + 2.65, .46, .64f + .025f * local);
}
} // namespace

void addDubstepBass(Session &session)
{
    int first = int(session.tracks.size());
    std::array<Track, 3> track{
        bass("Pressure sub", first, 0xff51d6b2, 1.0f,
             {{"oscAShape", 3},  {"oscALevel", 100}, {"oscAUnison", 1},  {"oscADetune", 0},
              {"oscAWidth", 0},  {"oscBShape", 3},   {"oscBTune", 12},   {"oscBLevel", 16},
              {"oscBUnison", 1}, {"oscBDetune", 0},  {"oscBWidth", 0},   {"layerAFilterBypass", 1},
              {"ampAttack", 4},  {"ampDecay", 140},  {"ampSustain", 97}, {"ampRelease", 26},
              {"lfoPitch", 0},   {"lfoFilter", 0},   {"delayMix", 0},    {"output", 0},
              {"voiceMode", 1}}),
        bass("Vowel motor", first + 1, 0xfff79862, 1.45f,
             {{"oscAShape", 0},
              {"oscALevel", 99},
              {"oscAUnison", 1},
              {"oscAWidth", 0},
              {"oscBShape", 1},
              {"oscBTune", 12},
              {"oscBLevel", 75},
              {"oscBUnison", 1},
              {"oscBWidth", 0},
              {"filterMode", 1},
              {"cutoff", 370},
              {"resonance", 64},
              {"envAmount", 12},
              {"filterAttack", 18},
              {"filterDecay", 178},
              {"filterSustain", 19},
              {"ampAttack", 3},
              {"ampDecay", 180},
              {"ampSustain", 86},
              {"ampRelease", 34},
              {"layerBLevel", 62},
              {"oscCShape", 0},
              {"oscCTune", 12},
              {"oscCLevel", 95},
              {"oscCUnison", 1},
              {"oscCWidth", 0},
              {"oscDShape", 1},
              {"oscDTune", 19},
              {"oscDLevel", 49},
              {"oscDUnison", 1},
              {"oscDWidth", 0},
              {"layerBFilterMode", 1},
              {"layerBCutoff", 1770},
              {"layerBResonance", 72},
              {"layerBEnvAmount", -11},
              {"layerBFilterAttack", 32},
              {"layerBFilterDecay", 203},
              {"layerBFilterSustain", 36},
              {"layerBAmpAttack", 4},
              {"layerBAmpRelease", 29},
              {"layerBAmpSustain", 81},
              {"lfoPitch", 0},
              {"lfoFilter", 1.4f},
              {"lfoSync", 5},
              {"delayMix", 0},
              {"output", -1},
              {"voiceMode", 1}}),
        bass("Wire reese", first + 2, 0xffaa9de9, .95f,
             {{"oscAShape", 0},     {"oscALevel", 90},     {"oscAUnison", 3}, {"oscADetune", 13},
              {"oscAWidth", 43},    {"oscBShape", 0},      {"oscBTune", 0},   {"oscBLevel", 81},
              {"oscBUnison", 2},    {"oscBDetune", 28},    {"oscBWidth", 58}, {"filterMode", 0},
              {"cutoff", 1250},     {"resonance", 29},     {"envAmount", 9},  {"filterAttack", 35},
              {"filterDecay", 284}, {"filterSustain", 41}, {"ampAttack", 9},  {"ampSustain", 85},
              {"ampRelease", 62},   {"lfoPitch", 0},       {"lfoFilter", 6},  {"lfoSync", 7},
              {"delayMix", 0},      {"output", -2.4f},     {"voiceMode", 1}})};
    track[reese].inserts.push_back(patch("eq", {{"bass", -14},
                                                {"bassHz", 130},
                                                {"mid", 1.8f},
                                                {"midHz", 420},
                                                {"q", 1.2f},
                                                {"air", -1.8f},
                                                {"airHz", 6100}}));
    std::vector<Point> vowel{{0, 270}};
    for (int from = 0; from < 72; from += 4)
    {
        std::array<Clip, 3> phrase;
        for (int part = 0; part < 3; ++part)
        {
            phrase[size_t(part)].beat = 4. * from;
            phrase[size_t(part)].length = 16;
            phrase[size_t(part)].name = String(sectionTitle(from)) + " " + String(from % 8 ? "B" : "A");
        }
        for (int bar = from; bar < from + 4; ++bar)
        {
            if ((bar >= 16 && bar < 32) || (bar >= 48 && bar < 64))
                dropBar(phrase, bar, 4. * (bar - from), vowel);
            else
                quietBar(phrase, bar, 4. * (bar - from));
        }
        for (int part = 0; part < 3; ++part)
            if (!phrase[size_t(part)].notes.empty())
                track[size_t(part)].clips.push_back(std::move(phrase[size_t(part)]));
    }
    auto device = createBuiltin("vector");
    automate(track[mouth], *device, "cutoff", vowel);
    std::vector<Point> reeseFilter{{0, 330},    {28, 560},   {32, 610},      {58, 1730},  {64, 1230},
                                   {92, 2160},  {96, 780},   {119.75, 1840}, {128, 300},  {153, 590},
                                   {160, 770},  {183, 2330}, {191, 980},     {192, 2980}, {207, 1430},
                                   {208, 2380}, {220, 1240}, {224, 3100},    {245, 2020}, {253, 1410},
                                   {256, 870},  {273, 340},  {287, 210}};
    automate(track[reese], *device, "cutoff", reeseFilter);
    for (auto &part : track)
        session.tracks.push_back(std::move(part));
}
} // namespace studio
