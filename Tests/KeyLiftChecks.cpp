#include "../Plugins/VectorSynth.h"
#include <cmath>
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void check(bool v, const char *reason)
{
    if (!v)
        throw std::runtime_error(reason);
}
void set(VectorSynth &p, const char *id, float v)
{
    auto *param = p.state.getParameter(id);
    check(param != nullptr, id);
    param->setValueNotifyingHost(param->convertTo0to1(v));
}
enum class ModeChange { none, toPoly, toLegato };
constexpr int modeSwitchFrame = 8192;

std::vector<float> perform(float depth, int velocity, bool sustain, bool filtered = false, int sost = 0,
                           ModeChange change = ModeChange::none, bool keepMode = false)
{
    constexpr int rate = 48000, block = 64;
    VectorSynth p;
    p.setCurrentProgram(0);
    for (auto kv :
         std::initializer_list<std::pair<const char *, float>>{{"ampAttack", 1},
                                                               {"ampSustain", 100},
                                                               {"ampRelease", 1000},
                                                               {"layerBLevel", 0},
                                                               {"oscAUnison", 1},
                                                               {"oscADetune", 0},
                                                               {"oscBLevel", 0},
                                                               {"delayMix", 0},
                                                               {"lfoPitch", 0},
                                                               {"lfoFilter", 0},
                                                               {"envAmount", 48},
                                                               {"cutoff", 320},
                                                               {"filterSustain", 100},
                                                               {"filterRelease", 600},
                                                               {"layerAFilterBypass", filtered ? 0.f : 1.f},
                                                               {"liftAmp", filtered ? 0.f : depth},
                                                               {"liftFilter", filtered ? depth : 0.f}})
        set(p, kv.first, kv.second);
    if (change != ModeChange::none)
    {
        set(p, "voiceMode", change == ModeChange::toPoly ? 2.f : 0.f);
        set(p, "ampRelease", 180.f);
    }
    p.setRateAndBufferSizeDetails(rate, block);
    p.prepareToPlay(rate, block);
    AudioBuffer<float> audio(2, block);
    std::vector<float> print(change == ModeChange::none ? 36000 : 71040);
    for (int pos = 0; pos < int(print.size()); pos += block)
    {
        auto n = std::min(block, int(print.size()) - pos);
        if (!keepMode && change != ModeChange::none && pos == modeSwitchFrame)
            set(p, "voiceMode", change == ModeChange::toPoly ? 0.f : 2.f);
        MidiBuffer midi;
        auto add = [&](int at, MidiMessage m)
        {
            if (at >= pos && at < pos + n)
                midi.addEvent(m, at - pos);
        };
        if (sost == 3 || sost == 4)
        {
            add(0, MidiMessage::controllerEvent(1, 101, 0));
            add(0, MidiMessage::controllerEvent(1, 100, 6));
            add(0, MidiMessage::controllerEvent(1, 6, 2));
        }
        const int noteChannel = sost == 4 ? 5 : 3;
        if (sost == 2)
            add(0, MidiMessage::controllerEvent(3, 66, 127));
        add(0, MidiMessage::noteOn(noteChannel, 69, uint8(105)));
        if (sost == 1 || sost == 3 || sost == 4)
            add(4000, MidiMessage::controllerEvent(sost == 1 ? 3 : 1, 66, 127));
        if (sost)
            add(12000, MidiMessage::controllerEvent(sost >= 3 ? 1 : 3, 66, 0));
        if (sustain)
            add(5000, MidiMessage::controllerEvent(3, 64, 127));
        add(sustain || sost != 0 ? 6000 : 12000, MidiMessage::noteOff(noteChannel, 69, uint8(velocity)));
        if (sustain)
            add(12000, MidiMessage::controllerEvent(3, 64, 0));
        AudioBuffer<float> part(audio.getArrayOfWritePointers(), 2, n);
        p.processBlock(part, midi);
        std::copy_n(part.getReadPointer(0), n, print.begin() + pos);
    }
    check(p.lastKeyLift() == velocity, "Editor did not receive release velocity");
    return print;
}
double slope(const std::vector<float> &x)
{
    auto rms = [&](int start)
    {
        double e = 0;
        for (int i = 0; i < 480; ++i)
            e += double(x[start + i]) * x[start + i];
        return std::sqrt(e / 480.);
    };
    return std::log(rms(13000) / rms(15400));
}
} // namespace
void checkKeyLift()
{
    const auto neutral = perform(0, 0, false), normal = perform(0, 127, false),
               longer = perform(2, 127, false), shorter = perform(-2, 127, false);
    check(neutral == normal, "Neutral key lift changed legacy note-off audio");
    check(std::equal(neutral.begin(), neutral.begin() + 12000, longer.begin()),
          "Lift leaked into a held note");
    check(std::abs(slope(normal) / slope(longer) - 4.) < .06 &&
              std::abs(slope(shorter) / slope(normal) - 4.) < .06,
          "Release-time scaling disagrees with two octaves");
    check(longer == perform(2, 127, true), "Sustain lost the original finger release velocity");
    check(longer == perform(2, 127, false, false, 1),
          "Sostenuto did not retain the captured voice and its release velocity");
    check(longer == perform(2, 127, false, false, 3),
          "MPE manager sostenuto did not retain its member voice");
    const auto early = perform(2, 127, false, false, 5);
    check(early == perform(2, 127, false, false, 2), "Sostenuto captured a later attack");
    check(early == perform(2, 127, false, false, 4), "MPE manager sostenuto changed an independent channel");
    const auto revoiced = perform(2, 127, false, false, 1, ModeChange::toPoly);
    const auto uninterrupted = perform(2, 127, false, false, 1, ModeChange::toPoly, true);
    check(revoiced[modeSwitchFrame] == uninterrupted[modeSwitchFrame],
          "A mode change interrupted the sounding saw waveform");
    check(revoiced == perform(2, 127, true, false, 0, ModeChange::toPoly) &&
              revoiced == perform(2, 127, false, false, 3, ModeChange::toPoly) &&
              std::abs(revoiced.back()) < .00001f,
          "Revoicing in Poly lost local or MPE sostenuto ownership or the original release velocity");
    for (const auto mode : {ModeChange::toPoly, ModeChange::toLegato})
    {
        const auto gentle = perform(2, 0, false, false, 1, mode);
        const auto lifted = perform(2, 127, false, false, 1, mode);
        check(std::abs(slope(gentle) / slope(lifted) - 4.) < .06 && std::abs(lifted.back()) < .00001f,
              "Revoicing lost the original Key Lift time or left a sostenuto note sounding");
    }
    check(neutral == perform(2, 0, false), "Zero key-release velocity altered the base patch");
    const auto dark = perform(0, 127, false, true), bright = perform(2, 127, false, true);
    double diff = 0;
    for (size_t i = 12800; i < dark.size(); ++i)
        diff = std::max(diff, std::abs(double(dark[i]) - bright[i]));
    check(diff > .004, "Filter release scaling did not affect the sounding tail");
    VectorSynth a;
    a.setCurrentProgram(26);
    MemoryBlock state;
    a.getStateInformation(state);
    VectorSynth b;
    b.setStateInformation(state.getData(), int(state.getSize()));
    check(b.getProgramName(b.getCurrentProgram()) == "Touch / Felt release" &&
              b.state.getRawParameterValue("liftAmp")->load() < 0,
          "Lift preset did not recall");
}
} // namespace studio
