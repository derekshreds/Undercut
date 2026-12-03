#include "../Plugins/Echo.h"

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace studio
{
namespace
{
using namespace juce;
using Stereo = std::array<std::vector<float>, 2>;
constexpr int sampleRate = 48000;

void verifyEcho(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void adjust(AudioProcessor& processor, const char* id, float value)
{
    for (auto* parameter : processor.getParameters())
        if (auto* p = dynamic_cast<RangedAudioParameter*>(parameter); p && p->getParameterID() == id)
        {
            p->setValueNotifyingHost(p->convertTo0to1(value));
            return;
        }
    throw std::runtime_error("Echo parameter is missing");
}

class TempoHead final : public AudioPlayHead
{
  public:
    explicit TempoHead(double bpm) { setBpm(bpm); }
    void setBpm(double bpm) { position.setBpm(bpm); }
    Optional<PositionInfo> getPosition() const override { return position; }
  private:
    PositionInfo position;
};

Stereo signal(int samples)
{
    return {std::vector<float>(size_t(samples)), std::vector<float>(size_t(samples))};
}

void processEcho(AudioProcessor& echo, Stereo& audio, int start, int end, int block)
{
    MidiBuffer none;
    for (int at = start; at < end;)
    {
        const int frames = std::min(end - at, block);
        float* channels[]{audio[0].data() + at, audio[1].data() + at};
        AudioBuffer<float> view(channels, 2, frames);
        echo.processBlock(view, none);
        at += frames;
    }
}

float peak(const std::vector<float>& audio, int first, int end)
{
    float largest = 0.f;
    for (int i = first; i < end; ++i) largest = std::max(largest, std::abs(audio[size_t(i)]));
    return largest;
}

Stereo tempoBounce(double bpm, int hop)
{
    auto echo = devices::makeEcho();
    TempoHead clock(bpm);
    echo->setPlayHead(&clock);
    adjust(*echo, "mix", 100);
    adjust(*echo, "ducking", 0);
    adjust(*echo, "feedback", 63);
    echo->prepareToPlay(sampleRate, hop);
    auto audio = signal(80000);
    audio[0][0] = audio[1][0] = .5f;
    processEcho(*echo, audio, 0, int(audio[0].size()), hop);
    echo->setPlayHead(nullptr);
    return audio;
}

double toneEnergy(double frequency)
{
    auto echo = devices::makeEcho();
    adjust(*echo, "sync", 0);
    adjust(*echo, "timeMs", 100);
    adjust(*echo, "pingPong", 0);
    adjust(*echo, "mix", 100);
    adjust(*echo, "feedback", 0);
    adjust(*echo, "lowCut", 90);
    adjust(*echo, "highCut", 1500);
    adjust(*echo, "ducking", 0);
    echo->prepareToPlay(sampleRate, 183);
    auto audio = signal(9800);
    for (int i = 0; i < 4200; ++i)
        audio[0][size_t(i)] = audio[1][size_t(i)] = float(.3 * std::sin(i * frequency * MathConstants<double>::twoPi / sampleRate));
    processEcho(*echo, audio, 0, int(audio[0].size()), 183);
    double energy = 0.;
    for (int i = 5500; i < 8700; ++i) energy += double(audio[0][size_t(i)]) * audio[0][size_t(i)];
    return energy;
}

float duckedBump(float depth)
{
    auto echo = devices::makeEcho();
    adjust(*echo, "sync", 0);
    adjust(*echo, "timeMs", 250);
    adjust(*echo, "mix", 100);
    adjust(*echo, "ducking", depth);
    adjust(*echo, "feedback", 0);
    echo->prepareToPlay(sampleRate, 257);
    auto audio = signal(14800);
    audio[0][0] = audio[1][0] = .5f;
    std::fill(audio[1].begin() + 10400, audio[1].end(), .8f);
    processEcho(*echo, audio, 0, int(audio[0].size()), 257);
    return peak(audio[0], 12000, 12048);
}

void selectDual(AudioProcessor& echo, float cross = 100.f, float width = 100.f)
{
    adjust(echo, "dualClock", 1);
    adjust(echo, "leftDivision", 4);
    adjust(echo, "rightDivision", 5);
    adjust(echo, "crossfeed", cross);
    adjust(echo, "feedback", 64);
    adjust(echo, "mix", 100);
    adjust(echo, "width", width);
    adjust(echo, "ducking", 0);
    adjust(echo, "sync", 0);
    adjust(echo, "timeMs", 46);
}

Stereo dualImpulse(double bpm, int block, float cross, bool both = false)
{
    auto echo = devices::makeEcho();
    TempoHead tempo(bpm);
    echo->setPlayHead(&tempo);
    selectDual(*echo, cross);
    echo->prepareToPlay(sampleRate, block);
    auto audio = signal(76000);
    audio[0][0] = .5f;
    if (both) audio[1][0] = .5f;
    processEcho(*echo, audio, 0, int(audio[0].size()), block);
    return audio;
}

void checkDualEcho()
{
    const auto alternate = dualImpulse(120., 127, 100.f);
    verifyEcho(alternate == dualImpulse(120., 233, 100.f), "Dual clock depends on host block sizes");
    verifyEcho(peak(alternate[0], 0, 12000) == 0.f && peak(alternate[0], 12000, 12048) > .15f &&
                   peak(alternate[1], 0, 30000) == 0.f && peak(alternate[1], 30000, 30048) > .07f &&
                   peak(alternate[0], 42000, 42048) > .025f,
               "Full crossfeed did not exchange repeats on the two clocks");
    const auto independent = dualImpulse(90., 189, 0.f, true);
    verifyEcho(peak(independent[0], 0, 16000) == 0.f && peak(independent[0], 16000, 16048) > .15f &&
                   peak(independent[1], 0, 24000) == 0.f && peak(independent[1], 24000, 24048) > .15f &&
                   peak(independent[0], 32000, 32048) > .07f && peak(independent[1], 48000, 48048) > .07f,
               "Independent repeats did not follow both divisions at a different host tempo");

    const auto unlinked = dualImpulse(120., 198, 0.f);
    const auto blend = dualImpulse(120., 198, 50.f);
    verifyEcho(peak(unlinked[1], 0, int(unlinked[1].size())) == 0.f &&
                   peak(blend[0], 24000, 24048) > .03f && peak(blend[1], 30000, 30048) > .03f,
               "Intermediate crossfeed did not retain and exchange part of the repeat");

    auto monoEcho = devices::makeEcho();
    auto monoLayout = monoEcho->getBusesLayout();
    monoLayout.inputBuses.set(0, AudioChannelSet::mono());
    monoLayout.outputBuses.set(0, AudioChannelSet::mono());
    verifyEcho(monoEcho->setBusesLayout(monoLayout), "Dual Echo mono layout refused");
    selectDual(*monoEcho, 100.f);
    monoEcho->prepareToPlay(sampleRate, 76000);
    AudioBuffer<float> mono(1, 76000);
    mono.clear();
    mono.setSample(0, 0, .5f);
    MidiBuffer midi;
    monoEcho->processBlock(mono, midi);
    const auto stereo = dualImpulse(120., 153, 100.f, true);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        verifyEcho(std::abs(mono.getSample(0,i) - .5f*(stereo[0][size_t(i)] + stereo[1][size_t(i)])) < 1.e-6f,
                   "Dual mono insert did not fold the two stereo clocks");

    auto original = devices::makeEcho();
    selectDual(*original, 74.f, 87.f);
    MemoryBlock state;
    original->getStateInformation(state);
    auto restored = devices::makeEcho();
    original->prepareToPlay(sampleRate, 128);
    restored->prepareToPlay(sampleRate, 53);
    restored->setStateInformation(state.getData(), int(state.getSize()));
    auto reference = signal(94000);
    for (int i = 0; i < int(reference[0].size()); ++i)
    {
        reference[0][size_t(i)] = float(.047 * std::sin(i * .021));
        reference[1][size_t(i)] = float(.049 * std::cos(i * .028));
    }
    auto actual = reference;
    processEcho(*original, reference, 0, int(reference[0].size()), 128);
    processEcho(*restored, actual, 0, int(actual[0].size()), 53);
    verifyEcho(reference == actual, "Dual state changed with recall after prepare");

    auto unit = devices::makeEcho();
    TempoHead clock(120.);
    unit->setPlayHead(&clock);
    selectDual(*unit, 76.f);
    adjust(*unit, "feedback", 92.f);
    unit->prepareToPlay(sampleRate, 151);
    auto moving = signal(118000);
    for (int i = 0; i < int(moving[0].size()); ++i)
        moving[0][size_t(i)] = moving[1][size_t(i)] = float(.06 * std::sin(i*.031));
    processEcho(*unit, moving, 0, 46000, 151);
    adjust(*unit, "rightDivision", 4);
    processEcho(*unit, moving, 46000, 64000, 113);
    clock.setBpm(107.);
    processEcho(*unit, moving, 64000, 82000, 193);
    adjust(*unit, "dualClock", 0);
    processEcho(*unit, moving, 82000, int(moving[0].size()), 127);
    for (const auto& channel : moving)
    {
        for (int i = 1; i < int(channel.size()); ++i)
            verifyEcho(std::isfinite(channel[size_t(i)]) && std::abs(channel[size_t(i)]-channel[size_t(i-1)]) < .027f,
                       "A Dual division, tempo, or mode change caused a discontinuity");
        verifyEcho(peak(channel, 0, int(channel.size())) < 1.f, "Dual feedback became unstable");
    }
}

Stereo swingImpulse(double bpm, float ratio, int block, bool sync = true, bool ping = true, bool dual = false)
{
    auto echo = devices::makeEcho();
    TempoHead clock(bpm);
    echo->setPlayHead(&clock);
    adjust(*echo, "sync", sync ? 1.f : 0.f);
    adjust(*echo, "division", 4.f);
    adjust(*echo, "pingPong", ping ? 1.f : 0.f);
    adjust(*echo, "dualClock", dual ? 1.f : 0.f);
    adjust(*echo, "swing", ratio);
    adjust(*echo, "mix", 100.f);
    adjust(*echo, "feedback", 65.f);
    adjust(*echo, "ducking", 0.f);
    echo->prepareToPlay(sampleRate, block);
    auto audio = signal(83000);
    audio[0][0] = audio[1][0] = .50f;
    processEcho(*echo, audio, 0, int(audio[0].size()), block);
    return audio;
}

int repeatOnset(const std::vector<float>& channel, int around, float threshold = .001f)
{
    const auto first = channel.begin()+around-2, last = first+24;
    return int(std::distance(channel.begin(),std::find_if(first,last,
        [threshold](float sample) { return std::abs(sample)>threshold; })));
}

void selectDualMilliseconds(AudioProcessor& echo)
{
    selectDual(echo);
    adjust(echo, "dualFree", 1.f);
    adjust(echo, "leftTimeMs", 113.f);
    adjust(echo, "rightTimeMs", 257.f);
}

Stereo millisecondsImpulse(double bpm, int block, bool dual = true, bool milliseconds = true, bool both = false)
{
    auto echo = devices::makeEcho();
    TempoHead clock(bpm);
    echo->setPlayHead(&clock);
    selectDualMilliseconds(*echo);
    adjust(*echo, "dualClock", dual ? 1.f : 0.f);
    adjust(*echo, "dualFree", milliseconds ? 1.f : 0.f);
    echo->prepareToPlay(sampleRate, block);
    auto audio = signal(52000);
    audio[0][0] = .55f;
    if (both) audio[1][0] = .55f;
    processEcho(*echo, audio, 0, 52000, block);
    echo->setPlayHead(nullptr);
    return audio;
}

void checkDualMilliseconds()
{
    constexpr int left = 5424, right = 12336, second = left + right;
    const auto echo = millisecondsImpulse(91., 151);
    verifyEcho(echo == millisecondsImpulse(137.5, 127), "Dual milliseconds depended on host tempo or block size");
    verifyEcho(repeatOnset(echo[0], left) == left && repeatOnset(echo[1], second) == second &&
                   repeatOnset(echo[0], second + left) == second + left,
               "Dual milliseconds did not exchange repeats at the two authored times");
    verifyEcho(millisecondsImpulse(96., 129, false, true) == millisecondsImpulse(96., 129, false, false),
               "Dual milliseconds affected the free/synced single-clock path");
    const auto synced = millisecondsImpulse(120., 171, true, false);
    verifyEcho(repeatOnset(synced[0], 12000) == 12000 && repeatOnset(synced[1], 30000) == 30000,
               "Saving independent times changed the legacy note divisions while disabled");

    auto mono = devices::makeEcho();
    auto layout = mono->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    verifyEcho(mono->setBusesLayout(layout), "Dual milliseconds did not negotiate mono");
    selectDualMilliseconds(*mono);
    mono->prepareToPlay(sampleRate, 52000);
    AudioBuffer<float> audio(1, 52000);
    audio.clear();
    audio.setSample(0, 0, .55f);
    MidiBuffer midi;
    mono->processBlock(audio, midi);
    const auto two = millisecondsImpulse(160., 119, true, true, true);
    for (int i = 0; i < audio.getNumSamples(); ++i)
        verifyEcho(std::abs(audio.getSample(0, i) - .5f * (two[0][size_t(i)] + two[1][size_t(i)])) < 1.e-6f,
                   "Dual milliseconds was not folded consistently in mono");

    auto source = devices::makeEcho();
    selectDualMilliseconds(*source);
    MemoryBlock state;
    source->getStateInformation(state);
    auto restored = devices::makeEcho();
    restored->prepareToPlay(sampleRate, 143);
    restored->setStateInformation(state.getData(), int(state.getSize()));
    auto recalled = signal(52000);
    recalled[0][0] = .55f;
    processEcho(*restored, recalled, 0, 52000, 143);
    verifyEcho(recalled == echo, "Dual milliseconds did not recall sample for sample after prepare");
    auto saved = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (auto id : {"dualFree", "leftTimeMs", "rightTimeMs"})
        saved.removeChild(saved.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*saved.createXml(), state);
    restored->setStateInformation(state.getData(), int(state.getSize()));
    restored->getStateInformation(state);
    saved = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    verifyEcho(float(saved.getChildWithProperty("id", "dualFree").getProperty("value")) == 0.f &&
                   float(saved.getChildWithProperty("id", "leftTimeMs").getProperty("value")) == 250.f &&
                   float(saved.getChildWithProperty("id", "rightTimeMs").getProperty("value")) == 375.f &&
                   restored->getNumPrograms() == 5, "Archived Echo state did not restore the original clock choices");

    auto moving = signal(113000);
    for (int i = 0; i < int(moving[0].size()); ++i)
    {
        moving[0][size_t(i)] = .045f * std::sin(float(i) * .023f);
        moving[1][size_t(i)] = .044f * std::cos(float(i) * .029f);
    }
    adjust(*restored, "feedback", 92.f);
    restored->prepareToPlay(sampleRate, 139);
    processEcho(*restored, moving, 0, 39000, 139);
    adjust(*restored, "leftTimeMs", 113.f);
    adjust(*restored, "rightTimeMs", 257.f);
    adjust(*restored, "dualFree", 1.f);
    processEcho(*restored, moving, 39000, 64200, 121);
    adjust(*restored, "hold", 1.f);
    adjust(*restored, "rightTimeMs", 1.f);
    adjust(*restored, "leftTimeMs", 8000.f);
    processEcho(*restored, moving, 64200, 93400, 127);
    adjust(*restored, "dualFree", 0.f);
    adjust(*restored, "hold", 0.f);
    processEcho(*restored, moving, 93400, 113000, 181);
    for (const auto& channel : moving)
    {
        for (int i = 1; i < int(channel.size()); ++i)
            verifyEcho(std::isfinite(channel[size_t(i)]) && std::abs(channel[size_t(i)] - channel[size_t(i - 1)]) < .04f,
                       "Changing Dual clock mode or millisecond time made a step in an existing tail");
        verifyEcho(peak(channel, 0, int(channel.size())) < .75f, "Independent retiming became unstable during Hold");
    }
}

Stereo firstSideImpulse(double bpm, int block, bool right, bool timed = true, bool ping = true, bool dualClock = false,
                        bool swapInput = false)
{
    auto echo = devices::makeEcho();
    TempoHead clock(bpm);
    echo->setPlayHead(&clock);
    adjust(*echo, "sync", timed ? 1.f : 0.f);
    adjust(*echo, "timeMs", 100.f);
    adjust(*echo, "division", 4.f);
    adjust(*echo, "rightDivision", 5.f);
    adjust(*echo, "pingPong", ping ? 1.f : 0.f);
    adjust(*echo, "dualClock", dualClock ? 1.f : 0.f);
    adjust(*echo, "swing", 66.7f);
    adjust(*echo, "firstSide", right ? 1.f : 0.f);
    adjust(*echo, "mix", 100.f);
    adjust(*echo, "feedback", 67.f);
    adjust(*echo, "ducking", 0.f);
    echo->prepareToPlay(sampleRate, block);
    auto audio = signal(88000);
    audio[0][0] = .61f;
    audio[1][0] = .23f;
    audio[0][1103] = .41f;
    audio[1][1855] = -.24f;
    if (swapInput) std::swap(audio[0], audio[1]);
    processEcho(*echo, audio, 0, int(audio[0].size()), block);
    echo->setPlayHead(nullptr);
    return audio;
}

void checkFirstSide()
{
    const auto right = firstSideImpulse(120., 191, true);
    verifyEcho(right == firstSideImpulse(120., 127, true), "First side changed with host block size");
    verifyEcho(peak(right[1], 0, 7992) == 0.f && peak(right[0], 0, 23999) == 0.f &&
                   repeatOnset(right[1], 7992) == 7992 && repeatOnset(right[0], 24000) == 24000 &&
                   repeatOnset(right[1], 31992) == 31992 && repeatOnset(right[0], 48000) == 48000,
               "Right-first swing did not play the short interval before the long interval");
    for (double bpm : {120., 127.})
    {
        auto mirrored = firstSideImpulse(bpm, 207, false, true, true, false, true);
        std::swap(mirrored[0], mirrored[1]);
        verifyEcho(mirrored == firstSideImpulse(bpm, 103, true),
                   "First side did not mirror the swung output with asymmetric stereo input");
    }
    const auto free = firstSideImpulse(94., 131, true, false);
    verifyEcho(repeatOnset(free[1], 4800) == 4800 && repeatOnset(free[0], 9600) == 9600,
               "First side had no effect in unsynced ping-pong");
    verifyEcho(firstSideImpulse(120., 191, true, true, false) == firstSideImpulse(120., 191, false, true, false) &&
                   firstSideImpulse(120., 191, true, true, true, true) == firstSideImpulse(120., 191, false, true, true, true),
               "Changing first side affected independent stereo or the dual clocks");

    auto mono = devices::makeEcho();
    auto layout = mono->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    verifyEcho(mono->setBusesLayout(layout), "Could not negotiate mono for the first side test");
    adjust(*mono, "mix", 100.f);
    auto renderMono = [&](bool reversed)
    {
        adjust(*mono, "firstSide", reversed ? 1.f : 0.f);
        mono->prepareToPlay(sampleRate, 28800);
        AudioBuffer<float> audio(1, 28800);
        audio.clear();
        audio.setSample(0, 0, .5f);
        MidiBuffer midi;
        mono->processBlock(audio, midi);
        return std::vector<float>(audio.getReadPointer(0), audio.getReadPointer(0) + audio.getNumSamples());
    };
    verifyEcho(renderMono(true) == renderMono(false), "The first side parameter affected mono");

    auto echo = devices::makeEcho();
    adjust(*echo, "firstSide", 1.f);
    adjust(*echo, "swing", 66.7f);
    MemoryBlock state;
    echo->getStateInformation(state);
    auto recalled = devices::makeEcho();
    recalled->prepareToPlay(sampleRate, 193);
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    MemoryBlock recalledBytes;
    recalled->getStateInformation(recalledBytes);
    auto saved = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(recalledBytes.getData(), int(recalledBytes.getSize())));
    verifyEcho(float(saved.getChildWithProperty("id", "firstSide").getProperty("value")) == 1.f,
               "Right first did not recall after prepare");
    saved.removeChild(saved.getChildWithProperty("id", "firstSide"), nullptr);
    AudioProcessor::copyXmlToBinary(*saved.createXml(), state);
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    recalled->getStateInformation(recalledBytes);
    saved = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(recalledBytes.getData(), int(recalledBytes.getSize())));
    verifyEcho(float(saved.getChildWithProperty("id", "firstSide").getProperty("value")) == 0.f &&
                   recalled->getNumPrograms() == 5, "An archived Echo state did not restore left-first timing");

    auto changed = signal(118000);
    for (int i = 0; i < int(changed[0].size()); ++i)
    {
        changed[0][size_t(i)] = .042f * std::sin(float(i) * .031f);
        changed[1][size_t(i)] = .038f * std::cos(float(i) * .022f);
    }
    recalled->setCurrentProgram(4);
    adjust(*recalled, "feedback", 92.f);
    adjust(*recalled, "division", 4.f);
    adjust(*recalled, "swing", 66.7f);
    TempoHead clock(120.);
    recalled->setPlayHead(&clock);
    recalled->prepareToPlay(sampleRate, 153);
    processEcho(*recalled, changed, 0, 34560, 153);
    adjust(*recalled, "firstSide", 1.f);
    processEcho(*recalled, changed, 34560, 68640, 127);
    adjust(*recalled, "hold", 1.f);
    processEcho(*recalled, changed, 68640, 93000, 161);
    adjust(*recalled, "firstSide", 0.f);
    processEcho(*recalled, changed, 93000, 118000, 149);
    for (const auto& channel : changed)
    {
        for (int i = 1; i < int(channel.size()); ++i)
            verifyEcho(std::isfinite(channel[size_t(i)]) && std::abs(channel[size_t(i)] - channel[size_t(i - 1)]) < .038f,
                       "First side automation caused a discontinuity in the sounding tail");
        verifyEcho(peak(channel, 0, int(channel.size())) < .65f, "The sounding tail became unstable after a start-side move");
    }
}

void checkGrooveSwing()
{
    const auto swing = swingImpulse(120.,66.7f,197);
    verifyEcho(swing == swingImpulse(120.,66.7f,131), "Swing changed with callback partition");
    verifyEcho(peak(swing[0],0,7991) == 0.f && peak(swing[1],0,23999) == 0.f &&
                   repeatOnset(swing[0],7992) == 7992 && repeatOnset(swing[1],24000) == 24000 &&
                   repeatOnset(swing[0],31992) == 31992 && repeatOnset(swing[1],48000) == 48000 &&
                   peak(swing[1],47999,48036) > .015f,
               "Swung repeats did not alternate the short/long interval across stereo");
    const auto slower = swingImpulse(90.,75.f,137);
    verifyEcho(repeatOnset(slower[0],8000) == 8000 && repeatOnset(slower[1],32000) == 32000 &&
                   repeatOnset(slower[0],40000) == 40000,
               "The short/long pair lost its musical length at a different tempo");
    verifyEcho(swingImpulse(120.,75.f,177,false) == swingImpulse(120.,50.f,177,false) &&
                   swingImpulse(120.,75.f,177,true,false) == swingImpulse(120.,50.f,177,true,false) &&
                   swingImpulse(120.,75.f,177,true,true,true) == swingImpulse(120.,50.f,177,true,true,true),
               "Swing affected Free, independent stereo or Dual Clock");

    auto unit = devices::makeEcho();
    auto layout = unit->getBusesLayout();
    layout.inputBuses.set(0,AudioChannelSet::mono());
    layout.outputBuses.set(0,AudioChannelSet::mono());
    verifyEcho(unit->setBusesLayout(layout),"Could not negotiate mono Swing fallback");
    MidiBuffer midi;
    const auto mono = [&](float amount)
    {
        adjust(*unit,"swing",amount);
        adjust(*unit,"division",4);
        adjust(*unit,"mix",100);
        unit->prepareToPlay(sampleRate,18000);
        AudioBuffer<float> audio(1,18000);
        audio.clear();
        audio.setSample(0,0,.5f);
        unit->processBlock(audio,midi);
        return std::vector<float>(audio.getReadPointer(0),audio.getReadPointer(0)+audio.getNumSamples());
    };
    verifyEcho(mono(75.f) == mono(50.f),"Swing changed the mono fallback");

    auto before = devices::makeEcho();
    before->setCurrentProgram(3);
    MemoryBlock raw;
    before->getStateInformation(raw);
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(raw.getData(),int(raw.getSize())));
    old.removeChild(old.getChildWithProperty("id","swing"),nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(),raw);
    auto restored = devices::makeEcho();
    adjust(*restored,"swing",73.f);
    restored->setStateInformation(raw.getData(),int(raw.getSize()));
    auto newState = MemoryBlock{};
    restored->getStateInformation(newState);
    auto migrated = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(newState.getData(),int(newState.getSize())));
    verifyEcho(float(migrated.getChildWithProperty("id","swing").getProperty("value")) == 50.f &&
                   restored->getCurrentProgram() == 3 && restored->getNumPrograms() == 5,
               "An older project retained a previously edited Swing value");

    auto moving = signal(126000);
    for (int i = 0; i < int(moving[0].size()); ++i)
        moving[0][size_t(i)] = moving[1][size_t(i)] = float(.073 * std::sin(i*.024));
    restored->setCurrentProgram(4);
    adjust(*restored,"division",4);
    adjust(*restored,"feedback",92);
    TempoHead clock(120.);
    restored->setPlayHead(&clock);
    restored->prepareToPlay(sampleRate,173);
    processEcho(*restored,moving,0,58000,173);
    adjust(*restored,"swing",75);
    processEcho(*restored,moving,58000,81000,181);
    clock.setBpm(87.);
    adjust(*restored,"swing",54);
    processEcho(*restored,moving,81000,int(moving[0].size()),107);
    for (const auto& channel : moving)
    {
        for (size_t i = 1; i < channel.size(); ++i)
            verifyEcho(std::isfinite(channel[i]) && std::abs(channel[i]-channel[i-1]) < .028f,
                       "A swing/tempo change made a step at the feedback limit");
        verifyEcho(peak(channel,0,int(channel.size())) < 1.5f,"Swung feedback became unstable");
    }
}

Stereo heldSwing(int block, bool inject, bool release, bool takeHold = true)
{
    auto echo = devices::makeEcho();
    TempoHead clock(120.);
    echo->setPlayHead(&clock);
    adjust(*echo, "division", 4);
    adjust(*echo, "swing", 75);
    adjust(*echo, "mix", 100);
    adjust(*echo, "feedback", 35);
    adjust(*echo, "ducking", 16);
    echo->prepareToPlay(sampleRate, block);
    auto audio = signal(154000);
    audio[0][0] = audio[1][0] = .5f;
    if (inject)
    {
        for (int i = 24000; i < 69000; ++i)
        {
            audio[0][size_t(i)] = .41f * std::sin(float(i) * .039f);
            audio[1][size_t(i)] = .32f * std::cos(float(i) * .043f);
        }
    }
    processEcho(*echo, audio, 0, 2000, block);
    if (takeHold) adjust(*echo, "hold", 1);
    processEcho(*echo, audio, 2000, 97000, block);
    if (release) adjust(*echo, "hold", 0);
    processEcho(*echo, audio, 97000, int(audio[0].size()), block);
    echo->setPlayHead(nullptr);
    return audio;
}

void checkHold()
{
    const auto held = heldSwing(127, false, false);
    verifyEcho(held == heldSwing(193, false, false) && held == heldSwing(151, true, false),
               "Hold changed with host block size, or admitted fresh input or ducking");
    verifyEcho(repeatOnset(held[0], 6000) == 6000 && repeatOnset(held[1], 24000) == 24000 &&
                   repeatOnset(held[0], 78000) == 78000 && repeatOnset(held[1], 96000) == 96000 &&
                   peak(held[0], 78000, 78048) > .85f * peak(held[0], 6000, 6048),
               "Hold did not sustain the alternating short/long captured tail");
    const auto normal = heldSwing(127, false, false, false);
    verifyEcho(peak(normal[0], 78000, 78048) < .20f * peak(held[0], 78000, 78048),
               "Held and ordinary feedback did not produce distinct decay");
    const auto released = heldSwing(127, false, true);
    verifyEcho(peak(released[0], 126000, 126048) < .25f * peak(held[0], 126000, 126048),
               "Releasing Hold did not resume ordinary decay");

    auto dual = devices::makeEcho();
    TempoHead tempo(120.);
    dual->setPlayHead(&tempo);
    selectDual(*dual);
    adjust(*dual, "feedback", 12);
    dual->prepareToPlay(sampleRate, 153);
    auto twoClocks = signal(101000);
    twoClocks[0][0] = .5f;
    processEcho(*dual, twoClocks, 0, 2000, 153);
    adjust(*dual, "hold", 1);
    processEcho(*dual, twoClocks, 2000, 101000, 153);
    verifyEcho(repeatOnset(twoClocks[0], 72000) == 72000 && repeatOnset(twoClocks[1], 90000) == 90000 &&
                   peak(twoClocks[1], 90000, 90048) > .2f,
               "Hold did not sustain the two clocks during full crossfeed");

    auto mono = devices::makeEcho();
    auto layout = mono->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    verifyEcho(mono->setBusesLayout(layout), "Hold mono layout failed");
    adjust(*mono, "sync", 0);
    adjust(*mono, "mix", 100);
    adjust(*mono, "timeMs", 100);
    adjust(*mono, "ducking", 0);
    mono->prepareToPlay(sampleRate, 129);
    MidiBuffer none;
    AudioBuffer<float> monoAudio(1, 97000);
    monoAudio.clear();
    monoAudio.setSample(0, 0, .4f);
    auto processMono = [&](int start, int end) {
        for (int at = start; at < end; at += 129)
        {
            AudioBuffer<float> block(monoAudio.getArrayOfWritePointers(), 1, at, std::min(end - at, 129));
            mono->processBlock(block, none);
        }
    };
    processMono(0, 1900);
    adjust(*mono, "hold", 1);
    processMono(1900, 97000);
    verifyEcho(monoAudio.getMagnitude(0, 96000, 32) > .80f * monoAudio.getMagnitude(0, 4800, 32),
               "Hold did not sustain mono without ping-pong");

    MemoryBlock saved;
    dual->getStateInformation(saved);
    auto recall = devices::makeEcho();
    recall->setStateInformation(saved.getData(), int(saved.getSize()));
    verifyEcho(std::isinf(recall->getTailLengthSeconds()), "Held tail state did not recall");
    recall->prepareToPlay(sampleRate, 139);
    auto empty = signal(54000);
    empty[0][0] = empty[1][0] = .4f;
    processEcho(*recall, empty, 0, 54000, 139);
    verifyEcho(peak(empty[0], 0, 54000) == 0.f && peak(empty[1], 0, 54000) == 0.f,
               "A project restored with Hold on admitted new input without releasing it");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    old.removeChild(old.getChildWithProperty("id", "hold"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), saved);
    recall->setStateInformation(saved.getData(), int(saved.getSize()));
    verifyEcho(std::isfinite(recall->getTailLengthSeconds()), "Older preset did not reset Hold to Off");
    adjust(*recall, "hold", 1);
    recall->setCurrentProgram(2);
    verifyEcho(std::isfinite(recall->getTailLengthSeconds()) && recall->getNumPrograms() == 5,
               "Selecting an original Program kept Hold active or changed Program count");
}

struct HoldPrint
{
    Stereo audio;
    int left = 0, right = 0;
    double tail = 0.;
};

HoldPrint printHoldDecay(double rate, double bpm, float cross, int choice, int block,
                        bool inject = false, bool automate = false)
{
    auto echo = devices::makeEcho();
    TempoHead clock(bpm);
    echo->setPlayHead(&clock);
    selectDual(*echo, cross);
    adjust(*echo, "holdDecay", float(choice));
    const double beat = rate * 60. / bpm;
    const int left = roundToInt(.5 * beat), right = roundToInt(.75 * beat);
    HoldPrint result{signal(roundToInt(6.5 * beat)), left, right};
    result.audio[0][0] = .5f;
    if (cross == 0.f) result.audio[1][0] = .5f;
    if (inject)
        for (size_t i = size_t(left + 77); i < result.audio[0].size(); ++i)
        {
            result.audio[0][i] = .3f * std::sin(float(i) * .031f);
            result.audio[1][i] = .4f * std::cos(float(i) * .019f);
        }
    echo->setRateAndBufferSizeDetails(rate, block);
    echo->prepareToPlay(rate, block);
    const int capture = jmin(2000, left / 3), change = left + right + 617;
    processEcho(*echo, result.audio, 0, capture, block);
    adjust(*echo, "hold", 1.f);
    processEcho(*echo, result.audio, capture, change, block);
    if (automate) adjust(*echo, "holdDecay", 1.f);
    processEcho(*echo, result.audio, change, int(result.audio[0].size()), block);
    result.tail = echo->getTailLengthSeconds();
    echo->setPlayHead(nullptr);
    return result;
}

double repeatLevel(const HoldPrint& source, size_t channel, int frame)
{
    return double(peak(source.audio[channel], frame, frame + 32));
}

double repeatDrop(const HoldPrint& source, size_t secondChannel, int second, size_t firstChannel, int first)
{
    return 20. * std::log10(repeatLevel(source, secondChannel, second) /
                           repeatLevel(source, firstChannel, first));
}

void checkHoldDecay()
{
    auto effect = devices::makeEcho();
    const auto& parameters = effect->getParameters();
    auto* control = dynamic_cast<AudioParameterChoice*>(parameters[27]);
    verifyEcho(parameters.size() > 27 && control && control->getParameterID() == "holdDecay" &&
               control->getVersionHint() == 12 && control->isAutomatable() &&
               control->choices == StringArray{"Sustain", "1 beat", "2 beats", "4 beats", "8 beats", "16 beats"} &&
               parameters[27]->getDefaultValue() == 0.f && effect->getNumPrograms() == 5,
               "Hold decay host mapping changed");

    for (auto [rate, bpm] : {std::pair{48000., 120.}, {96000., 160.}})
    {
        const auto dual = printHoldDecay(rate, bpm, 0.f, 3, 127);
        const auto leftDrop = repeatDrop(dual, 0, 4 * dual.left, 0, dual.left);
        const auto rightDrop = repeatDrop(dual, 1, 3 * dual.right, 1, dual.right);
        // Three short laps and two long laps are each 1.5 quarter-note beats.
        verifyEcho(std::abs(leftDrop + 22.5) < .08 && std::abs(rightDrop - leftDrop) < .08 &&
                   std::abs(dual.tail - (4.75 * 60. / bpm + .018)) < 1.e-6,
                   "Timed Hold did not decay coherently in musical time or report a finite tail");
        const auto alternating = printHoldDecay(rate, bpm, 100.f, 3, 193);
        const int left = alternating.left, right = alternating.right;
        verifyEcho(repeatOnset(alternating.audio[0], left) == left &&
                   repeatOnset(alternating.audio[1], left + right) == left + right &&
                   repeatOnset(alternating.audio[0], 2 * left + right) == 2 * left + right &&
                   std::abs(repeatDrop(alternating, 1, left + right, 0, left) + 7.5) < .08 &&
                   std::abs(repeatDrop(alternating, 0, 2 * left + right, 1, left + right) + 11.25) < .08,
                   "Crossfeed shifted stereo rhythm or scaled a repeat using the destination clock");
    }

    const auto held = printHoldDecay(48000., 120., 100.f, 3, 193);
    verifyEcho(held.audio == printHoldDecay(48000., 120., 100.f, 3, 257, true).audio,
               "Timed Hold let new input feed the wet loop or changed with block size");
    const auto sustained = printHoldDecay(48000., 120., 100.f, 0, 193);
    const auto changed = printHoldDecay(48000., 120., 100.f, 3, 127, false, true);
    verifyEcho(changed.audio == printHoldDecay(48000., 120., 100.f, 3, 257, false, true).audio,
               "Automated Hold decay was not deterministic");
    const int switchAt = held.left + held.right + 617, lastLeft = 4 * held.left + 3 * held.right;
    for (size_t c = 0; c < changed.audio.size(); ++c)
        verifyEcho(std::equal(changed.audio[c].begin(), changed.audio[c].begin() + switchAt, held.audio[c].begin()) &&
                   std::all_of(changed.audio[c].begin(), changed.audio[c].end(),
                               [](float s) { return std::isfinite(s) && std::abs(s) < .55f; }),
                   "Hold decay altered the pre-automation sound or destabilized the loop");
    verifyEcho(repeatLevel(changed, 0, lastLeft) < repeatLevel(held, 0, lastLeft) * .005 &&
               repeatLevel(held, 0, lastLeft) < repeatLevel(sustained, 0, lastLeft) * .005,
               "A timed or automated hold did not shorten the captured repeats");

    adjust(*effect, "hold", 1.f);
    MemoryBlock legacy, shaped;
    effect->getStateInformation(legacy);
    auto xml = AudioProcessor::getXmlFromBinary(legacy.getData(), int(legacy.getSize()));
    verifyEcho(xml != nullptr, "Echo Hold state could not be saved");
    auto old = ValueTree::fromXml(*xml);
    old.removeChild(old.getChildWithProperty("id", "holdDecay"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), legacy);
    adjust(*effect, "holdDecay", 3.f);
    effect->getStateInformation(shaped);
    effect->setStateInformation(legacy.getData(), int(legacy.getSize()));
    verifyEcho(std::isinf(effect->getTailLengthSeconds()) && control->getIndex() == 0,
               "Older active Hold state did not recall Sustain");
    effect->setStateInformation(shaped.getData(), int(shaped.getSize()));
    verifyEcho(std::isfinite(effect->getTailLengthSeconds()) && control->getIndex() == 3,
               "The timed Hold choice did not survive state recall");
}

void checkFeedbackDecay()
{
    auto effect = devices::makeEcho();
    const auto& parameters = effect->getParameters();
    auto* choice = dynamic_cast<AudioParameterChoice*>(parameters[34]);
    verifyEcho(parameters.size() == 35 && choice && choice->getParameterID() == "feedbackDecay" &&
                   choice->getVersionHint() == 18 && choice->isAutomatable() && parameters[34]->getDefaultValue() == 0.f &&
                   choice->choices == StringArray{"Off", "1 beat", "2 beats", "4 beats", "8 beats", "16 beats"},
               "Feedback decay moved a host parameter or lost its Off default");

    const auto run = [](double rate, double bpm, bool free, float cross, int decay, int block,
                        bool missing = false, bool dropTempo = false)
    {
        auto echo = devices::makeEcho();
        TempoHead tempo(bpm);
        if (!missing) echo->setPlayHead(&tempo);
        selectDual(*echo,cross);
        adjust(*echo,"feedbackDecay",float(decay));
        const auto beat = 60. / bpm;
        if (free)
        {
            adjust(*echo,"dualFree",1.f);
            adjust(*echo,"leftTimeMs",float(.5 * beat * 1000.));
            adjust(*echo,"rightTimeMs",float(.75 * beat * 1000.));
        }
        HoldPrint output{signal(roundToInt(5.5 * beat * rate)),roundToInt(.5 * beat * rate),
                         roundToInt(.75 * beat * rate)};
        output.audio[0][0] = .5f;
        if (cross == 0.f) output.audio[1][0] = .5f;
        echo->prepareToPlay(rate,block);
        processEcho(*echo,output.audio,0,514,block);
        if (dropTempo) tempo.setBpm(std::numeric_limits<double>::quiet_NaN());
        processEcho(*echo,output.audio,514,int(output.audio[0].size()),block);
        output.tail = echo->getTailLengthSeconds();
        return output;
    };
    constexpr double ordinaryDrop = -3.876400520; // 20 log10(0.64)
    for (auto [rate,bpm] : {std::pair{48000.,120.},{96000.,160.}})
    {
        const auto active = run(rate,bpm,false,0.f,3,193);
        const auto manual = run(rate,bpm,false,0.f,0,127);
        const auto left = active.left, right = active.right;
        for (size_t channel : {0u,1u})
            verifyEcho(std::equal(active.audio[channel].begin(),active.audio[channel].begin() + 2 * left,
                                 manual.audio[channel].begin()),"Normal feedback decay moved or changed the first throw");
        const auto normalized = [&](size_t side,int event,int recirculations)
        {
            return 20. * std::log10(repeatLevel(active,side,event) / repeatLevel(manual,side,event)) +
                recirculations * ordinaryDrop;
        };
        const auto leftLoss = normalized(0,4 * left,3);
        const auto rightLoss = normalized(1,3 * right,2);
        verifyEcho(std::abs(leftLoss + 22.5) < .04 && std::abs(rightLoss - leftLoss) < .04 &&
                       std::abs(active.tail - 4.75 * 60. / bpm) < 1.e-6,
                   "Unequal clocks did not reach equal attenuation after the same elapsed beats");
        verifyEcho(active.audio == run(rate,bpm,true,0.f,3,257).audio &&
                       active.audio == run(rate,bpm,false,0.f,3,179,false,true).audio,
                   "Free taps or invalid host BPM changed the same timed feedback gains");

        const auto bouncing = run(rate,bpm,false,100.f,3,257);
        const auto oldBounce = run(rate,bpm,false,100.f,0,117);
        const auto crossGain = 20. * std::log10(repeatLevel(bouncing,1,left + right) /
                                              repeatLevel(oldBounce,1,left + right)) + ordinaryDrop;
        verifyEcho(repeatOnset(bouncing.audio[0],left) == left &&
                       repeatOnset(bouncing.audio[1],left + right) == left + right &&
                       std::abs(crossGain + 11.25) < .04,
                   "Alternating feedback failed to keep timing and use the destination repeat interval");
    }
    verifyEcho(run(48000.,120.,true,0.f,3,211,true).audio == run(48000.,120.,true,0.f,3,193).audio,
               "A new Echo without a playhead did not use 120 BPM for decay");

    const auto holdTransition = [](bool edit,int block)
    {
        auto echo = devices::makeEcho();
        selectDual(*echo,100.f);
        adjust(*echo,"feedbackDecay",3.f);
        adjust(*echo,"holdDecay",4.f);
        echo->prepareToPlay(sampleRate,block);
        auto audio = signal(72000);
        audio[0][0] = .5f;
        audio[0][33100] = .5f;
        processEcho(*echo,audio,0,1700,block);
        adjust(*echo,"hold",1.f);
        processEcho(*echo,audio,1700,20000,block);
        if (edit) adjust(*echo,"feedbackDecay",1.f);
        processEcho(*echo,audio,20000,31000,block);
        adjust(*echo,"hold",0.f);
        processEcho(*echo,audio,31000,int(audio[0].size()),block);
        return audio;
    };
    const auto held = holdTransition(false,127), edited = holdTransition(true,193);
    for (size_t channel : {0u,1u})
        verifyEcho(std::equal(held[channel].begin(),held[channel].begin() + 31000,edited[channel].begin()) &&
                       std::all_of(edited[channel].begin(),edited[channel].end(),[](float x) { return std::isfinite(x); }),
                   "Changing normal decay disturbed Hold or destabilized its release");
    verifyEcho(held != edited && edited == holdTransition(true,257),
               "Released Hold did not use the chosen normal decay consistently");

    adjust(*effect,"feedbackDecay",4.f);
    MemoryBlock active;
    effect->getStateInformation(active);
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(active.getData(),int(active.getSize())));
    legacy.removeChild(legacy.getChildWithProperty("id","feedbackDecay"),nullptr);
    MemoryBlock old;
    AudioProcessor::copyXmlToBinary(*legacy.createXml(),old);
    effect->setStateInformation(old.getData(),int(old.getSize()));
    verifyEcho(choice->getIndex() == 0,"An archived Echo patch inherited timed normal feedback");
    effect->setStateInformation(active.getData(),int(active.getSize()));
    verifyEcho(choice->getIndex() == 4,"Timed normal feedback failed state recall");
    effect->setCurrentProgram(1);
    verifyEcho(choice->getIndex() == 0,"A factory Program inherited timed normal feedback");
}

struct FeedbackThrow
{
    Stereo audio;
    std::array<int,4> repeats{};
};

enum class FeedbackFilter { lowPass, highPass };

FeedbackThrow feedbackThrow(double rate, bool dual, float cutoff, int block, bool hold = false,
                            bool edit = false, bool bypass = false, FeedbackFilter filter = FeedbackFilter::lowPass)
{
    constexpr double bpm = 126., beat = 60./bpm;
    auto echo = devices::makeEcho();
    TempoHead clock(bpm);
    echo->setPlayHead(&clock);
    selectDual(*echo,100.f);
    adjust(*echo,"dualClock",dual ? 1.f : 0.f);
    adjust(*echo,"sync",1.f);
    adjust(*echo,"division",4.f);
    adjust(*echo,"swing",63.f);
    adjust(*echo,"pingPong",1.f);
    adjust(*echo,"lowCut",55.f);
    adjust(*echo,"highCut",12400.f);
    adjust(*echo,"feedback",74.f);
    const bool liftBass = filter == FeedbackFilter::highPass;
    const auto* filterId = liftBass ? "feedbackHighPassHz" : "feedbackLowPassHz";
    if (liftBass) adjust(*echo, "feedbackLowPassHz", 3600.f);
    adjust(*echo, filterId, cutoff);
    const double left = (dual ? .5 : .37)*beat, right = (dual ? .75 : .63)*beat;
    FeedbackThrow result{signal(roundToInt(2.02*rate))};
    for (int tap=0;tap<4;++tap)
        result.repeats[size_t(tap)]=roundToInt(rate*((tap/2+1)*left + ((tap+1)/2)*right));
    for (int i=0;i<roundToInt(.049*rate);++i)
    {
        constexpr auto tau=MathConstants<double>::twoPi;
        const auto t=i/rate;
        const auto lowFrequency = liftBass ? 52. : 260.;
        const auto highFrequency = liftBass ? 1180. : 4600.;
        result.audio[0][size_t(i)]=float((.25*std::cos(tau*lowFrequency*t)+.22*std::cos(tau*highFrequency*t)) *
                                        std::exp(-18.*t));
    }
    echo->setRateAndBufferSizeDetails(rate,block);
    echo->prepareToPlay(rate,block);
    const auto process = [&](int start,int end) {
        if (!bypass)
            processEcho(*echo,result.audio,start,end,block);
        else
        {
            MidiBuffer midi;
            for (int at=start;at<end;at+=block)
            {
                float* channels[]{result.audio[0].data()+at,result.audio[1].data()+at};
                AudioBuffer<float> view(channels,2,std::min(block,end-at));
                echo->processBlockBypassed(view,midi);
            }
        }
    };
    const int capture=roundToInt(.071*rate), move=roundToInt(.59*rate), release=roundToInt(1.01*rate);
    process(0,capture);
    if (hold) adjust(*echo,"hold",1.f);
    process(capture,move);
    if (edit) adjust(*echo, filterId, liftBass ? 175.f : 1260.f);
    process(move,release);
    if (hold) adjust(*echo,"hold",0.f);
    process(release,int(result.audio[0].size()));
    echo->setPlayHead(nullptr);
    return result;
}

double throwBand(const FeedbackThrow& scene,int repeat,double hz,double rate)
{
    const int start = scene.repeats[size_t(repeat)] + roundToInt(.006*rate), window=roundToInt(.030*rate);
    const auto& signal=scene.audio[size_t(repeat%2)];
    constexpr auto tau=MathConstants<double>::twoPi;
    double real=0.,imag=0.;
    for (int i=0;i<window;++i)
    {
        const auto x=signal[size_t(start+i)]*(.5-.5*std::cos(tau*i/window));
        real+=x*std::cos(tau*hz*i/rate);
        imag+=x*std::sin(tau*hz*i/rate);
    }
    return 4.*std::hypot(real,imag)/window;
}

void checkFeedbackLowPass()
{
    auto echo = devices::makeEcho();
    const auto& params=echo->getParameters();
    auto* filter = dynamic_cast<RangedAudioParameter*>(params[28]);
    verifyEcho(params.size()>28 && filter && filter->getParameterID()=="feedbackLowPassHz" &&
              filter->getVersionHint()==13 && filter->getDefaultValue()==0.f &&
              filter->isAutomatable() && filter->getText(0.f,64)=="Off" &&
              filter->convertFrom0to1(filter->getValueForText("1.26 kHz"))==1260.f,
              "Feedback low-pass mapping or physical units changed");
    for (double rate : {48000.,96000.})
        for (bool dual : {false,true})
        {
            const auto original=feedbackThrow(rate,dual,0.f,193), dark=feedbackThrow(rate,dual,1260.f,257);
            for (size_t c=0;c<2;++c)
                verifyEcho(std::equal(original.audio[c].begin(),original.audio[c].begin()+original.repeats[1]-4,
                                      dark.audio[c].begin()),"Feedback low-pass colored the first repeat");
            const auto attenuation=[&](int repeat,double hz) {
                return 20.*std::log10(throwBand(dark,repeat,hz,rate)/throwBand(original,repeat,hz,rate));
            };
            const auto second=attenuation(1,4600.);
            const auto third=attenuation(2,4600.);
            verifyEcho(second<-10. && third<second-6. && std::abs(attenuation(1,260.))<.45,
                       "Recirculating damping did not preserve the body or progressively soften high frequencies");
            for (int i=0;i<4;++i)
                // Locate the causal arrival below the level of the damped
                // fourth hit's first fractional-delay sample.
                verifyEcho(repeatOnset(dark.audio[size_t(i%2)],dark.repeats[size_t(i)],1.e-8f) ==
                               repeatOnset(original.audio[size_t(i%2)],original.repeats[size_t(i)],1.e-8f),
                           "Feedback filtering changed a repeat's sample position");
            verifyEcho(dark.audio==feedbackThrow(rate,dual,1260.f,113).audio,
                       "Feedback low-pass depends on host block size");
        }

    const auto frozen=feedbackThrow(48000.,true,0.f,193,true);
    const auto moved=feedbackThrow(48000.,true,0.f,257,true,true);
    for (size_t c=0;c<2;++c)
        verifyEcho(std::equal(frozen.audio[c].begin(),frozen.audio[c].begin()+48480,moved.audio[c].begin()),
                   "Changing feedback low-pass recoloured an established Hold");
    verifyEcho(frozen.audio!=moved.audio && moved.audio==feedbackThrow(48000.,true,0.f,97,true,true).audio,
               "Releasing Hold did not resume repeat filtering consistently");
    verifyEcho(feedbackThrow(48000.,false,1260.f,97,false,true,true).audio ==
                   feedbackThrow(48000.,false,0.f,127,false,false,true).audio,
               "Feedback filtering changed the host bypass output");
    adjust(*echo,"feedbackLowPassHz",1260.f);
    MemoryBlock active;
    echo->getStateInformation(active);
    auto xml = AudioProcessor::getXmlFromBinary(active.getData(),int(active.getSize()));
    verifyEcho(xml!=nullptr,"Could not save the feedback filter");
    auto previous = ValueTree::fromXml(*xml);
    previous.removeChild(previous.getChildWithProperty("id","feedbackLowPassHz"),nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*previous.createXml(),legacy);
    echo->setStateInformation(legacy.getData(),int(legacy.getSize()));
    verifyEcho(filter->getText(filter->getValue(),64)=="Off","A previous preset retained the active filter");
    echo->setStateInformation(active.getData(),int(active.getSize()));
    verifyEcho(filter->getText(filter->getValue(),64)=="1260 Hz","Filter cutoff did not persist");
    echo->setCurrentProgram(4);
    verifyEcho(filter->getValue()==0.f,"An older factory Program retained new damping");
}

void checkFeedbackHighPass()
{
    auto echo = devices::makeEcho();
    const auto& parameters = echo->getParameters();
    verifyEcho(parameters.size() > 31, "Echo is missing Feedback high-pass");
    auto* filter = dynamic_cast<RangedAudioParameter*>(parameters[31]);
    verifyEcho(filter && filter->getParameterID() == "feedbackHighPassHz" && filter->getVersionHint() == 15 &&
               filter->isAutomatable() && filter->getDefaultValue() == 0.f &&
               filter->getText(0.f, 64) == "Off" && filter->getText(1.f, 64) == "1800 Hz" &&
               filter->convertFrom0to1(filter->getValueForText("0.175 kHz")) == 175.f,
               "Feedback high-pass automation ID or cutoff units changed");

    constexpr auto highPass = FeedbackFilter::highPass;
    for (double rate : {44100., 48000., 96000.})
        for (bool dual : {false, true})
        {
            const auto dryLoop = feedbackThrow(rate, dual, 0.f, 173, false, false, false, highPass);
            const auto cutLoop = feedbackThrow(rate, dual, 175.f, 251, false, false, false, highPass);
            for (size_t c = 0; c < 2; ++c)
                verifyEcho(std::equal(dryLoop.audio[c].begin(), dryLoop.audio[c].begin() + dryLoop.repeats[1] - 4,
                                      cutLoop.audio[c].begin()), "Feedback high-pass changed the first repeat");
            const auto attenuation = [&](int repeat, double hz) {
                return 20. * std::log10(throwBand(cutLoop, repeat, hz, rate) / throwBand(dryLoop, repeat, hz, rate));
            };
            const auto second = attenuation(1, 52.), third = attenuation(2, 52.);
            verifyEcho(second < -14. && third < second - 12. && std::abs(attenuation(2, 1180.)) < .35,
                       "The feedback bass cut did not lift successive repeats while preserving upper harmonics");
            for (int repeat = 0; repeat < 4; ++repeat)
            {
                const auto channel = size_t(repeat % 2), frame = size_t(repeat);
                verifyEcho(repeatOnset(cutLoop.audio[channel], cutLoop.repeats[frame], 1.e-8f) ==
                           repeatOnset(dryLoop.audio[channel], dryLoop.repeats[frame], 1.e-8f),
                           "Feedback high-pass shifted a repeat or changed its side");
            }
            verifyEcho(cutLoop.audio == feedbackThrow(rate, dual, 175.f, 113, false, false, false, highPass).audio,
                       "Feedback high-pass depends on host block size");
        }

    const auto held = feedbackThrow(48000., true, 0.f, 173, true, false, false, highPass);
    const auto adjusted = feedbackThrow(48000., true, 0.f, 251, true, true, false, highPass);
    for (size_t c = 0; c < 2; ++c)
        verifyEcho(std::equal(held.audio[c].begin(), held.audio[c].begin() + 48480, adjusted.audio[c].begin()),
                   "Changing feedback high-pass recoloured an established Hold");
    verifyEcho(held.audio != adjusted.audio &&
               adjusted.audio == feedbackThrow(48000., true, 0.f, 113, true, true, false, highPass).audio,
               "Releasing Hold did not resume feedback high-pass consistently");
    verifyEcho(feedbackThrow(48000., false, 175.f, 97, false, true, true, highPass).audio ==
               feedbackThrow(48000., false, 0.f, 127, false, false, true, highPass).audio,
               "Feedback high-pass changed the host bypass output");

    adjust(*echo, "feedbackHighPassHz", 175.f);
    MemoryBlock current;
    echo->getStateInformation(current);
    const auto xml = AudioProcessor::getXmlFromBinary(current.getData(), int(current.getSize()));
    verifyEcho(xml != nullptr, "Could not save Feedback high-pass");
    auto previous = ValueTree::fromXml(*xml);
    previous.removeChild(previous.getChildWithProperty("id", "feedbackHighPassHz"), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*previous.createXml(), legacy);
    echo->setStateInformation(legacy.getData(), int(legacy.getSize()));
    verifyEcho(filter->getValue() == 0.f, "An archived Echo state retained the active bass cut");
    echo->setStateInformation(current.getData(), int(current.getSize()));
    verifyEcho(filter->getText(filter->getValue(), 64) == "175 Hz", "Feedback high-pass cutoff did not persist");
    echo->setCurrentProgram(4);
    verifyEcho(filter->getValue() == 0.f, "A factory Program retained the active bass cut");
}

void checkPingPongStereoFeed()
{
    auto effect = devices::makeEcho();
    const auto& parameters = effect->getParameters();
    verifyEcho(parameters.size() > 32, "Echo is missing Ping-pong stereo feed");
    auto* feed = dynamic_cast<RangedAudioParameter*>(parameters[32]);
    verifyEcho(feed && feed->getParameterID() == "pingPongStereoFeed" && feed->getVersionHint() == 16 &&
               feed->isAutomatable() && feed->getDefaultValue() == 0.f &&
               feed->convertFrom0to1(1.f) == 100.f, "Stereo feed automation address or range changed");

    const auto impulse = [](float amount, float left, float right, float first, float swingAmount, int hop,
                            bool ping = true, bool dual = false) {
        auto echo = devices::makeEcho();
        TempoHead clock(120.);
        echo->setPlayHead(&clock);
        adjust(*echo, "pingPongStereoFeed", amount);
        adjust(*echo, "sync", 1);
        adjust(*echo, "division", 4);
        adjust(*echo, "mix", 100);
        adjust(*echo, "width", 100);
        adjust(*echo, "ducking", 0);
        adjust(*echo, "feedback", 57);
        adjust(*echo, "pingPong", ping ? 1.f : 0.f);
        adjust(*echo, "dualClock", dual ? 1.f : 0.f);
        adjust(*echo, "firstSide", first);
        adjust(*echo, "swing", swingAmount);
        echo->prepareToPlay(sampleRate, hop);
        auto audio = signal(62000);
        audio[0][0] = left;
        audio[1][0] = right;
        processEcho(*echo, audio, 0, int(audio[0].size()), hop);
        echo->setPlayHead(nullptr);
        return audio;
    };
    const auto offSide = impulse(0.f, .6f, -.6f, 0.f, 60.f, 173);
    const auto onSide = impulse(100.f, .6f, -.6f, 0.f, 60.f, 257);
    const auto rightFirst = impulse(100.f, .6f, -.6f, 1.f, 60.f, 251);
    verifyEcho(peak(offSide[0], 0, 62000) == 0.f && peak(offSide[1], 0, 62000) == 0.f,
               "An Off stereo feed changed the legacy centered input fold");
    verifyEcho(peak(onSide[0], 0, 9600) == 0.f && peak(onSide[1], 0, 14400) == 0.f &&
               onSide[0][9600] > .25f && onSide[1][14400] < -.25f &&
               rightFirst[0][14400] > .25f && rightFirst[1][9600] < -.25f &&
               peak(rightFirst[0], 0, 14400) == 0.f && peak(rightFirst[1], 0, 9600) == 0.f,
               "The stereo difference did not follow the two swung rings and the selected first side");
    verifyEcho(onSide[0][24000] < -.1f && onSide[1][24000] > .1f &&
               onSide == impulse(100.f, .6f, -.6f, 0.f, 60.f, 127),
               "Stereo feeds did not recirculate across the rings consistently");
    for (float firstSide : {0.f, 1.f})
        verifyEcho(impulse(0.f, .6f, .6f, firstSide, 60.f, 151) ==
                   impulse(100.f, .6f, .6f, firstSide, 60.f, 257),
                   "Stereo feed changed the centered source or first-repeat timing");
    const auto straight = impulse(0.f, .52f, .13f, 0.f, 50.f, 103);
    const auto straightWide = impulse(100.f, .52f, .13f, 0.f, 50.f, 233);
    float foldResidual = 0.f;
    for (size_t i = 0; i < straight[0].size(); ++i)
        foldResidual = std::max(foldResidual, std::abs((straight[0][i] + straight[1][i]) -
                                                        (straightWide[0][i] + straightWide[1][i])));
    verifyEcho(foldResidual < 2.e-7f && straightWide != straight,
               "Stereo feed changed the straight balanced delay's mono fold or did not change its stereo image");
    verifyEcho(impulse(0.f, .52f, .13f, 0.f, 60.f, 173, false) ==
               impulse(100.f, .52f, .13f, 0.f, 60.f, 173, false) &&
               impulse(0.f, .52f, .13f, 0.f, 60.f, 173, true, true) ==
               impulse(100.f, .52f, .13f, 0.f, 60.f, 173, true, true),
               "Stereo feed leaked into normal stereo or Dual clock");

    const auto automate = [](int hop, bool changeFeed, bool holdTail) {
        auto echo = devices::makeEcho();
        adjust(*echo, "sync", 0);
        adjust(*echo, "timeMs", 60);
        adjust(*echo, "mix", 100);
        adjust(*echo, "width", 100);
        adjust(*echo, "ducking", 0);
        adjust(*echo, "feedback", 68);
        echo->prepareToPlay(sampleRate, hop);
        auto audio = signal(64000);
        for (int i = 0; i < 39000; ++i)
        {
            const auto mid = float(.09 * std::sin(i * .006193));
            const auto side = i >= 17600 ? float(.22 * std::sin(i * .0357)) : 0.f;
            audio[0][size_t(i)] = mid + side;
            audio[1][size_t(i)] = mid - side;
        }
        processEcho(*echo, audio, 0, 14000, hop);
        if (holdTail) adjust(*echo, "hold", 1);
        processEcho(*echo, audio, 14000, 18000, hop);
        if (changeFeed) adjust(*echo, "pingPongStereoFeed", 83);
        processEcho(*echo, audio, 18000, 39000, hop);
        if (holdTail) adjust(*echo, "hold", 0);
        else adjust(*echo, "pingPongStereoFeed", 0);
        processEcho(*echo, audio, 39000, 64000, hop);
        return audio;
    };
    const auto automated = automate(173, true, false);
    verifyEcho(automated == automate(251, true, false) && automated != automate(173, false, false) &&
               automate(127, true, true) == automate(251, false, true),
               "Stereo feed automation varied by block or changed an established Hold");
    float audibility = 0.f, largestJump = 0.f;
    const auto flat = automate(173, false, false);
    for (size_t i = 20600; i < 26000; ++i)
    {
        audibility = std::max(audibility, std::abs(automated[0][i] - flat[0][i]));
        largestJump = std::max(largestJump, std::abs(automated[0][i] - automated[0][i-1]));
    }
    verifyEcho(audibility > .08f && largestJump < .013f, "Stereo feed automation was inaudible or stepped");

    adjust(*effect, "pingPongStereoFeed", 77.f);
    MemoryBlock current;
    effect->getStateInformation(current);
    const auto xml = AudioProcessor::getXmlFromBinary(current.getData(), int(current.getSize()));
    verifyEcho(xml != nullptr, "Could not save stereo feed");
    auto previous = ValueTree::fromXml(*xml);
    previous.removeChild(previous.getChildWithProperty("id", "pingPongStereoFeed"), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*previous.createXml(), legacy);
    effect->setStateInformation(legacy.getData(), int(legacy.getSize()));
    verifyEcho(feed->getValue() == 0.f, "An old Echo state retained the active stereo feed");
    effect->setStateInformation(current.getData(), int(current.getSize()));
    verifyEcho(std::abs(feed->convertFrom0to1(feed->getValue()) - 77.f) < .01f, "Stereo feed did not persist");
    effect->setCurrentProgram(4);
    verifyEcho(feed->getValue() == 0.f, "An Echo Program inherited active stereo feed");
}

void selectDiffusionImpulse(AudioProcessor& echo, float depth, bool timed = false)
{
    adjust(echo, "sync", timed ? 1.f : 0.f);
    adjust(echo, "timeMs", 125.f);
    adjust(echo, "division", 5.f);
    adjust(echo, "pingPong", timed ? 1.f : 0.f);
    adjust(echo, "feedback", 0.f);
    adjust(echo, "mix", 100.f);
    adjust(echo, "ducking", 0.f);
    adjust(echo, "diffusion", depth);
}

class MotionHead final : public AudioPlayHead
{
  public:
    MotionHead(double sampleRate, double tempo, double startBeat, int numerator = 4, bool isPlaying = true)
        : rate(sampleRate), bpm(tempo), origin(startBeat), beatsInBar(numerator), rolling(isPlaying) {}

    double beat(int frame) const { return origin + frame * bpm / (60. * rate); }
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo position;
        const auto ppq = beat(frame);
        const auto bar = std::floor(ppq / beatsInBar);
        position.setBpm(bpm);
        position.setTimeInSamples(frame);
        position.setPpqPosition(ppq);
        position.setPpqPositionOfLastBarStart(bar * beatsInBar);
        position.setBarCount(int64_t(bar));
        position.setTimeSignature(TimeSignature{beatsInBar, 4});
        position.setIsPlaying(rolling);
        return position;
    }
    int frame = 0;

  private:
    double rate, bpm, origin;
    int beatsInBar;
    bool rolling;
};

void processMotion(AudioProcessor& echo, MotionHead& clock, Stereo& audio, int block, int first = 0, int last = -1)
{
    if (last < 0) last = int(audio[0].size());
    echo.setPlayHead(&clock);
    for (int at = first; at < last; at += block)
    {
        clock.frame = at;
        processEcho(echo, audio, at, std::min(last, at + block), block);
    }
    echo.setPlayHead(nullptr);
}

Stereo motionImpulse(double rate, int block, float depth, float period, double startBeat = .287,
                     float diffusion = 100.f, float width = 100.f, int numerator = 4, bool automate = false)
{
    auto echo = devices::makeEcho();
    selectDiffusionImpulse(*echo, diffusion);
    adjust(*echo, "feedback", 56.f);
    adjust(*echo, "width", width);
    adjust(*echo, "diffusionMotion", depth);
    adjust(*echo, "diffusionMotionPeriod", period);
    echo->prepareToPlay(rate, block);
    MotionHead clock(rate, 120., startBeat, numerator);
    auto audio = signal(roundToInt(rate * 1.23));
    audio[0][0] = .51f;
    audio[1][0] = .23f;
    for (auto offset : {.15, .33, .54, .67, .91})
    {
        const auto frame = roundToInt(rate * offset);
        audio[0][size_t(frame)] = .26f;
        audio[1][size_t(frame)] = -.19f;
    }
    if (automate)
    {
        const auto turn = roundToInt(.655 * rate), off = roundToInt(.98 * rate);
        processMotion(*echo, clock, audio, block, 0, turn);
        adjust(*echo, "diffusionMotion", -83.f);
        adjust(*echo, "diffusionMotionPeriod", 1.f);
        processMotion(*echo, clock, audio, block, turn, off);
        adjust(*echo, "diffusionMotion", 0.f);
        processMotion(*echo, clock, audio, block, off);
    }
    else
        processMotion(*echo, clock, audio, block);
    return audio;
}

void checkDiffusionMotion()
{
    // The two secondary reflections must obey the same analytic pan law at the same host PPQ,
    // including one-bar and two-bar sweeps in a three-quarter meter.
    for (const auto rate : {44100., 48000., 96000.})
    {
        const auto direct = motionImpulse(rate, 257, 0.f, 0.f, .287, 0.f);
        const auto parked = motionImpulse(rate, 131, 0.f, 0.f);
        for (const int period : {0, 1, 2, 3})
        {
            constexpr auto depth = 83.f;
            const auto numerator = period >= 2 ? 3 : 4;
            const auto anchor = period == 3 ? 6.287 : .287;
            const auto moving = motionImpulse(rate, 197, depth, float(period), anchor, 100.f, 100.f, numerator);
            const auto inverted = motionImpulse(rate, 239, -depth, float(period), anchor, 100.f, 100.f, numerator);
            const auto alternativeBlocks = motionImpulse(rate, 311, depth, float(period), anchor, 100.f, 100.f, numerator);
            const auto onset = size_t(roundToInt(rate * .128));
            verifyEcho(std::equal(parked[0].begin(), parked[0].begin() + onset, moving[0].begin()) &&
                       std::equal(parked[1].begin(), parked[1].begin() + onset, moving[1].begin()),
                       "Diffusion motion modified the direct repeat onset");
            const auto beats = period < 2 ? double(period + 1) : double(numerator * (period - 1));
            float changed = 0.f, maxError = 0.f, foldError = 0.f, blockError = 0.f;
            for (size_t sample = 0; sample < parked[0].size(); ++sample)
            {
                const auto left = parked[0][sample] - direct[0][sample];
                const auto right = parked[1][sample] - direct[1][sample];
                const auto mid = .5f * (left + right), side = .5f * (left - right);
                const auto steering = .01f * depth * float(std::sin(MathConstants<double>::twoPi * (.287 + 2. * sample / rate) / beats));
                for (int ch = 0; ch < 2; ++ch)
                {
                    const auto sign = ch == 0 ? 1.f : -1.f;
                    const auto target = direct[size_t(ch)][sample] + mid + sign * ((1.f - std::abs(steering)) * side + steering * mid);
                    const auto opposite = direct[size_t(ch)][sample] + mid + sign * ((1.f - std::abs(steering)) * side - steering * mid);
                    maxError = std::max({maxError, std::abs(target - moving[size_t(ch)][sample]),
                                        std::abs(opposite - inverted[size_t(ch)][sample])});
                    blockError = std::max(blockError, std::abs(alternativeBlocks[size_t(ch)][sample] - moving[size_t(ch)][sample]));
                    changed = std::max(changed, std::abs(moving[size_t(ch)][sample] - parked[size_t(ch)][sample]));
                }
                foldError = std::max(foldError, std::abs(moving[0][sample] + moving[1][sample] -
                                                       (parked[0][sample] + parked[1][sample])));
            }
            if (!(changed > .010f && maxError < .000002f && foldError < .000001f && blockError < .000002f))
                throw std::runtime_error(("Diffusion motion " + String(rate, 0) + " Hz period " + String(period)
                    + " peak change " + String(changed, 8) + ", pan error " + String(maxError, 8)
                    + ", mono error " + String(foldError, 8) + ", block error " + String(blockError, 8)).toStdString());
        }
        verifyEcho(direct == motionImpulse(rate, 127, 100.f, 0.f, .287, 0.f) &&
                   motionImpulse(rate, 127, 0.f, 0.f, .287, 100.f, 0.f) ==
                       motionImpulse(rate, 257, 100.f, 0.f, .287, 100.f, 0.f),
                   "Diffusion motion was active without reflections or with width at zero");
    }
    const auto automation = motionImpulse(48000., 193, 70.f, 0.f, .287, 100.f, 100.f, 4, true);
    const auto alternative = motionImpulse(48000., 257, 70.f, 0.f, .287, 100.f, 100.f, 4, true);
    const auto parked = motionImpulse(48000., 197, 0.f, 0.f);
    float transitionError = 0.f;
    for (size_t channel = 0; channel < 2; ++channel)
    {
        for (size_t frame = 0; frame < parked[channel].size(); ++frame)
            transitionError = std::max(transitionError, std::abs(automation[channel][frame] - alternative[channel][frame]));
        const size_t settled = size_t(roundToInt(1.01 * 48000.));
        for (auto frame = settled; frame < parked[channel].size(); ++frame)
            if (parked[channel][frame] != automation[channel][frame])
                throw std::runtime_error(("Motion changed the feedback rings at frame " + String(frame)
                    + " parked " + String(parked[channel][frame], 10) + " automated "
                    + String(automation[channel][frame], 10)).toStdString());
    }
    verifyEcho(transitionError < .000002f, "Diffusion motion automation depended on the host's block sizes");

    auto echo = devices::makeEcho();
    auto* depth = dynamic_cast<AudioProcessorParameterWithID*>(echo->getParameters()[29]);
    auto* period = dynamic_cast<AudioProcessorParameterWithID*>(echo->getParameters()[30]);
    verifyEcho(depth && depth->paramID == String("diffusionMotion") && depth->getDefaultValue() == .5f &&
               period && period->paramID == String("diffusionMotionPeriod") && period->getNumSteps() == 4,
               "Diffusion motion host IDs or neutral mapping changed");
    adjust(*echo, "diffusionMotion", -73.f);
    adjust(*echo, "diffusionMotionPeriod", 3.f);
    MemoryBlock active;
    echo->getStateInformation(active);
    auto xml = AudioProcessor::getXmlFromBinary(active.getData(), int(active.getSize()));
    verifyEcho(xml != nullptr, "The moving reflection preset could not be saved");
    auto archived = ValueTree::fromXml(*xml);
    for (const auto* id : {"diffusionMotion", "diffusionMotionPeriod"})
        archived.removeChild(archived.getChildWithProperty("id", id), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*archived.createXml(), legacy);
    echo->setStateInformation(legacy.getData(), int(legacy.getSize()));
    verifyEcho(depth->getValue() == .5f && period->getValue() == period->getDefaultValue(),
               "An archived Echo preset kept an active motion setting");
    echo->setStateInformation(active.getData(), int(active.getSize()));
    verifyEcho(depth->getValue() < .15f && period->getValue() == 1.f, "Motion amount, sign or period did not recall");
    echo->setCurrentProgram(2);
    verifyEcho(depth->getValue() == .5f && period->getValue() == period->getDefaultValue(),
               "An existing factory program kept the moving reflections");
}

void checkDiffusionMotionReopen()
{
    for (const auto rate : {44100., 48000., 96000.})
    {
        const auto off = roundToInt(.218 * rate);
        const auto fade = int(.024 * rate);
        const auto length = roundToInt(.49 * rate);
        Stereo source = signal(length);
        for (int i = 0; i < length; ++i)
        {
            const auto time = double(i) / rate, phase = time * MathConstants<double>::twoPi;
            const auto shape = std::exp(-7. * std::fmod(time, .119)) * std::min(1., 230. * time);
            source[0][size_t(i)] = float(shape * (.4 * std::sin(55. * phase) + .13 * std::sin(625. * phase)));
            source[1][size_t(i)] = float(shape * (.4 * std::sin(55. * phase) + .12 * std::sin(1097. * phase + .4)));
        }
        for (const bool rolling : {false, true})
            for (const int dwell : {fade, fade + roundToInt(.013 * rate)})
            {
                const auto on = off + dwell;
                const auto render = [&](int block, bool parked, bool resume) {
                    auto echo = devices::makeEcho();
                    echo->setNonRealtime(block == 4096);
                    selectDiffusionImpulse(*echo, 100.f);
                    adjust(*echo, "feedback", 57.f);
                    adjust(*echo, "diffusionMotion", parked ? 0.f : 92.f);
                    adjust(*echo, "diffusionMotionPeriod", parked ? 3.f : 0.f);
                    echo->prepareToPlay(rate, 4096);
                    MotionHead clock(rate, 126., .29, 7, rolling);
                    auto audio = source;
                    processMotion(*echo, clock, audio, block, 0, off);
                    adjust(*echo, "diffusionMotion", 0.f);
                    processMotion(*echo, clock, audio, block, off, on);
                    if (resume)
                    {
                        adjust(*echo, "diffusionMotionPeriod", 3.f);
                        adjust(*echo, "diffusionMotion", -86.f);
                    }
                    processMotion(*echo, clock, audio, block, on);
                    return audio;
                };
                const auto live = render(97, false, true);
                const auto bounced = render(4096, false, true);
                const auto parked = render(193, true, true);
                const auto neutral = render(193, true, false);
                verifyEcho(live == bounced, "Reopening Diffusion Motion after Off depends on the callback length");
                float drift = 0.f, changed = 0.f, mono = 0.f;
                for (int sample = on; sample < length; ++sample)
                {
                    const auto i = size_t(sample);
                    for (size_t ch = 0; ch < 2; ++ch)
                    {
                        drift = std::max(drift, std::abs(live[ch][i] - parked[ch][i]));
                        changed = std::max(changed, std::abs(live[ch][i] - neutral[ch][i]));
                    }
                    mono = std::max(mono, std::abs(live[0][i] + live[1][i] - (neutral[0][i] + neutral[1][i])));
                }
                verifyEcho(drift < .0000003f && changed > .005f && mono < .0000003f,
                           "Reopening Diffusion Motion lost the parked phase, audible sweep or mono fold");
            }
    }
}

Stereo diffusionImpulse(float depth, int block, double bpm = 0.)
{
    auto echo = devices::makeEcho();
    TempoHead tempo(bpm > 0. ? bpm : 120.);
    echo->setPlayHead(&tempo);
    selectDiffusionImpulse(*echo, depth, bpm > 0.);
    echo->prepareToPlay(sampleRate, block);
    auto audio = signal(40000);
    audio[0][0] = audio[1][0] = .5f;
    processEcho(*echo, audio, 0, int(audio[0].size()), block);
    echo->setPlayHead(nullptr);
    return audio;
}

void checkDiffusion()
{
    const auto clear = diffusionImpulse(0.f, 193);
    const auto textured = diffusionImpulse(100.f, 127);
    verifyEcho(textured == diffusionImpulse(100.f, 239), "Diffusion depended on callback partition");
    verifyEcho(clear[0] == clear[1] && textured[0] != textured[1], "Diffusion did not spread a shared stereo source");
    constexpr int tap = 6000, leftReflection = tap + 178, rightReflection = tap + 235;
    const size_t onset[]{leftReflection, rightReflection};
    for (size_t channel = 0; channel < textured.size(); ++channel)
    {
        verifyEcho(std::equal(clear[channel].begin(), clear[channel].begin() + onset[channel], textured[channel].begin()),
                   "Diffusion changed the initial echo transient or arrived before its first reflection");
        verifyEcho(std::abs(textured[channel][onset[channel]] - clear[channel][onset[channel]]) > .016f,
                   "Diffusion first reflection was inaudible");
    }
    for (double bpm : {96., 147.})
    {
        const int clockedTap = int(std::floor(60. * .75 * sampleRate / bpm));
        const auto grooveDry = diffusionImpulse(0.f, 163, bpm);
        const auto grooveWet = diffusionImpulse(80.f, 149, bpm);
        verifyEcho(repeatOnset(grooveDry[0], clockedTap) == repeatOnset(grooveWet[0], clockedTap) &&
                       std::equal(grooveDry[0].begin(), grooveDry[0].begin() + clockedTap + 100, grooveWet[0].begin()),
                   "Diffusion changed the tempo-locked echo onset");
    }

    auto mono = devices::makeEcho();
    auto layout = mono->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    verifyEcho(mono->setBusesLayout(layout), "Could not negotiate diffusion mono");
    selectDiffusionImpulse(*mono, 100.f);
    mono->prepareToPlay(sampleRate, 40000);
    AudioBuffer<float> monoSamples(1, 40000);
    monoSamples.clear();
    monoSamples.setSample(0, 0, .5f);
    MidiBuffer midi;
    mono->processBlock(monoSamples, midi);
    for (int i = 0; i < monoSamples.getNumSamples(); ++i)
        verifyEcho(std::abs(monoSamples.getSample(0, i) - .5f * (textured[0][size_t(i)] + textured[1][size_t(i)])) < 1.e-7f,
                   "Matched mono did not fold the stereo diffusion network");

    auto source = devices::makeEcho();
    selectDiffusionImpulse(*source, 100.f);
    MemoryBlock state;
    source->getStateInformation(state);
    auto restored = devices::makeEcho();
    restored->prepareToPlay(sampleRate, 167);
    restored->setStateInformation(state.getData(), int(state.getSize()));
    auto wet = signal(40000);
    wet[0][0] = wet[1][0] = .5f;
    processEcho(*restored, wet, 0, 40000, 167);
    verifyEcho(wet == textured, "The diffusion setting did not recall sample for sample");
    auto previous = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    previous.removeChild(previous.getChildWithProperty("id", "diffusion"), nullptr);
    AudioProcessor::copyXmlToBinary(*previous.createXml(), state);
    restored->setStateInformation(state.getData(), int(state.getSize()));
    restored->prepareToPlay(sampleRate, 179);
    wet = signal(40000);
    wet[0][0] = wet[1][0] = .5f;
    processEcho(*restored, wet, 0, 40000, 179);
    verifyEcho(wet == clear && restored->getNumPrograms() == 5, "Archived Echo state did not reset diffusion to zero");

    const auto duringHold = [](bool withReflections, int block) {
        auto delay = devices::makeEcho();
        selectDualMilliseconds(*delay);
        adjust(*delay, "feedback", 89.f);
        delay->prepareToPlay(sampleRate, block);
        auto audio = signal(110000);
        for (int i = 0; i < 30000; ++i)
        {
            audio[0][size_t(i)] = .048f * std::sin(float(i) * .0213f);
            audio[1][size_t(i)] = .051f * std::cos(float(i) * .0432f);
        }
        processEcho(*delay, audio, 0, 29400, block);
        adjust(*delay, "hold", 1.f);
        if (withReflections) adjust(*delay, "diffusion", 100.f);
        processEcho(*delay, audio, 29400, 69000, block);
        adjust(*delay, "diffusion", 0.f);
        processEcho(*delay, audio, 69000, 87000, block);
        adjust(*delay, "hold", 0.f);
        processEcho(*delay, audio, 87000, 110000, block);
        return audio;
    };
    const auto unchanged = duringHold(false, 163);
    const auto modulated = duringHold(true, 239);
    verifyEcho(unchanged != modulated, "Enabling diffusion during the held tail had no audible effect");
    for (size_t channel = 0; channel < modulated.size(); ++channel)
    {
        verifyEcho(std::equal(unchanged[channel].begin() + 70000, unchanged[channel].end(), modulated[channel].begin() + 70000),
                   "Diffusion wrote into the recirculating Hold or feedback signal");
        for (size_t i = 1; i < modulated[channel].size(); ++i)
            verifyEcho(std::isfinite(modulated[channel][i]) && std::abs(modulated[channel][i] - modulated[channel][i - 1]) < .095f,
                       "Changing diffusion produced an unstable or discontinuous tail");
    }

    AudioBuffer<float> buffer(2, 22000);
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample(ch, i, .11f * std::sin(float(i) * float(ch + 2) * .026f));
    for (bool bypass : {false, true})
    {
        selectDiffusionImpulse(*restored, 100.f);
        if (!bypass) adjust(*restored, "mix", 0.f);
        restored->prepareToPlay(sampleRate, buffer.getNumSamples());
        AudioBuffer<float> output(buffer);
        if (bypass) restored->processBlockBypassed(output, midi);
        else restored->processBlock(output, midi);
        for (int ch = 0; ch < output.getNumChannels(); ++ch)
            verifyEcho(std::equal(buffer.getReadPointer(ch), buffer.getReadPointer(ch) + buffer.getNumSamples(),
                                  output.getReadPointer(ch)), "Diffusion affected the dry path at zero mix or bypass");
    }
}

void setKeyLayout(AudioProcessor& echo, int main, int key)
{
    auto layout = echo.getBusesLayout();
    const auto programme = main == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo();
    layout.inputBuses.set(0, programme);
    layout.outputBuses.set(0, programme);
    layout.inputBuses.set(1, key == 0 ? AudioChannelSet::disabled()
                                     : key == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo());
    verifyEcho(echo.setBusesLayout(layout), "Echo rejected a supported main/key layout");
}

void processKeyedEcho(AudioProcessor& echo, AudioBuffer<float>& audio, int first, int end, int block)
{
    MidiBuffer none;
    for (int at = first; at < end; at += block)
    {
        AudioBuffer<float> slice(audio.getArrayOfWritePointers(), audio.getNumChannels(), at, std::min(block, end - at));
        echo.processBlock(slice, none);
    }
}

Stereo keyedImpulse(int main, int keyChannels, bool external, float keyPeak, float depth, bool programme = true,
                    float lowPass = 0.f, float keyHz = 0.f, int block = 173)
{
    auto echo = devices::makeEcho();
    setKeyLayout(*echo, main, keyChannels);
    selectDiffusionImpulse(*echo, 68.f);
    adjust(*echo, "duckSource", external ? 1.f : 0.f);
    adjust(*echo, "ducking", depth);
    adjust(*echo, "keyLowPassHz", lowPass);
    echo->prepareToPlay(sampleRate, block);
    AudioBuffer<float> audio(main + keyChannels, 28000);
    audio.clear();
    if (programme)
        for (int c = 0; c < main; ++c) audio.setSample(c, 0, .56f);
    for (int i = 3000; i < 9300 && keyChannels > 0; ++i)
    {
        const auto sample = keyHz > 0.f
            ? keyPeak * float(std::sin(MathConstants<double>::twoPi * keyHz * (i - 3000) / sampleRate)) : keyPeak;
        audio.setSample(main, i, keyChannels == 1 ? sample : .08f * sample);
        if (keyChannels == 2) audio.setSample(main + 1, i, -sample);
    }
    const AudioBuffer<float> original(audio);
    processKeyedEcho(*echo, audio, 0, audio.getNumSamples(), block);
    for (int c = main; c < audio.getNumChannels(); ++c)
        verifyEcho(std::equal(original.getReadPointer(c), original.getReadPointer(c) + audio.getNumSamples(),
                              audio.getReadPointer(c)), "Echo wrote into its sidechain input");
    auto rendered = signal(audio.getNumSamples());
    for (int c = 0; c < main; ++c)
        std::copy_n(audio.getReadPointer(c), audio.getNumSamples(), rendered[size_t(c)].begin());
    return rendered;
}

void checkKeyLowPass()
{
    for (int main : {1, 2})
    {
        const auto open = keyedImpulse(main, 2, true, .8f, 0.f, true, 180.f, 4400.f);
        const auto hats = keyedImpulse(main, 2, true, .8f, 24.f, true, 0.f, 4400.f);
        const auto filteredHats = keyedImpulse(main, 2, true, .8f, 24.f, true, 180.f, 4400.f);
        const auto filteredKick = keyedImpulse(main, 2, true, .8f, 24.f, true, 180.f, 68.f);
        verifyEcho(open == keyedImpulse(main, 2, true, .8f, 0.f, true, 0.f, 4400.f),
                   "The detector filter affected un-ducked audio");
        verifyEcho(filteredKick == keyedImpulse(main, 2, true, .8f, 24.f, true, 180.f, 68.f, 59),
                   "Key-filtered ducking changed with the host block size");
        for (int c = 0; c < main; ++c)
        {
            const auto baseline = peak(open[size_t(c)], 5999, 6800);
            verifyEcho(peak(hats[size_t(c)], 5999, 6800) < baseline * .25f &&
                       peak(filteredHats[size_t(c)], 5999, 6800) > baseline * .90f &&
                       peak(filteredKick[size_t(c)], 5999, 6800) < baseline * .25f,
                       "The low-pass did not let hats through while retaining kick-keyed ducking");
        }
    }

    auto old = devices::makeEcho();
    MemoryBlock data;
    old->getStateInformation(data);
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(data.getData(), int(data.getSize())));
    legacy.removeChild(legacy.getChildWithProperty("id", "keyLowPassHz"), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), data);
    adjust(*old, "keyLowPassHz", 180.f);
    old->setStateInformation(data.getData(), int(data.getSize()));
    old->getStateInformation(data);
    const auto recalled = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(data.getData(), int(data.getSize())));
    verifyEcho(float(recalled.getChildWithProperty("id", "keyLowPassHz").getProperty("value")) == 0.f,
               "Loading an older Echo state left the detector filtered");
}

void checkExternalDucking()
{
    for (int main : {1, 2})
    {
        const auto open = keyedImpulse(main, 0, true, 0.f, 24.f);
        verifyEcho(open == keyedImpulse(main, 0, false, 0.f, 0.f) &&
                       open == keyedImpulse(main, 2, true, 0.f, 24.f),
                   "External Echo ducking responded without a key");
        const auto ducked = keyedImpulse(main, 2, true, .79f, 24.f);
        verifyEcho(ducked == keyedImpulse(main, 1, true, .79f, 24.f),
                   "Stereo and mono key detection picked different strongest peaks");
        verifyEcho(keyedImpulse(main, 2, false, .79f, 12.f) == keyedImpulse(main, 0, false, 0.f, 12.f),
                   "The legacy input detector was affected by an enabled sidechain");
        const auto silent = keyedImpulse(main, 2, true, .79f, 24.f, false);
        verifyEcho(peak(silent[0], 0, int(silent[0].size())) == 0.f &&
                       peak(silent[1], 0, int(silent[1].size())) == 0.f, "The key leaked into the delay audio path");
        for (int c = 0; c < main; ++c)
            verifyEcho(peak(ducked[size_t(c)], 5999, 6800) > 0.f &&
                           peak(ducked[size_t(c)], 5999, 6800) < .17f * peak(open[size_t(c)], 5999, 6800),
                       "External ducking did not attenuate the wet echo and its diffusion");
    }

    auto legacy = devices::makeEcho();
    legacy->setCurrentProgram(3);
    MemoryBlock state;
    legacy->getStateInformation(state);
    auto saved = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    saved.removeChild(saved.getChildWithProperty("id", "duckSource"), nullptr);
    saved.removeChild(saved.getChildWithProperty("id", "duckAttackMs"), nullptr);
    saved.removeChild(saved.getChildWithProperty("id", "bassMonoHz"), nullptr);
    AudioProcessor::copyXmlToBinary(*saved.createXml(), state);
    auto restored = devices::makeEcho();
    adjust(*restored, "duckSource", 1.f);
    adjust(*restored, "duckAttackMs", 77.f);
    adjust(*restored, "bassMonoHz", 170.f);
    restored->setStateInformation(state.getData(), int(state.getSize()));
    restored->getStateInformation(state);
    saved = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    verifyEcho(float(saved.getChildWithProperty("id", "duckSource").getProperty("value")) == 0.f &&
                   float(saved.getChildWithProperty("id", "duckAttackMs").getProperty("value")) == 6.f &&
                   float(saved.getChildWithProperty("id", "bassMonoHz").getProperty("value")) == 0.f &&
                   restored->getCurrentProgram() == 3 && restored->getNumPrograms() == 5,
               "An archived program changed the default ducking or Bass mono setting");

    const auto heldPrint = [](bool keyed, bool dry) {
        auto effect = devices::makeEcho();
        setKeyLayout(*effect, 1, 2);
        selectDualMilliseconds(*effect);
        adjust(*effect, "duckSource", 1.f);
        adjust(*effect, "ducking", keyed ? 24.f : 0.f);
        adjust(*effect, "duckAttackMs", 1.6f);
        adjust(*effect, "diffusion", 68.f);
        if (dry) adjust(*effect, "mix", 0.f);
        effect->prepareToPlay(sampleRate, 181);
        AudioBuffer<float> audio(3, 62000);
        audio.clear();
        audio.setSample(0, 0, .6f);
        for (int i = 4200; i < 18400; ++i)
            audio.setSample(2, i, -.81f);
        processKeyedEcho(*effect, audio, 0, 2100, 181);
        adjust(*effect, "hold", 1.f);
        processKeyedEcho(*effect, audio, 2100, 26000, 181);
        adjust(*effect, "ducking", 0.f);
        processKeyedEcho(*effect, audio, 26000, audio.getNumSamples(), 181);
        return std::vector<float>(audio.getReadPointer(0), audio.getReadPointer(0) + audio.getNumSamples());
    };
    const auto bare = heldPrint(false, false), keyed = heldPrint(true, false), dry = heldPrint(true, true);
    verifyEcho(peak(keyed, 5400, 5650) < .24f * peak(bare, 5400, 5650),
               "External ducking did not act on the held wet signal");
    verifyEcho(std::equal(bare.begin() + 27000, bare.end(), keyed.begin() + 27000),
               "Ducking changed the recirculating delay or Hold state");
    verifyEcho(dry[0] == .6f && peak(dry, 1, int(dry.size())) == 0.f,
               "An external key changed the dry signal at zero mix");
}

void checkDuckAttack()
{
    constexpr int firstEcho = 6000;
    const auto render = [](bool external, float attackMs, int block, bool automated = false, float depth = 24.f)
    {
        auto echo = devices::makeEcho();
        setKeyLayout(*echo, 2, external ? 1 : 0);
        selectDiffusionImpulse(*echo, 40.f);
        adjust(*echo, "feedback", 64.f);
        adjust(*echo, "duckSource", external ? 1.f : 0.f);
        adjust(*echo, "ducking", depth);
        adjust(*echo, "duckAttackMs", attackMs);
        echo->prepareToPlay(sampleRate, block);
        AudioBuffer<float> audio(external ? 3 : 2, 22000);
        audio.clear();
        audio.setSample(0, 0, .56f);
        for (int i = firstEcho - 48; i < firstEcho + 1600; ++i)
            audio.setSample(external ? 2 : 1, i, .8f);
        if (automated)
        {
            constexpr int change = firstEcho - 96;
            processKeyedEcho(*echo, audio, 0, change, block);
            adjust(*echo, "duckAttackMs", .5f);
            processKeyedEcho(*echo, audio, change, audio.getNumSamples(), block);
        }
        else
        {
            processKeyedEcho(*echo, audio, 0, audio.getNumSamples(), block);
        }
        return std::vector<float>(audio.getReadPointer(0), audio.getReadPointer(0) + audio.getNumSamples());
    };

    for (const bool external : {false, true})
    {
        const auto fast = render(external, .5f, 173);
        const auto legacy = render(external, 6.f, 173);
        const auto slow = render(external, 80.f, 173);
        const auto moving = render(external, 80.f, 173, true);
        const auto open = render(external, 80.f, 173, false, 0.f);
        verifyEcho(moving == render(external, 80.f, 251, true),
                   "Duck attack automation changed with process partitioning");
        verifyEcho(peak(open, 0, firstEcho) == 0.f && peak(fast, 0, firstEcho) == 0.f &&
                       peak(slow, 0, firstEcho) == 0.f && fast[firstEcho] > 0.f,
                   "Duck attack changed the clock or muted the first repeat");
        verifyEcho(fast[firstEcho] < legacy[firstEcho] * .65f && legacy[firstEcho] < slow[firstEcho] * .65f &&
                       slow[firstEcho] > open[firstEcho] * .74f,
                   "Duck attack did not open up the first echo onset as attack increased");
        verifyEcho(moving[firstEcho] > fast[firstEcho] * 1.25f && moving[firstEcho] < slow[firstEcho] &&
                       std::equal(moving.begin(), moving.begin() + firstEcho - 96, slow.begin()),
                   "Duck attack automation was applied without its transition ramp");
        verifyEcho(open == render(external, .5f, 173, false, 0.f),
                   "Duck attack changed the delay when there was no ducking");
    }
}

constexpr int bassMonoOnset = 6000;

Stereo bassMonoSource()
{
    auto input = signal(42000);
    input[0][0] = .48f;
    input[1][0] = .15f;
    for (int i = 800; i < 26000; ++i)
    {
        const auto angle = i * MathConstants<double>::twoPi / sampleRate;
        const auto mid = float(.12 * std::sin(300. * angle));
        const auto side = float(.3 * std::sin(48. * angle) + .16 * std::sin(2400. * angle));
        input[0][size_t(i)] = mid + side;
        input[1][size_t(i)] = mid - side;
    }
    return input;
}

double bassMonoSideLevel(const Stereo& samples, double hz)
{
    constexpr int start = 11000, duration = 12000;
    double sinDot = 0., cosDot = 0.;
    for (int i = start; i < start + duration; ++i)
    {
        const auto angle = i * hz * MathConstants<double>::twoPi / sampleRate;
        const auto side = (double(samples[0][size_t(i)]) - samples[1][size_t(i)]) * .5;
        sinDot += side * std::sin(angle);
        cosDot += side * std::cos(angle);
    }
    return 2. * std::hypot(sinDot, cosDot) / duration;
}

void checkBassMono()
{
    const auto render = [](float cutoff, int block, bool mono = false, bool dry = false) {
        auto echo = devices::makeEcho();
        setKeyLayout(*echo, mono ? 1 : 2, 0);
        selectDiffusionImpulse(*echo, 68.f);
        adjust(*echo, "lowCut", 20.f);
        adjust(*echo, "bassMonoHz", cutoff);
        if (dry) adjust(*echo, "mix", 0.f);
        echo->prepareToPlay(sampleRate, block);
        auto print = bassMonoSource();
        float* channels[]{print[0].data(), print[1].data()};
        AudioBuffer<float> audio(channels, mono ? 1 : 2, int(print[0].size()));
        processKeyedEcho(*echo, audio, 0, audio.getNumSamples(), block);
        return print;
    };
    const auto wide = render(0.f, 173), centred = render(160.f, 251);
    for (size_t c = 0; c < centred.size(); ++c)
        verifyEcho(peak(centred[c], 0, bassMonoOnset) == 0.f && std::abs(centred[c][bassMonoOnset]) > .04f,
                   "Bass mono moved the first repeat");
    auto midResidual = 0.f;
    for (size_t i = 0; i < wide[0].size(); ++i)
        midResidual = std::max(midResidual, std::abs((wide[0][i] + wide[1][i]) - (centred[0][i] + centred[1][i])));
    verifyEcho(midResidual < 2.e-7f, "Bass mono changed the wet Mid or clock");
    const auto lowRatio = bassMonoSideLevel(centred, 48.) / bassMonoSideLevel(wide, 48.);
    const auto highRatio = bassMonoSideLevel(centred, 2400.) / bassMonoSideLevel(wide, 2400.);
    verifyEcho(lowRatio < .12 && highRatio > .98 && highRatio < 1.02,
               "Bass mono did not center the wet lows while preserving high stereo content");
    verifyEcho(render(400.f, 197, true) == render(0.f, 173, true) && render(400.f, 197, false, true) == bassMonoSource(),
               "Bass mono changed the mono layout or dry output");

    const auto held = [](bool moving, int block) {
        auto echo = devices::makeEcho();
        selectDiffusionImpulse(*echo, 68.f);
        adjust(*echo, "feedback", 64.f);
        adjust(*echo, "lowCut", 20.f);
        echo->prepareToPlay(sampleRate, block);
        auto print = bassMonoSource();
        processEcho(*echo, print, 0, 13200, block);
        adjust(*echo, "hold", 1.f);
        processEcho(*echo, print, 13200, 16000, block);
        if (moving) adjust(*echo, "bassMonoHz", 160.f);
        processEcho(*echo, print, 16000, 24000, block);
        if (moving) adjust(*echo, "bassMonoHz", 380.f);
        processEcho(*echo, print, 24000, 30000, block);
        adjust(*echo, "bassMonoHz", 0.f);
        processEcho(*echo, print, 30000, int(print[0].size()), block);
        return print;
    };
    const auto heldWide = held(false, 173), heldMoving = held(true, 173);
    verifyEcho(heldMoving == held(true, 251), "Bass mono cutoff or bypass ramp depends on block size");
    verifyEcho(std::abs(heldWide[0][16000] - heldMoving[0][16000]) < .002f && heldWide != heldMoving,
               "Bass mono did not fade into the held tail");
    for (size_t c = 0; c < heldWide.size(); ++c)
        verifyEcho(std::equal(heldWide[c].begin() + 30900, heldWide[c].end(), heldMoving[c].begin() + 30900),
                   "Bass mono changed Hold feedback or did not return to the exact Off path");
}

void stereoFeedbackSetup(AudioProcessor& echo, bool dual, float balance, float spread)
{
    adjust(echo, "sync", 0.f);
    adjust(echo, "timeMs", 125.f);
    adjust(echo, "dualClock", dual ? 1.f : 0.f);
    adjust(echo, "dualFree", 1.f);
    adjust(echo, "leftTimeMs", 125.f);
    adjust(echo, "rightTimeMs", 125.f);
    adjust(echo, "crossfeed", 100.f);
    adjust(echo, "pingPong", 1.f);
    adjust(echo, "feedback", 70.f);
    adjust(echo, "lowCut", 30.f);
    adjust(echo, "highCut", 3000.f);
    adjust(echo, "width", 100.f);
    adjust(echo, "mix", 100.f);
    adjust(echo, "ducking", 0.f);
    adjust(echo, "feedbackBalance", balance);
    adjust(echo, "feedbackToneSpread", spread);
}

void checkStereoFeedback()
{
    constexpr int delay = 6000;
    const auto impulse = [](bool dual, float balance, int block) {
        auto echo = devices::makeEcho();
        stereoFeedbackSetup(*echo, dual, balance, 0.f);
        echo->prepareToPlay(sampleRate, block);
        auto audio = signal(28000);
        audio[0][0] = .6f;
        processEcho(*echo, audio, 0, int(audio[0].size()), block);
        return audio;
    };
    for (bool dual : {false, true})
    {
        const auto neutral = impulse(dual, 0.f, 167), right = impulse(dual, 75.f, 197);
        const auto left = impulse(dual, -75.f, 251);
        for (size_t channel = 0; channel < 2; ++channel)
        {
            const auto end = neutral[channel].begin() + 2 * delay;
            verifyEcho(std::equal(neutral[channel].begin(), end, right[channel].begin()) &&
                           std::equal(neutral[channel].begin(), end, left[channel].begin()),
                       "Feedback balance changed the first repeat");
        }
        verifyEcho(right == impulse(dual, 75.f, 113) && right[1][2*delay] == neutral[1][2*delay] &&
                       std::abs(left[1][2*delay] - .25f * neutral[1][2*delay]) < 1.e-7f &&
                       std::abs(right[0][3*delay] - .25f * neutral[0][3*delay]) < 1.e-7f &&
                       neutral[0][3*delay] > .003f,
                   "Feedback balance moved a clock, boosted a favored side, or missed the opposite hop");
    }

    const auto tone = [](double hz, float spread) {
        auto echo = devices::makeEcho();
        stereoFeedbackSetup(*echo, false, 0.f, spread);
        adjust(*echo, "pingPong", 0.f);
        adjust(*echo, "feedback", 0.f);
        echo->prepareToPlay(sampleRate, 173);
        auto input = signal(28000);
        for (size_t i = 0; i < input[0].size(); ++i)
            input[0][i] = input[1][i] = float(.25 * std::sin(i * hz * MathConstants<double>::twoPi / sampleRate));
        processEcho(*echo, input, 0, int(input[0].size()), 173);
        std::array<double, 2> energy{};
        for (size_t c = 0; c < 2; ++c)
            for (int i = delay + 4000; i < int(input[c].size()); ++i)
                energy[c] += double(input[c][size_t(i)]) * input[c][size_t(i)];
        return energy;
    };
    const auto baseline = tone(5200., 0.f), brightRight = tone(5200., 100.f), brightLeft = tone(5200., -100.f);
    const auto low = tone(130., 100.f);
    verifyEcho(baseline[0] == baseline[1] && brightRight[0] == brightLeft[1] && brightRight[1] == brightLeft[0] &&
                   brightRight[1] > 1.8 * baseline[1] && brightRight[0] < .45 * baseline[0] &&
                   low[1] > .98 * low[0] && low[1] < 1.04 * low[0],
               "Tone spread did not mirror each high cut while preserving the low end");

    const auto moving = [](bool automate, bool held, int block) {
        auto echo = devices::makeEcho();
        stereoFeedbackSetup(*echo, false, 0.f, 0.f);
        adjust(*echo, "feedback", 92.f);
        echo->prepareToPlay(sampleRate, block);
        auto audio = bassMonoSource();
        processEcho(*echo, audio, 0, 9000, block);
        if (held) adjust(*echo, "hold", 1.f);
        processEcho(*echo, audio, 9000, 14000, block);
        if (automate)
        {
            adjust(*echo, "feedbackBalance", 98.f);
            if (!held) adjust(*echo, "feedbackToneSpread", 100.f);
        }
        processEcho(*echo, audio, 14000, 26000, block);
        if (automate)
        {
            adjust(*echo, "feedbackBalance", -100.f);
            if (!held) adjust(*echo, "feedbackToneSpread", -100.f);
        }
        processEcho(*echo, audio, 26000, int(audio[0].size()), block);
        return audio;
    };
    const auto automated = moving(true, false, 167), still = moving(false, false, 167);
    verifyEcho(automated != still && automated == moving(true, false, 251) &&
                   std::abs(automated[0][14000] - still[0][14000]) < .002f &&
                   peak(automated[0], 0, int(automated[0].size())) < 1.f &&
                   peak(automated[1], 0, int(automated[1].size())) < 1.f,
               "Stereo feedback automation stepped, became unstable, or changed with block size");
    verifyEcho(moving(true, true, 167) == moving(false, true, 251),
               "Balance affected the captured Hold loop");

    const auto monoOrDry = [](float balance, float spread, bool mono) {
        auto echo = devices::makeEcho();
        setKeyLayout(*echo, mono ? 1 : 2, 0);
        stereoFeedbackSetup(*echo, true, balance, spread);
        if (!mono) adjust(*echo, "mix", 0.f);
        echo->prepareToPlay(sampleRate, 173);
        auto print = bassMonoSource();
        float* channels[]{print[0].data(), print[1].data()};
        AudioBuffer<float> audio(channels, mono ? 1 : 2, int(print[0].size()));
        processKeyedEcho(*echo, audio, 0, audio.getNumSamples(), 173);
        return print;
    };
    verifyEcho(monoOrDry(80.f, -95.f, true) == monoOrDry(0.f, 0.f, true) &&
                   monoOrDry(95.f, -60.f, false) == bassMonoSource(),
               "Stereo feedback changed a mono layout or the dry path");

    auto echo = devices::makeEcho();
    stereoFeedbackSetup(*echo, false, 79.f, -65.f);
    const auto& parameters = echo->getParameters();
    verifyEcho(parameters.size() >= 27 && echo->getNumPrograms() == 5, "Stereo feedback controls are missing");
    constexpr std::array newIds{"feedbackBalance", "feedbackToneSpread"};
    for (size_t i = 0; i < newIds.size(); ++i)
    {
        const auto* param = dynamic_cast<const RangedAudioParameter*>(parameters[int(25 + i)]);
        verifyEcho(param && param->getParameterID() == newIds[i] && param->isAutomatable() &&
                       std::abs(param->convertFrom0to1(0.f) + 100.f) < .0001f &&
                       std::abs(param->convertFrom0to1(1.f) - 100.f) < .0001f &&
                       std::abs(param->convertFrom0to1(param->getDefaultValue())) < .0001f &&
                       param->getVersionHint() == 11,
                   "The stereo feedback automation range or order changed");
    }
    MemoryBlock state;
    echo->getStateInformation(state);
    auto recall = devices::makeEcho();
    recall->setStateInformation(state.getData(), int(state.getSize()));
    MemoryBlock recalled;
    recall->getStateInformation(recalled);
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    const auto restored = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(recalled.getData(), int(recalled.getSize())));
    for (auto id : newIds)
    {
        const auto original = old.getChildWithProperty("id", id);
        verifyEcho(original.getProperty("value") == restored.getChildWithProperty("id", id).getProperty("value"),
                   "An active stereo feedback setting was lost on recall");
        old.removeChild(original, nullptr);
    }
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    recall->setStateInformation(state.getData(), int(state.getSize()));
    for (size_t i = 0; i < newIds.size(); ++i)
        verifyEcho(std::abs(recall->getParameters()[int(25 + i)]->getValue() - .5f) < 1.e-6f,
                   "An archived patch inherited the previous stereo feedback controls");
}
void hostBypassContinuity()
{
    constexpr int frames = 50000, entering = 17000, resuming = 33800, fade = 576;
    auto dry = signal(frames);
    for (int i = 0; i < frames; ++i)
    {
        dry[0][size_t(i)] = .29f * std::sin(.031f * i + .37f) + .12f * std::sin(.059f * i);
        dry[1][size_t(i)] = .26f * std::cos(.039f * i) + .15f * std::sin(.094f * i);
    }
    const auto render = [&](int bypassStart, int hop) {
        auto echo = devices::makeEcho();
        adjust(*echo, "dualClock", 1.f);
        adjust(*echo, "dualFree", 1.f);
        adjust(*echo, "leftTimeMs", 105.f);
        adjust(*echo, "rightTimeMs", 163.f);
        adjust(*echo, "crossfeed", 87.f);
        adjust(*echo, "feedback", 64.f);
        adjust(*echo, "ducking", 0.f);
        adjust(*echo, "diffusion", 24.f);
        adjust(*echo, "mix", 82.f);
        echo->prepareToPlay(sampleRate, hop);
        auto output = dry;
        MidiBuffer none;
        for (int at = 0; at < frames;)
        {
            const bool bypass = at >= bypassStart && at < resuming;
            const auto next = at < bypassStart ? bypassStart : at < resuming ? resuming : frames;
            const int count = std::min(hop, std::min(next, frames) - at);
            float* planes[]{output[0].data() + at, output[1].data() + at};
            AudioBuffer<float> block(planes, 2, count);
            if (bypass) echo->processBlockBypassed(block, none);
            else echo->processBlock(block, none);
            at += count;
        }
        return output;
    };
    const auto wet = render(frames, 173);
    const auto switched = render(entering, 173);
    const auto initiallyBypassed = render(0, 173);
    verifyEcho(switched == render(entering, 251), "Echo host bypass changed with callback length");
    float seamEnergy = 0.f;
    for (size_t c = 0; c < dry.size(); ++c)
        for (int i = 0; i < frames; ++i)
        {
            const float active = i < entering ? 1.f :
                i < resuming ? std::max(0.f, 1.f - float(i - entering + 1) / fade) :
                               std::min(1.f, float(i - resuming + 1) / fade);
            const auto direct = dry[c][size_t(i)], mixed = wet[c][size_t(i)];
            const auto expected = direct + active * (mixed - direct);
            const auto output = switched[c][size_t(i)];
            if (i == entering || i == resuming)
                seamEnergy = std::max(seamEnergy, std::abs(mixed - direct));
            verifyEcho(std::abs(output - expected) < .000002f, "Echo host bypass did not fade the continuous repeat");
            if (active == 0.f || active == 1.f)
                verifyEcho(output == (active == 0.f ? direct : mixed), "Echo changed the settled dry or resumed signal");
            if (i < resuming || i >= resuming + fade)
                verifyEcho(initiallyBypassed[c][size_t(i)] == (i < resuming ? direct : mixed),
                           "Starting Echo bypassed leaked wet audio or discarded the delay history");
        }
    verifyEcho(seamEnergy > .07f, "The Echo bypass fixture failed to exercise an audible seam");
}
} // namespace

void checkEchoDelay()
{
    hostBypassContinuity();
    // The host can ask before the first audio block, including immediately after recall.
    auto longThrow = devices::makeEcho();
    adjust(*longThrow, "dualClock", 1.f);
    adjust(*longThrow, "dualFree", 1.f);
    adjust(*longThrow, "leftTimeMs", 95.f);
    adjust(*longThrow, "rightTimeMs", 1900.f);
    adjust(*longThrow, "feedback", 0.f);
    MemoryBlock savedTail;
    longThrow->getStateInformation(savedTail);
    auto loadedThrow = devices::makeEcho();
    loadedThrow->setStateInformation(savedTail.getData(), int(savedTail.getSize()));
    const auto reports = [&](double expected, const char* message) {
        verifyEcho(std::abs(loadedThrow->getTailLengthSeconds() - expected) < .00001, message);
    };
    reports(3.8, "Restored dual-free Echo understated its tail before preparing");
    loadedThrow->prepareToPlay(sampleRate, 144);
    reports(3.8, "Preparing Echo discarded its restored tail estimate");
    auto scratch = signal(3000);
    processEcho(*loadedThrow, scratch, 0, 240, 120);
    adjust(*loadedThrow, "rightTimeMs", 110.f);
    reports(3.8, "A shorter request dropped an active long Echo head before fading it");
    processEcho(*loadedThrow, scratch, 240, 480, 120);
    reports(3.8, "Echo stopped reporting the long head during its fade");
    processEcho(*loadedThrow, scratch, 480, 2520, 120);
    reports(.22, "Echo retained a stale estimate after the old head finished fading");
    adjust(*loadedThrow, "leftTimeMs", 2300.f);
    reports(4.6, "A longer Echo request did not expand the tail before its next callback");
    processEcho(*loadedThrow, scratch, 2520, 3000, 120);
    adjust(*loadedThrow, "leftTimeMs", 85.f);
    loadedThrow->reset();
    reports(.22, "Echo reset retained a cleared delay head");

    const auto bounce = tempoBounce(120., 257);
    verifyEcho(bounce == tempoBounce(120., 143), "Echo changed when the host partitioned its process blocks");
    verifyEcho(peak(bounce[0], 0, 18000) == 0.f && peak(bounce[0], 18000, 18064) > .1f &&
                   peak(bounce[1], 0, 36000) == 0.f && peak(bounce[1], 36000, 36064) > .04f &&
                   peak(bounce[0], 54000, 54064) > .012f,
               "Echo did not follow dotted-eighth tempo or alternate its stereo feedback");
    const auto slower = tempoBounce(90., 191);
    verifyEcho(peak(slower[0], 0, 24000) == 0.f && peak(slower[0], 24000, 24064) > .1f,
               "The delay did not follow a different host tempo");
    auto monoEcho = devices::makeEcho();
    auto monoLayout = monoEcho->getBusesLayout();
    monoLayout.inputBuses.set(0, AudioChannelSet::mono());
    monoLayout.outputBuses.set(0, AudioChannelSet::mono());
    verifyEcho(monoEcho->setBusesLayout(monoLayout), "Echo did not negotiate a mono insert");
    adjust(*monoEcho, "sync", 0);
    adjust(*monoEcho, "timeMs", 100);
    adjust(*monoEcho, "mix", 100);
    adjust(*monoEcho, "ducking", 0);
    monoEcho->prepareToPlay(sampleRate, 5500);
    AudioBuffer<float> mono(1, 5500);
    mono.clear();
    mono.setSample(0, 0, .5f);
    MidiBuffer none;
    monoEcho->processBlock(mono, none);
    verifyEcho(mono.getMagnitude(0, 0, 4800) == 0.f && mono.getMagnitude(0, 4800, 64) > .1f,
               "Echo lost its repeat in a mono insert");
    verifyEcho(toneEnergy(8400.) < toneEnergy(400.) * .16 && toneEnergy(35.) < toneEnergy(400.) * .32,
               "The feedback band did not reject low and high out-of-band content");
    const float open = duckedBump(0.f), ducked = duckedBump(24.f);
    verifyEcho(open > .1f && ducked > 0.f && ducked < open * .17f,
               "The linked dry detector did not leave room for the new phrase");

    auto original = devices::makeEcho();
    original->setCurrentProgram(3);
    adjust(*original, "feedback", 61.f);
    MemoryBlock state;
    original->getStateInformation(state);
    auto recalled = devices::makeEcho();
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    verifyEcho(recalled->getCurrentProgram() == 3 && recalled->getProgramName(3) == "Tape slap",
               "Echo preset identity did not recall");
    original->prepareToPlay(sampleRate, 128);
    recalled->prepareToPlay(sampleRate, 211);
    auto dry = signal(52000);
    for (int i = 0; i < int(dry[0].size()); ++i)
    {
        dry[0][size_t(i)] = float(.05 * std::sin(i * 321. * MathConstants<double>::twoPi / sampleRate));
        dry[1][size_t(i)] = -dry[0][size_t(i)] * .6f;
    }
    auto replay = dry;
    processEcho(*original, dry, 0, int(dry[0].size()), 128);
    processEcho(*recalled, replay, 0, int(replay[0].size()), 211);
    verifyEcho(replay == dry, "The same saved echo state did not recall sample for sample");

    auto transition = signal(88000);
    for (int i = 0; i < int(transition[0].size()); ++i)
        transition[0][size_t(i)] = transition[1][size_t(i)] = float(.08 * std::sin(i * 221. * MathConstants<double>::twoPi / sampleRate));
    recalled->reset();
    adjust(*recalled, "mix", 100);
    adjust(*recalled, "feedback", 92);
    processEcho(*recalled, transition, 0, 48000, 139);
    adjust(*recalled, "timeMs", 73);
    processEcho(*recalled, transition, 48000, int(transition[0].size()), 113);
    auto jump = 0.f;
    for (int i = 47999; i < 50000; ++i)
        jump = std::max(jump, std::abs(transition[0][size_t(i+1)] - transition[0][size_t(i)]));
    verifyEcho(std::all_of(transition[0].begin(), transition[0].end(), [](float sample){ return std::isfinite(sample); }) &&
                   peak(transition[0], 0, int(transition[0].size())) < 1.5f && jump < .025f,
               "Delay-time changes created a click or an unstable repeat at the feedback limit");
    checkDualEcho();
    checkDualMilliseconds();
    checkGrooveSwing();
    checkHold();
    checkHoldDecay();
    checkFeedbackDecay();
    checkFeedbackLowPass();
    checkFeedbackHighPass();
    checkPingPongStereoFeed();
    checkFirstSide();
    checkDiffusion();
    checkDiffusionMotion();
    checkDiffusionMotionReopen();
    checkExternalDucking();
    checkKeyLowPass();
    checkDuckAttack();
    checkBassMono();
    checkStereoFeedback();
}
} // namespace studio
