#include "../Plugins/MotionEffects.h"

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
using Kind = devices::MotionEffectKind;
using Stereo = std::vector<std::array<float, 2>>;
constexpr int rate = 48000;

struct HostClock final : AudioPlayHead
{
    explicit HostClock(double bpm = 120., double perBeat = 0.) : firstBpm(bpm), slope(perBeat) {}
    Optional<PositionInfo> getPosition() const override { return position; }
    void update(size_t frame)
    {
        const auto seconds = double(frame) / rate;
        const auto ramp = seconds * slope / 60.;
        const auto beat = slope == 0. ? seconds * firstBpm / 60. : firstBpm * std::expm1(ramp) / slope;
        const auto ppq = beat + offset + (frame >= jumpAt ? 47.371 : 0.) - (frame >= loopAt ? 16.711 : 0.);
        const auto period = 4. * meter / denominator;
        position.setTimeInSamples(int64_t(frame));
        position.setBpm(firstBpm * std::exp(ramp));
        position.setTimeSignature(TimeSignature{meter, denominator});
        position.setPpqPosition(hasGrid ? Optional<double>{ppq} : Optional<double>{});
        position.setPpqPositionOfLastBarStart(barOrigin + period * std::floor((ppq - barOrigin) / period));
        position.setIsPlaying(frame < pausedFrom || frame >= pausedTo);
    }
    PositionInfo position;
    double firstBpm, slope, offset = 0., barOrigin = 0.;
    size_t jumpAt = std::numeric_limits<size_t>::max(), loopAt = jumpAt, pausedFrom = jumpAt, pausedTo = jumpAt;
    int meter = 4, denominator = 4;
    bool hasGrid = true;
};

void verify(bool condition, const char* reason)
{
    if (!condition) throw std::runtime_error(reason);
}
void set(AudioProcessor& fx, const char* id, float value)
{
    for (auto* parameter : fx.getParameters())
        if (auto* found = dynamic_cast<RangedAudioParameter*>(parameter); found && found->getParameterID() == id)
        {
            found->setValueNotifyingHost(found->convertTo0to1(value));
            return;
        }
    throw std::runtime_error((String("Missing creative effect parameter ") + id).toStdString());
}
Stereo render(AudioProcessor& fx, const Stereo& input, std::initializer_list<int> blocks,
              HostClock* clock = nullptr, int channels = 2, double sampleRate = rate, bool bypass = false)
{
    fx.setPlayHead(clock);
    fx.setRateAndBufferSizeDetails(sampleRate, 512);
    fx.prepareToPlay(sampleRate, 512);
    Stereo output(input.size());
    MidiBuffer midi;
    size_t index = 0;
    for (size_t start = 0; start < input.size();)
    {
        const auto length = int(std::min(input.size() - start, size_t(blocks.begin()[index++ % blocks.size()])));
        AudioBuffer<float> buffer(channels, length);
        if (clock) clock->update(start);
        for (int i = 0; i < length; ++i)
            for (int ch = 0; ch < channels; ++ch) buffer.setSample(ch, i, input[start + size_t(i)][size_t(ch)]);
        if (bypass) fx.processBlockBypassed(buffer, midi);
        else fx.processBlock(buffer, midi);
        for (int i = 0; i < length; ++i)
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto x = buffer.getSample(ch, i);
                verify(std::isfinite(x) && std::abs(x) < 5.f, "effect returned an invalid sample");
                output[start + size_t(i)][size_t(ch)] = x;
            }
        start += size_t(length);
    }
    fx.releaseResources();
    fx.setPlayHead(nullptr);
    return output;
}

double difference(const Stereo& reference, const Stereo& candidate, size_t start)
{
    double peak = 0.;
    for (auto i = start; i < reference.size(); ++i)
        for (size_t channel = 0; channel < 2; ++channel)
            peak = std::max(peak, std::abs(double(reference[i][channel]) - candidate[i][channel]));
    return peak;
}

void bypassContinuity(Kind kind)
{
    auto effect = devices::makeMotionEffect(kind);
    set(*effect, "mix", 100.f);
    Stereo input(rate);
    constexpr int bypass = 12000, resume = 42000, fade = 576;
    for (int i = 0; i < bypass; ++i)
        input[size_t(i)] = {float(.4 * std::cos(i * .022)), float(.35 * std::sin(i * .039))};
    const auto reference = render(*effect, input, {137});
    effect->prepareToPlay(rate, 256);
    MidiBuffer midi;
    bool tail = false;
    for (int at = 0; at < rate;)
    {
        const auto end = at < bypass ? bypass : at < resume ? resume : rate;
        const auto count = std::min(137, end - at);
        AudioBuffer<float> block(2, count);
        for (int i = 0; i < count; ++i)
            for (int c : {0, 1}) block.setSample(c, i, input[size_t(at + i)][size_t(c)]);
        if (at >= bypass && at < resume) effect->processBlockBypassed(block, midi);
        else effect->processBlock(block, midi);
        for (int i = 0; i < count; ++i)
        {
            const auto frame = at + i;
            const auto active = frame < bypass ? 1.f : frame < resume ? std::max(0.f, 1.f - float(frame - bypass + 1) / fade)
                                                                     : std::min(1.f, float(frame - resume + 1) / fade);
            for (size_t c : {0u, 1u})
            {
                const auto dry = input[size_t(frame)][c], wet = reference[size_t(frame)][c];
                if (frame >= bypass && frame < bypass + fade && std::abs(wet) > .02f) tail = true;
                const auto expected = dry + active * (wet - dry);
                verify(std::abs(block.getSample(int(c), i) - expected) < 8.e-6f,
                       "Host bypass is discontinuous or replays old effect history");
            }
        }
        at += count;
    }
    verify(tail, "A silent bypass fixture could not test the wet transition");
    effect->releaseResources();
}

void noteClock(Kind kind, const Stereo& programme)
{
    auto effect = devices::makeMotionEffect(kind);
    const bool chorus = kind == Kind::chorus;
    const auto division = chorus ? 10 : 8;
    verify(effect->getProgramName(4) == (chorus ? "Half-note sway" : "Quarter relay"), "tempo preset order changed");
    auto* sync = dynamic_cast<AudioParameterChoice*>(effect->getParameters()[8]);
    auto* alternate = dynamic_cast<AudioParameterBool*>(effect->getParameters()[9]);
    auto* lock = dynamic_cast<AudioParameterBool*>(effect->getParameters()[10]);
    verify(sync && sync->getParameterID() == "syncDivision" && sync->getVersionHint() == 2 &&
               alternate && alternate->getParameterID() == "stereoAlternate" && alternate->getVersionHint() == 2 &&
               lock && lock->getParameterID() == "phaseLock" && lock->getVersionHint() == 3 && !lock->get(),
           "new host IDs are absent or moved");
    effect->setCurrentProgram(4);
    verify(sync->getIndex() == division && alternate->get(), "factory tempo preset has wrong timing");
    MemoryBlock state;
    effect->getStateInformation(state);
    auto recalled = devices::makeMotionEffect(kind);
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    HostClock host;
    const auto preset = render(*effect, programme, {256}, &host);
    verify(recalled->getCurrentProgram() == 4 && preset == render(*recalled, programme, {7, 131, 5, 389}, &host),
           "tempo preset recall or fixed-tempo partition changed PCM");
    AudioProcessor::setTypeOfNextNewPlugin(AudioProcessor::wrapperType_VST3);
    auto vstProcessor = devices::makeMotionEffect(kind);
    AudioProcessor::setTypeOfNextNewPlugin(AudioProcessor::wrapperType_Undefined);
    vstProcessor->setStateInformation(state.getData(), int(state.getSize()));
    verify(vstProcessor->getNumPrograms() == 4 && vstProcessor->getProgramName(4).isEmpty() &&
               preset == render(*vstProcessor, programme, {127, 26}, &host),
           "legacy VST3 Program mapping or imported tempo preset changed");
    MemoryBlock wrappedState;
    vstProcessor->getStateInformation(wrappedState);
    recalled->setStateInformation(wrappedState.getData(), int(wrappedState.getSize()));
    verify(recalled->getCurrentProgram() == 4, "VST3 failed to serialize the fifth factory entry");

    set(*effect, "mix", 100.f);
    if (!chorus) set(*effect, "feedback", 0.f);
    for (const auto bpm : {120., 150.})
    {
        HostClock tempo(bpm);
        const auto played = render(*effect, programme, {1, 31, 413, 9}, &tempo);
        const auto period = size_t(std::llround(60. * rate / bpm * (chorus ? 2. : 1.)));
        const auto half = period / 2;
        double offset = 0., stereo = 0.;
        for (auto i = period + 1200; i < period + 13200; ++i)
        {
            offset = std::max(offset, std::abs(double(played[i][0]) - played[i + half][1]));
            stereo = std::max(stereo, std::abs(double(played[i][0]) - played[i][1]));
        }
        verify(offset < 2.e-5 && stereo > .05, "stereo sweeps did not exchange channels at a half note cycle");
    }
    set(*effect, "syncDivision", 11.f);
    HostClock odd;
    odd.meter = 3;
    const auto waltz = render(*effect, programme, {61, 372}, &odd);
    double barError = 0.;
    for (size_t i = 28000; i < 35000; ++i)
        barError = std::max(barError, std::abs(double(waltz[i][0]) - waltz[i + 36000][1]));
    verify(barError < 2.e-5, "bar division did not follow 3/4 host meter");

    set(*effect, "syncDivision", float(division));
    const auto fallback = render(*effect, programme, {59, 257});
    verify(fallback == render(*effect, programme, {64}, &host), "missing host clock did not fall back to 120 BPM");
    HostClock discontinuous;
    discontinuous.jumpAt = 64 * 310;
    discontinuous.pausedFrom = 64 * 630;
    discontinuous.pausedTo = 64 * 780;
    verify(fallback == render(*effect, programme, {64}, &discontinuous),
           "seek, pause or resume jumped the modulation phase");

    HostClock ramp(91., 12.);
    const auto irregular = render(*effect, programme, {1, 91, 6, 331}, &ramp);
    const auto regular = render(*effect, programme, {128}, &ramp);
    verify(difference(irregular, regular, 2500) < .001 && difference(irregular, fallback, 29000) > .1,
           "the sweep failed to follow the conductor ramp consistently across blocks");

    auto earlier = devices::makeMotionEffect(kind);
    earlier->setCurrentProgram(2);
    earlier->getStateInformation(state);
    auto oldTree = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (const auto* id : {"syncDivision", "stereoAlternate", "phaseLock"})
        oldTree.removeChild(oldTree.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*oldTree.createXml(), state);
    set(*effect, "phaseLock", 1.f);
    effect->setStateInformation(state.getData(), int(state.getSize()));
    verify(sync->getIndex() == 0 && !alternate->get() && !lock->get() &&
               render(*earlier, programme, {128}) == render(*effect, programme, {1, 63, 157}, &ramp),
           "an older project inherited sync or stereo alternation");
}

void phaseClock(Kind kind,const Stereo& programme)
{
    auto effect = devices::makeMotionEffect(kind);
    effect->setCurrentProgram(4);
    set(*effect, "syncDivision", 8.f);
    set(*effect, "phaseLock", 1.f);
    set(*effect, "mix", 100.f);
    if (kind == Kind::flanger) set(*effect, "feedback", 0.f);

    MemoryBlock stored;
    effect->getStateInformation(stored);
    auto restored = devices::makeMotionEffect(kind);
    restored->setStateInformation(stored.getData(), int(stored.getSize()));
    HostClock beat;
    beat.offset = 3.3127;
    const auto straight = render(*effect, programme, {128}, &beat);
    const auto fragmented = render(*restored, programme, {13, 41, 301, 7}, &beat);
    verify(difference(straight, fragmented, 0) < .00015,
           "Phase Lock recall or steady phase changed with callback partition");
    effect->setCurrentProgram(4);
    verify(!dynamic_cast<AudioParameterBool*>(effect->getParameters()[10])->get(),
           "A factory preset inherited Phase Lock");
    effect->setStateInformation(stored.getData(), int(stored.getSize()));
    HostClock origin;
    const auto fromZero = render(*effect, programme, {128}, &origin);
    verify(difference(straight, fromZero, 1500) > .1, "Phase Lock ignored a nonzero start PPQ");

    HostClock jumped;
    jumped.offset = beat.offset;
    jumped.jumpAt = 40960;
    const auto afterSeek = render(*effect, programme, {128}, &jumped);
    HostClock future;
    future.offset = beat.offset + 47.371;
    const auto fromFuture = render(*effect, programme, {128}, &future);
    verify(std::abs(afterSeek[jumped.jumpAt][0] - straight[jumped.jumpAt][0]) < .00015f,
           "A locked transport seek jumped on the transition sample");
    verify(difference(afterSeek, fromFuture, jumped.jumpAt + 6500) < .00015,
           "A locked seek failed to converge to the new PPQ");

    jumped.loopAt = jumped.jumpAt + 512;
    const auto repeated = render(*effect, programme, {128}, &jumped);
    future.offset -= 16.711;
    const auto looped = render(*effect, programme, {128}, &future);
    verify(std::abs(repeated[jumped.loopAt][0] - afterSeek[jumped.loopAt][0]) < .00015f,
           "A second seek interrupted an active delay crossfade");
    verify(difference(repeated, looped, jumped.loopAt + 6500) < .00015,
           "A backward loop did not converge to its musical phase");

    HostClock ramp(91., 12.);
    ramp.offset = beat.offset;
    const auto ramps = render(*effect, programme, {128}, &ramp);
    verify(difference(ramps, render(*effect, programme, {1, 97, 317}, &ramp), 2500) < .001,
           "Locked phase drifted with different host partitions of a tempo ramp");

    HostClock missing;
    missing.hasGrid = false;
    const auto noClock = render(*effect, programme, {128}, &missing);
    missing.hasGrid = true;
    missing.offset = 21.65;
    missing.pausedFrom = 0;
    verify(noClock == fromZero && noClock == render(*effect, programme, {131, 18}, &missing),
           "Missing or stopped transport did not fall back to tempo-only modulation");

    set(*effect, "syncDivision", 11.f);
    HostClock odd, relative;
    odd.meter = relative.meter = 7;
    odd.denominator = relative.denominator = 8;
    odd.barOrigin = 5.25;
    odd.offset = 5.72;
    relative.offset = odd.offset - odd.barOrigin;
    const auto inBar = render(*effect, programme, {231, 49}, &odd);
    verify(difference(inBar, render(*effect, programme, {128}, &relative), 0) < .00015,
           "1 bar Phase Lock ignored the downbeat anchor or the 7/8 meter");

    set(*effect, "syncDivision", 0.f);
    const auto lockedFree = render(*effect, programme, {128}, &odd);
    set(*effect, "phaseLock", 0.f);
    verify(lockedFree == render(*effect, programme, {17, 307}, &beat),
           "Phase Lock affected Free rate");
}

void stereoPhase(Kind kind, const Stereo& programme)
{
    auto effect = devices::makeMotionEffect(kind);
    verify(effect->getParameters().size() == (kind == Kind::chorus ? 16 : 14),
           "The motion-effect parameter bank changed unexpectedly");
    auto* offset = dynamic_cast<AudioParameterFloat*>(effect->getParameters()[11]);
    verify(offset && offset->getParameterID() == "stereoPhase" && offset->getVersionHint() == 4 &&
               offset->range.start == -180.f && offset->range.end == 180.f && offset->get() == 0.f,
           "Stereo phase offset has the wrong hosted index, range or default");
    effect->setCurrentProgram(4);
    set(*effect, "syncDivision", 8.f);
    set(*effect, "phaseLock", 1.f);
    set(*effect, "stereoAlternate", 0.f);
    set(*effect, "spread", 0.f);
    set(*effect, "mix", 100.f);
    if (kind == Kind::flanger) set(*effect, "feedback", 0.f);

    HostClock clock;
    clock.offset = .137;
    const auto straight = render(*effect, programme, {128}, &clock);
    const auto checkOffset = [&](float angle, int samples)
    {
        set(*effect, "stereoPhase", angle);
        const auto changed = render(*effect, programme, {128}, &clock);
        double alignment = 0., motion = 0.;
        for (int i = 18000; i < 38000; ++i)
        {
            verify(straight[size_t(i)][0] == changed[size_t(i)][0], "Stereo offset affected the left wet signal");
            alignment = std::max(alignment, std::abs(double(straight[size_t(i + samples)][0]) - changed[size_t(i)][1]));
            motion = std::max(motion, std::abs(double(changed[size_t(i)][0]) - changed[size_t(i)][1]));
        }
        verify(alignment < .00015 && motion > .05, "Stereo phase signed shift failed the quarter-cycle comparison");
    };
    checkOffset(90.f, 6000);
    checkOffset(-90.f, -6000);

    set(*effect, "stereoPhase", 180.f);
    const auto reverse = render(*effect, programme, {128}, &clock);
    set(*effect, "stereoPhase", 0.f);
    set(*effect, "stereoAlternate", 1.f);
    set(*effect, "spread", 100.f);
    verify(reverse == render(*effect, programme, {128}, &clock),
           "A direct 180 degree offset did not reproduce Alternate at full spread");

    set(*effect, "stereoPhase", -47.3f);
    MemoryBlock saved;
    effect->getStateInformation(saved);
    auto recalled = devices::makeMotionEffect(kind);
    recalled->setStateInformation(saved.getData(), int(saved.getSize()));
    const auto reference = render(*effect, programme, {128}, &clock);
    verify(difference(reference, render(*recalled, programme, {11, 213, 47}, &clock), 0) < .00015,
           "Stereo phase recall or host partition changed playback");

    AudioProcessor::BusesLayout mono;
    mono.inputBuses.add(AudioChannelSet::mono());
    mono.outputBuses.add(AudioChannelSet::mono());
    verify(effect->setBusesLayout(mono), "could not prepare mono modulation");
    const auto monoOffset = render(*effect, programme, {128}, &clock, 1);
    set(*effect, "stereoPhase", 0.f);
    verify(monoOffset == render(*effect, programme, {128}, &clock, 1), "Stereo phase altered mono audio");

    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    old.removeChild(old.getChildWithProperty("id", "stereoPhase"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), saved);
    set(*effect, "stereoPhase", 125.f);
    effect->setStateInformation(saved.getData(), int(saved.getSize()));
    verify(offset->get() == 0.f, "An old preset inherited the current stereo phase offset");
    set(*effect, "stereoPhase", 125.f);
    effect->setCurrentProgram(4);
    verify(offset->get() == 0.f, "A factory preset inherited the stereo phase offset");
}

void chorus()
{
    auto fx = devices::makeMotionEffect(Kind::chorus);
    set(*fx, "time", 15.f);
    set(*fx, "depth", 0.f);
    set(*fx, "mix", 100.f);
    set(*fx, "lowCut", 20.f);
    Stereo impulse(2500);
    impulse.front() = {.6f, .6f};
    const auto dryTimes = render(*fx, impulse, {64});
    for (int i = 0; i < 640; ++i)
        verify(dryTimes[size_t(i)][0] == 0.f, "chorus reads before its three delay taps");
    verify(std::any_of(dryTimes.begin() + 645, dryTimes.begin() + 665, [](const auto& x) { return x[0] > .025f; }),
           "chorus wet tap is unavailable");
    set(*fx, "depth", 4.f);
    set(*fx, "spread", 100.f);
    const auto motion = render(*fx, impulse, {127, 53, 3});
    verify(std::any_of(motion.begin(), motion.end(), [](const auto& x) { return std::abs(x[0] - x[1]) > .03f; }),
           "chorus spread did not move the stereo taps");
}

void flanger()
{
    auto fx = devices::makeMotionEffect(Kind::flanger);
    set(*fx, "time", 2.5f);
    set(*fx, "depth", 0.f);
    set(*fx, "mix", 100.f);
    set(*fx, "feedback", 0.f);
    Stereo impulse(1300);
    impulse.front() = {.55f, .55f};
    const auto first = render(*fx, impulse, {128});
    verify(std::abs(first[120][0] - .55f) < .0001f && std::abs(first[240][0]) < .0001f,
           "flanger delay line is not sample accurate");
    set(*fx, "polarity", 1.f);
    const auto inverse = render(*fx, impulse, {83, 7, 256});
    verify(std::abs(inverse[120][0] + .55f) < .0001f, "flanger inverted wet is unavailable");
    set(*fx, "feedback", 65.f);
    const auto regenerated = render(*fx, impulse, {128});
    verify(std::abs(regenerated[240][0]) > .11f, "flanger feedback did not regenerate the delayed audio");
}

double measuredTone(const Stereo& audio, size_t channel, int hz, int sampleRate)
{
    double sine = 0., cosine = 0.;
    for (size_t i = size_t(sampleRate / 2); i < audio.size(); ++i)
    {
        const auto angle = MathConstants<double>::twoPi * hz * double(i) / sampleRate;
        sine += audio[i][channel] * std::sin(angle);
        cosine += audio[i][channel] * std::cos(angle);
    }
    return std::hypot(sine, cosine);
}

void sweepLowCut()
{
    auto fx = devices::makeMotionEffect(Kind::flanger);
    auto* cutoff = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[12]);
    verify(cutoff && cutoff->getParameterID() == "wetLowCut" && cutoff->getVersionHint() == 5 &&
               cutoff->get() == 0.f && cutoff->range.end == 1200.f &&
               cutoff->convertFrom0to1(cutoff->convertTo0to1(1.f)) == 0.f &&
               cutoff->convertFrom0to1(cutoff->convertTo0to1(20.f)) == 20.f &&
               static_cast<AudioProcessorParameter&>(*cutoff).getText(0.f, 20) == "Off",
           "Sweep wet low cut did not append a zero-default frequency control");
    set(*fx, "time", 3.f);
    set(*fx, "depth", 0.f);
    set(*fx, "feedback", 0.f);
    set(*fx, "mix", 100.f);

    for (const auto sampleRate : {48000, 96000})
    {
        Stereo programme(size_t(sampleRate), std::array<float, 2>{});
        for (size_t i = 0; i < programme.size(); ++i)
        {
            const auto phase = MathConstants<double>::twoPi * double(i) / sampleRate;
            programme[i] = {
                float(.13 * std::sin(phase * 40.) + .14 * std::sin(phase * 300.) + .12 * std::cos(phase * 3600.)),
                float(.11 * std::cos(phase * 40.) + .15 * std::cos(phase * 300.) + .16 * std::sin(phase * 3600.))};
        }
        set(*fx, "wetLowCut", 0.f);
        const auto off = render(*fx, programme, {128}, nullptr, 2, sampleRate);
        set(*fx, "wetLowCut", 300.f);
        const auto on = render(*fx, programme, {23, 161, 317}, nullptr, 2, sampleRate);
        verify(on == render(*fx, programme, {128}, nullptr, 2, sampleRate),
               "Sweep wet low cut differs across callback partitions");
        for (size_t channel = 0; channel < 2; ++channel)
        {
            const auto ratio = [&](int hz) {
                return measuredTone(on, channel, hz, sampleRate) / measuredTone(off, channel, hz, sampleRate);
            };
            verify(ratio(40) < .02 && std::abs(ratio(300) - .70710678) < .001 &&
                       std::abs(ratio(3600) - 1.) < .001,
                   "Sweep wet low cut lost its Butterworth cutoff or stereo symmetry");
        }
        const auto mono = render(*fx, programme, {251}, nullptr, 1, sampleRate);
        verify(std::equal(mono.begin(), mono.end(), on.begin(),
                          [](const auto& m, const auto& s) { return m[0] == s[0]; }),
               "Sweep mono wet low cut disagreed with its stereo left channel");
        set(*fx, "polarity", 1.f);
        const auto inverse = render(*fx, programme, {128}, nullptr, 2, sampleRate);
        verify(std::equal(on.begin(), on.end(), inverse.begin(),
                          [](const auto& a, const auto& b) { return a[0] == -b[0] && a[1] == -b[1]; }),
               "Sweep wet low cut broke inverted wet");
        set(*fx, "polarity", 0.f);
        verify(render(*fx, programme, {128}, nullptr, 2, sampleRate, true) == programme,
               "Sweep wet low cut stayed in the dry path during bypass");
        set(*fx, "mix", 0.f);
        verify(render(*fx, programme, {128}, nullptr, 2, sampleRate) == programme,
               "Sweep wet low cut altered an entirely dry blend");
        set(*fx, "mix", 100.f);
    }

    Stereo body(16384);
    for (size_t i = 0; i < body.size(); ++i)
        body[i] = {float(.19 * std::sin(.008 * i) + .11 * std::sin(.42 * i)),
                   float(.26 * std::cos(.012 * i) - .12 * std::cos(.34 * i))};
    set(*fx, "depth", .8f);
    set(*fx, "feedback", -68.f);
    set(*fx, "stereoPhase", 97.f);
    set(*fx, "wetLowCut", 0.f);
    const auto legacy = render(*fx, body, {128});
    fx->prepareToPlay(rate, 128);
    Stereo swept(body.size());
    MidiBuffer midi;
    constexpr size_t enableAt = 4096, retuneAt = 8192, disableAt = 12288;
    for (size_t at = 0; at < body.size(); at += 128)
    {
        if (at == enableAt) set(*fx, "wetLowCut", 460.f);
        if (at == retuneAt) set(*fx, "wetLowCut", 880.f);
        if (at == disableAt) set(*fx, "wetLowCut", 0.f);
        AudioBuffer<float> block(2, 128);
        for (size_t i = 0; i < 128; ++i)
            for (size_t c = 0; c < 2; ++c) block.setSample(int(c), int(i), body[at + i][c]);
        fx->processBlock(block, midi);
        for (size_t i = 0; i < 128; ++i)
            for (size_t c = 0; c < 2; ++c) swept[at + i][c] = block.getSample(int(c), int(i));
    }
    verify(std::equal(legacy.begin(), legacy.begin() + enableAt, swept.begin()) &&
               difference(legacy, swept, enableAt + 960) > .1 &&
               difference(legacy, swept, disableAt + 960) == 0.,
           "Sweep wet low cut altered its feedback loop or did not return to exact bypass");
    for (const auto at : {enableAt, retuneAt, disableAt})
        for (size_t c = 0; c < 2; ++c)
            verify(std::abs(swept[at][c] - swept[at - 1][c]) < .09f,
                   "Sweep wet low cut automation caused a click");

    set(*fx, "wetLowCut", 260.f);
    MemoryBlock stored;
    fx->getStateInformation(stored);
    auto recalled = devices::makeMotionEffect(Kind::flanger);
    recalled->setStateInformation(stored.getData(), int(stored.getSize()));
    verify(render(*fx, body, {128}) == render(*recalled, body, {18, 119, 389}),
           "Sweep wet low cut state recall changed PCM");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(stored.getData(), int(stored.getSize())));
    old.removeChild(old.getChildWithProperty("id", "wetLowCut"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), stored);
    fx->setStateInformation(stored.getData(), int(stored.getSize()));
    verify(cutoff->get() == 0.f && render(*fx, body, {128}) == legacy,
           "An older Sweep state inherited the current wet cut");
    set(*fx, "wetLowCut", 1200.f);
    fx->setCurrentProgram(4);
    verify(cutoff->get() == 0.f, "A factory Program inherited the current wet cut");
}

template <typename SetAmount>
Stereo renderCrossFeedbackAutomation(AudioProcessor& effect, const Stereo& input,
                                     std::initializer_list<int> blocks, int sampleRate, SetAmount setAmount)
{
    constexpr std::array<size_t, 4> starts{0, 4096, 8192, 12288};
    constexpr std::array<float, starts.size()> amounts{0.f, 73.5f, 100.f, 0.f};
    effect.setRateAndBufferSizeDetails(sampleRate, 512);
    effect.prepareToPlay(sampleRate, 512);
    Stereo output(input.size());
    MidiBuffer midi;
    size_t event = 0, block = 0;
    for (size_t at = 0; at < input.size();)
    {
        if (event < starts.size() && at == starts[event])
        {
            setAmount(amounts[event]);
            ++event;
        }
        const auto untilEvent = event < starts.size() ? starts[event] : input.size();
        const int num = int(std::min({input.size() - at, untilEvent - at,
                                     size_t(blocks.begin()[block++ % blocks.size()])}));
        AudioBuffer<float> audio(2, num);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < num; ++i) audio.setSample(c, i, input[at + size_t(i)][size_t(c)]);
        effect.processBlock(audio, midi);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < num; ++i) output[at + size_t(i)][size_t(c)] = audio.getSample(c, i);
        at += size_t(num);
    }
    effect.releaseResources();
    return output;
}

void sweepCrossFeedback()
{
    auto fx = devices::makeMotionEffect(Kind::flanger);
    auto* cross = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[13]);
    verify(cross && cross->getParameterID() == "crossFeedback" && cross->getVersionHint() == 6 &&
               cross->isAutomatable() && cross->get() == 0.f && cross->range.start == 0.f &&
               cross->range.end == 100.f && cross->range.interval == .1f,
           "Sweep stereo cross-feedback did not append its 0–100% control");

    set(*fx, "time", 3.f);
    set(*fx, "mix", 100.f);
    Stereo impulse(1839);
    impulse.front()[0] = .62f;
    Stereo programme(20480);
    for (size_t i = 0; i < programme.size(); ++i)
        programme[i] = {float(.19 * std::sin(.017 * i) + .11 * std::sin(.32 * i)),
                        float(.26 * std::cos(.012 * i) - .12 * std::cos(.27 * i))};

    for (const auto sampleRate : {48000, 96000})
    {
        const auto arrival = size_t(3 * sampleRate / 1000);
        set(*fx, "depth", 0.f);
        for (float feedback : {85.f, -85.f})
        {
            set(*fx, "feedback", feedback);
            set(*fx, "crossFeedback", 0.f);
            const auto own = render(*fx, impulse, {128}, nullptr, 2, sampleRate);
            set(*fx, "crossFeedback", 100.f);
            const auto swapped = render(*fx, impulse, {31, 7, 251}, nullptr, 2, sampleRate);
            verify(std::equal(own.begin(), own.begin() + 2 * arrival, swapped.begin()) &&
                       own[arrival][0] > .61f && swapped[arrival][1] == 0.f &&
                       swapped[2 * arrival][0] == 0.f && swapped[2 * arrival][1] == own[2 * arrival][0] &&
                       own[2 * arrival][0] * feedback > 0.f,
                   "Cross-feedback changed the first repeat, failed to answer on the opposite side, or inverted the signed gain");
            verify(std::equal(own.begin() + 2 * arrival, own.begin() + 3 * arrival, swapped.begin() + 2 * arrival,
                              [](const auto& a, const auto& b) { return a[0] == b[1] && a[1] == b[0]; }) &&
                       swapped[3 * arrival][0] != 0.f,
                   "Feedback waits for an extra sample or does not return to the original side");
            set(*fx, "crossFeedback", 38.f);
            const auto partial = render(*fx, impulse, {111}, nullptr, 2, sampleRate);
            verify(std::abs(partial[2 * arrival][0]) > std::abs(partial[2 * arrival][1]) &&
                       std::abs(partial[2 * arrival][1]) > .07f &&
                       std::abs(partial[2 * arrival][0]) < std::abs(own[2 * arrival][0]),
                   "Partial cross-feedback did not blend the two delay paths");
        }

        set(*fx, "stereoPhase", 124.f);
        set(*fx, "depth", 1.8f);
        set(*fx, "crossFeedback", 0.f);
        const auto mono = render(*fx, programme, {128}, nullptr, 1, sampleRate);
        const auto original = render(*fx, programme, {128}, nullptr, 2, sampleRate);
        auto turn = [&](float amount) { set(*fx, "crossFeedback", amount); };
        const auto animated = renderCrossFeedbackAutomation(*fx, programme, {128}, sampleRate, turn);
        const auto fragmented = renderCrossFeedbackAutomation(*fx, programme, {33, 223, 75}, sampleRate, turn);
        verify(animated == fragmented && std::equal(original.begin(), original.begin() + 4096, animated.begin()) &&
                   difference(original, animated, 4096) > .1,
               "Cross-feedback automation was ineffective or depended on callback boundaries");
        for (const auto& frame : animated)
            for (float sample : frame)
                verify(std::isfinite(sample) && std::abs(sample) < 2.8f, "Automated high cross-feedback became unstable");
        set(*fx, "crossFeedback", 100.f);
        verify(mono == render(*fx, programme, {317}, nullptr, 1, sampleRate) &&
                   programme == render(*fx, programme, {128}, nullptr, 2, sampleRate, true),
               "Cross-feedback altered mono or the bypassed signal");
        set(*fx, "mix", 0.f);
        verify(programme == render(*fx, programme, {33}, nullptr, 2, sampleRate),
               "Cross-feedback altered an entirely dry mix");
        set(*fx, "mix", 100.f);
    }

    set(*fx, "crossFeedback", 0.f);
    const auto baseline = render(*fx, programme, {128});
    set(*fx, "crossFeedback", 79.2f);
    MemoryBlock stored;
    fx->getStateInformation(stored);
    auto recalled = devices::makeMotionEffect(Kind::flanger);
    recalled->setStateInformation(stored.getData(), int(stored.getSize()));
    verify(render(*fx, programme, {128}) == render(*recalled, programme, {13, 325}),
           "Sweep stereo cross-feedback state recall changed PCM");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(stored.getData(), int(stored.getSize())));
    old.removeChild(old.getChildWithProperty("id", "crossFeedback"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), stored);
    fx->setStateInformation(stored.getData(), int(stored.getSize()));
    verify(cross->get() == 0.f && render(*fx, programme, {128}) == baseline,
           "Archived Sweep state inherited stereo cross-feedback");
    set(*fx, "crossFeedback", 85.f);
    fx->setCurrentProgram(4);
    verify(cross->get() == 0.f, "A factory Program inherited stereo cross-feedback");
}

void orbitWetWidth()
{
    auto fx = devices::makeMotionEffect(Kind::chorus);
    auto* width = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[12]);
    verify(width && width->getParameterID() == "wetWidth" && width->getVersionHint() == 5 &&
               width->isAutomatable() && width->get() == 100.f &&
               width->range.start == 0.f && width->range.end == 150.f,
           "Orbit wet width did not append its published unity-default control");
    fx->setCurrentProgram(4);
    set(*fx, "phaseLock", 1.f);
    set(*fx, "stereoPhase", 91.f);
    set(*fx, "mix", 100.f);
    set(*fx, "trim", 0.f);
    HostClock clock(130.);
    clock.offset = .42;
    Stereo input(21031);
    for (size_t n = 0; n < input.size(); ++n)
        input[n] = {float(.31 * std::sin(.023 * n) + .15 * std::sin(.15 * n)),
                    float(.22 * std::cos(.053 * n) + .16 * std::sin(.08 * n))};

    const auto identity = render(*fx, input, {128}, &clock);
    const auto mono = render(*fx, input, {128}, &clock, 1);
    set(*fx, "wetWidth", 0.f);
    const auto folded = render(*fx, input, {43, 175, 7}, &clock);
    set(*fx, "wetWidth", 150.f);
    const auto wide = render(*fx, input, {43, 175, 7}, &clock);
    verify(render(*fx, input, {23, 171}, &clock, 1) == mono, "Orbit width affected a mono bus");
    verify(render(*fx, input, {128}, &clock) == wide, "Orbit width changed with the process partition");
    double sideEnergy = 0.;
    for (size_t n = 0; n < input.size(); ++n)
    {
        const auto l = double(identity[n][0]), r = double(identity[n][1]);
        const auto mid = .5 * (l + r), side = .5 * (l - r);
        sideEnergy += side * side;
        verify(folded[n][0] == folded[n][1] && std::abs(folded[n][0] - mid) < 2.e-7 &&
                   std::abs(double(wide[n][0]) - (mid + 1.5 * side)) < 2.e-7 &&
                   std::abs(double(wide[n][1]) - (mid - 1.5 * side)) < 2.e-7,
               "Orbit width altered the wet mid or failed to scale the wet side");
    }
    verify(sideEnergy > 10., "Orbit wet width test did not exercise a stereo signal");
    verify(render(*fx, input, {128}, &clock, 2, rate, true) == input, "Orbit width affected bypass");
    set(*fx, "mix", 0.f);
    verify(render(*fx, input, {128}, &clock) == input, "Orbit width affected the dry image");
    set(*fx, "mix", 37.f);
    set(*fx, "wetWidth", 100.f);
    const auto dryBlend = render(*fx, input, {128}, &clock);
    set(*fx, "wetWidth", 0.f);
    const auto narrowBlend = render(*fx, input, {128}, &clock);
    for (size_t n = 0; n < input.size(); ++n)
        for (size_t c = 0; c < 2; ++c)
            verify(std::abs((double(narrowBlend[n][c]) - dryBlend[n][c]) -
                            .37 * (double(folded[n][c]) - identity[n][c])) < 2.e-7,
                   "Orbit wet width changed the dry contribution of a partial mix");

    set(*fx, "mix", 100.f);
    set(*fx, "wetWidth", 100.f);
    fx->setPlayHead(&clock);
    fx->prepareToPlay(rate, 128);
    Stereo automated(input.size());
    MidiBuffer midi;
    constexpr size_t widenAt = 4096, foldAt = 8192, restoreAt = 12288;
    for (size_t at = 0; at < input.size(); at += 128)
    {
        if (at == widenAt) set(*fx, "wetWidth", 150.f);
        if (at == foldAt) set(*fx, "wetWidth", 0.f);
        if (at == restoreAt) set(*fx, "wetWidth", 100.f);
        clock.update(at);
        const auto count = int(std::min(size_t(128), input.size() - at));
        AudioBuffer<float> block(2, count);
        for (int n = 0; n < count; ++n)
            for (int c = 0; c < 2; ++c) block.setSample(c, n, input[at + size_t(n)][size_t(c)]);
        fx->processBlock(block, midi);
        for (int n = 0; n < count; ++n)
            for (int c = 0; c < 2; ++c) automated[at + size_t(n)][size_t(c)] = block.getSample(c, n);
    }
    fx->releaseResources();
    fx->setPlayHead(nullptr);
    constexpr size_t ramp = 1200;
    verify(std::equal(automated.begin(), automated.begin() + widenAt, identity.begin()) &&
               std::equal(automated.begin() + widenAt + ramp, automated.begin() + foldAt,
                          wide.begin() + widenAt + ramp) &&
               std::equal(automated.begin() + foldAt + ramp, automated.begin() + restoreAt,
                          folded.begin() + foldAt + ramp) &&
               difference(automated, identity, restoreAt + ramp) == 0.,
           "Orbit width missed its automation targets or changed the underlying modulation");
    for (const auto at : {widenAt, foldAt, restoreAt})
        for (size_t c = 0; c < 2; ++c)
            verify(std::abs(automated[at][c] - automated[at - 1][c]) < .09f,
                   "Orbit wet width automation caused a click");

    set(*fx, "wetWidth", 130.f);
    MemoryBlock state;
    fx->getStateInformation(state);
    auto recalled = devices::makeMotionEffect(Kind::chorus);
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    verify(render(*fx, input, {128}, &clock) == render(*recalled, input, {43, 175, 7}, &clock),
           "Orbit wet width changed through state recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    old.removeChild(old.getChildWithProperty("id", "wetWidth"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    verify(width->get() == 100.f && render(*fx, input, {128}, &clock) == identity,
           "An older Orbit state did not recover the exact legacy width");
    set(*fx, "wetWidth", 150.f);
    fx->setCurrentProgram(4);
    verify(width->get() == 100.f, "A factory Program inherited nondefault Orbit width");
}

void orbitWidthAnchor()
{
    auto fx = devices::makeMotionEffect(Kind::chorus);
    auto* anchor = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[13]);
    verify(anchor && anchor->getParameterID() == "wetWidthAnchor" && anchor->getVersionHint() == 6 &&
               anchor->isAutomatable() && anchor->get() == 0.f && anchor->range.end == 1200.f &&
               anchor->convertFrom0to1(anchor->convertTo0to1(1.f)) == 0.f &&
               anchor->convertFrom0to1(anchor->convertTo0to1(20.f)) == 20.f &&
               static_cast<AudioProcessorParameter&>(*anchor).getText(0.f, 20) == "Off",
           "Orbit wet width low anchor did not append a zero-default cutoff");
    set(*fx, "depth", 0.f);
    set(*fx, "mix", 100.f);
    set(*fx, "trim", 0.f);
    set(*fx, "lowCut", 20.f);
    for (const int sampleRate : {48000, 96000})
    {
        Stereo input(size_t(sampleRate), std::array<float, 2>{});
        for (size_t n = 0; n < input.size(); ++n)
        {
            const auto phase = MathConstants<double>::twoPi * double(n) / sampleRate;
            const auto mid = .18 * std::cos(980. * phase);
            const auto side = .24 * std::sin(40. * phase) + .19 * std::cos(300. * phase) + .16 * std::sin(3600. * phase);
            input[n] = {float(mid + side), float(mid - side)};
        }
        set(*fx, "wetWidthAnchor", 0.f);
        set(*fx, "wetWidth", 100.f);
        const auto unity = render(*fx, input, {128}, nullptr, 2, sampleRate);
        const auto mono = render(*fx, input, {128}, nullptr, 1, sampleRate);
        set(*fx, "wetWidthAnchor", 300.f);
        verify(render(*fx, input, {7, 129, 5, 317}, nullptr, 2, sampleRate) == unity,
               "Orbit width anchor affected the exact unity path");
        for (const auto width : {0.f, 150.f})
        {
            set(*fx, "wetWidth", width);
            const auto result = render(*fx, input, {7, 129, 5, 317}, nullptr, 2, sampleRate);
            verify(render(*fx, input, {128}, nullptr, 2, sampleRate) == result &&
                       render(*fx, input, {39, 161}, nullptr, 1, sampleRate) == mono,
                   "Orbit anchor changed the mono bus or with callback partition");
            for (size_t n = 0; n < result.size(); ++n)
                verify(std::abs(double(result[n][0]) + result[n][1] - unity[n][0] - unity[n][1]) < 2.e-7,
                       "Orbit width anchor altered the wet mid");
            for (const int hz : {40, 300, 3600})
            {
                const auto warped = std::tan(MathConstants<double>::pi * hz / sampleRate) /
                                    std::tan(MathConstants<double>::pi * 300. / sampleRate);
                const auto expected = std::hypot(1., warped * width / 100.) / std::hypot(1., warped);
                const auto actual = measuredTone(result, 0, hz, sampleRate) / measuredTone(unity, 0, hz, sampleRate);
                verify(std::abs(actual - expected) < .0003,
                       "Orbit anchor did not preserve the low wet side or target the upper side");
            }
            verify(render(*fx, input, {128}, nullptr, 2, sampleRate, true) == input,
                   "Orbit width anchor affected bypass");
        }
        set(*fx, "mix", 0.f);
        verify(render(*fx, input, {128}, nullptr, 2, sampleRate) == input,
               "Orbit width anchor affected the dry image");
        set(*fx, "mix", 100.f);
    }

    Stereo input(24576);
    for (size_t n = 0; n < input.size(); ++n)
        input[n] = {float(.3 * std::sin(.013 * n) + .13 * std::sin(.13 * n)),
                    float(.2 * std::cos(.005 * n) + .12 * std::sin(.09 * n))};
    set(*fx, "depth", 2.5f);
    set(*fx, "stereoPhase", 81.f);
    set(*fx, "wetWidth", 145.f);
    set(*fx, "wetWidthAnchor", 0.f);
    const auto legacy = render(*fx, input, {128});
    fx->prepareToPlay(rate, 128);
    Stereo changed(input.size());
    MidiBuffer midi;
    constexpr size_t enable = 4096, retune = 8192, disable = 16384;
    for (size_t at = 0; at < input.size(); at += 128)
    {
        if (at == enable) set(*fx, "wetWidthAnchor", 230.f);
        if (at == retune) set(*fx, "wetWidthAnchor", 760.f);
        if (at == disable) set(*fx, "wetWidthAnchor", 0.f);
        AudioBuffer<float> block(2, 128);
        for (int n = 0; n < 128; ++n)
            for (int c = 0; c < 2; ++c) block.setSample(c, n, input[at + size_t(n)][size_t(c)]);
        fx->processBlock(block, midi);
        for (int n = 0; n < 128; ++n)
            for (int c = 0; c < 2; ++c) changed[at + size_t(n)][size_t(c)] = block.getSample(c, n);
    }
    fx->releaseResources();
    verify(std::equal(legacy.begin(), legacy.begin() + enable, changed.begin()) &&
               difference(legacy, changed, enable + 1200) > .03 &&
               difference(legacy, changed, disable + 1200) == 0.,
           "Orbit anchor automation did not change width or returned with a different Off result");
    for (const auto at : {enable, retune, disable})
        for (size_t c = 0; c < 2; ++c)
            verify(std::abs(changed[at][c] - changed[at - 1][c]) < .07f,
                   "Orbit width anchor automation caused a click");

    set(*fx, "wetWidthAnchor", 280.f);
    MemoryBlock state;
    fx->getStateInformation(state);
    auto recalled = devices::makeMotionEffect(Kind::chorus);
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    verify(render(*fx, input, {128}) == render(*recalled, input, {7, 193, 5, 257}),
           "Orbit anchor state recall or callback partition changed audio");
    auto older = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    older.removeChild(older.getChildWithProperty("id", "wetWidthAnchor"), nullptr);
    AudioProcessor::copyXmlToBinary(*older.createXml(), state);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    verify(anchor->get() == 0.f && render(*fx, input, {128}) == legacy,
           "A pre-anchor Orbit state with its nonunity width did not recall exactly");
    set(*fx, "wetWidthAnchor", 1200.f);
    fx->setCurrentProgram(4);
    verify(anchor->get() == 0.f, "A factory Orbit Program inherited the wet width anchor");
}

void crusher()
{
    auto fx = devices::makeMotionEffect(Kind::crusher);
    set(*fx, "bits", 4.f);
    set(*fx, "rate", 12000.f);
    set(*fx, "tone", 22000.f);
    set(*fx, "mix", 100.f);
    set(*fx, "smooth", 0.f);
    Stereo source(1000);
    for (size_t i = 0; i < source.size(); ++i)
        source[i] = {float((i % 19) * .059 - .47), float((i % 23) * .048 - .43)};
    const auto crushed = render(*fx, source, {127, 8, 11});
    for (size_t i = 0; i < source.size(); ++i)
        for (size_t ch = 0; ch < 2; ++ch)
            verify(crushed[i][ch] == std::round(source[(i / 4) * 4][ch] * 8.f) / 8.f,
                   "crusher holds the wrong frame or bit grid");
}

void grainLowProtect()
{
    auto fx = devices::makeMotionEffect(Kind::crusher);
    auto* control = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[7]);
    verify(control && control->getParameterID() == "lowProtect" && control->getVersionHint() == 2 &&
           control->get() == 0.f, "Grain Low protect host ID or default changed");
    set(*fx, "bits", 5.f);
    set(*fx, "rate", 720.f);
    set(*fx, "tone", 22000.f);
    set(*fx, "mix", 100.f);
    set(*fx, "smooth", 0.f);

    Stereo source(2 * rate);
    const auto phase = [](size_t frame, double hz) { return MathConstants<double>::twoPi * hz * double(frame) / rate; };
    for (size_t i = 0; i < source.size(); ++i)
        source[i] = {float(.37 * std::sin(phase(i, 55.)) + .17 * std::sin(phase(i, 1100.))),
                     float(.37 * std::sin(phase(i, 55.)) - .17 * std::sin(phase(i, 1100.)))};
    const auto baseline = render(*fx, source, {128});
    set(*fx, "lowProtect", 220.f);
    const auto protectedBass = render(*fx, source, {31, 217, 73});
    const auto colorAt = [&](const Stereo& wet, double hz) {
        double sine = 0., cosine = 0.;
        for (size_t i = rate; i < source.size(); ++i)
        {
            const auto residual = double(wet[i][0]) - source[i][0];
            const auto angle = phase(i, hz);
            sine += residual * std::sin(angle);
            cosine += residual * std::cos(angle);
        }
        return std::hypot(sine, cosine) * 2. / rate;
    };
    const auto low = colorAt(baseline, 55.);
    const auto upper = colorAt(baseline, 1100.);
    verify(low > .04 && colorAt(protectedBass, 55.) < low * .07,
           "Grain Low protect did not retain the dry sub under deep crushing");
    verify(upper > .08 && colorAt(protectedBass, 1100.) > upper * .98,
           "Grain Low protect removed upper-band digital color");
    auto recalled = devices::makeMotionEffect(Kind::crusher);
    MemoryBlock settings;
    fx->getStateInformation(settings);
    recalled->setStateInformation(settings.getData(), int(settings.getSize()));
    verify(render(*recalled, source, {128, 17, 256}) == protectedBass,
           "Grain Low protect state or callback partition changed the sound");
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(settings.getData(), int(settings.getSize())));
    legacy.removeChild(legacy.getChildWithProperty("id", "lowProtect"), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), settings);
    recalled->setStateInformation(settings.getData(), int(settings.getSize()));
    verify(render(*recalled, source, {128}) == baseline, "An older Grain state did not recall sample for sample");
    fx->setCurrentProgram(1);
    verify(control->get() == 0.f, "A factory Grain preset inherited Low protect");
}

void orbitWetDuck()
{
    auto fx = devices::makeMotionEffect(Kind::chorus);
    auto* depth = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[14]);
    auto* release = dynamic_cast<AudioParameterFloat*>(fx->getParameters()[15]);
    verify(fx->getParameters().size() == 16 && depth && release &&
               depth->getParameterID() == "wetDuck" && release->getParameterID() == "duckReleaseMs" &&
               depth->getVersionHint() == 7 && release->getVersionHint() == 7 &&
               depth->isAutomatable() && release->isAutomatable() && depth->get() == 0.f && release->get() == 140.f,
           "Wet duck changed the hosted control order or defaults");
    set(*fx,"mix",100.f);
    set(*fx,"trim",0.f);
    set(*fx,"wetWidth",135.f);
    set(*fx,"wetWidthAnchor",210.f);
    Stereo quiet(rate), loud(rate);
    for (size_t i = 0; i < loud.size(); ++i)
    {
        const auto phase = MathConstants<double>::twoPi * double(i) / rate;
        const auto left = .016f * std::sin(287. * phase);
        const auto right = .018f * std::sin(717. * phase + .4);
        const auto seconds = double(i) / rate;
        auto hit = [&](double start,double end) {
            const auto shape = jlimit(0.,1.,std::min((seconds - start) / .007,(end - seconds) / .008));
            return shape * .56 * std::sin(437. * phase);
        };
        quiet[i] = {float(left),float(right)};
        loud[i] = {float(left + hit(.060,.190) + hit(.435,.560)),float(right)};
    }
    const auto legacy = render(*fx,loud,{128});
    const auto quietOff = render(*fx,quiet,{128});
    set(*fx,"wetDuck",18.f);
    set(*fx,"duckReleaseMs",45.f);
    const auto fast = render(*fx,loud,{128});
    verify(render(*fx,quiet,{5,193,117}) == quietOff,"Wet duck changed a quiet feed");
    verify(render(*fx,loud,{7,201,13}) == fast,"Wet duck depended on callback partition");
    const auto rms = [](const Stereo& input,size_t from,size_t to,int channel) {
        double power = 0.;
        for (size_t n = from; n < to; ++n) power += double(input[n][channel]) * input[n][channel];
        return std::sqrt(power / double(to - from));
    };
    const auto reference = rms(legacy,5200,7550,1);
    verify(reference > .006 && rms(fast,5200,7550,1) < .30 * reference,
           "A strong left note did not duck the audible right chorus");
    for (size_t n = 5200; n < 7550; ++n)
        verify(std::abs(double(fast[n][0])*legacy[n][1] - double(fast[n][1])*legacy[n][0]) < 2.e-8,
               "Wet duck changed the stereo ratio");
    set(*fx,"duckReleaseMs",540.f);
    const auto slow = render(*fx,loud,{137});
    verify(rms(fast,12480,16320,1) > 1.5 * rms(slow,12480,16320,1) &&
               std::equal(fast.begin() + 41000,fast.end(),legacy.begin() + 41000),
           "Duck release failed to shape and clear the chorus tail");
    set(*fx,"duckReleaseMs",45.f);
    set(*fx,"mix",50.f);
    const auto mixed = render(*fx,loud,{193});
    for (size_t n = 0; n < loud.size(); ++n)
        for (int c : {0,1})
            verify(std::abs(double(mixed[n][c]) - .5 * (double(loud[n][c]) + fast[n][c])) < 2.e-7,
                   "Wet duck scaled the dry contribution");
    set(*fx,"mix",0.f);
    verify(render(*fx,loud,{193}) == loud && render(*fx,loud,{101},nullptr,2,rate,true) == loud,
           "Wet duck moved dry audio or bypass");
    set(*fx,"mix",100.f);

    const auto gesture = [&](int block) {
        Stereo result(loud.size());
        fx->prepareToPlay(rate,512);
        MidiBuffer midi;
        constexpr std::array changes{std::pair{0,0.f},std::pair{3503,18.f},std::pair{9701,0.f},
                                     std::pair{13731,18.f},std::pair{rate,0.f}};
        for (size_t entry = 0; entry + 1 < changes.size(); ++entry)
        {
            set(*fx,"wetDuck",changes[entry].second);
            for (int at = changes[entry].first; at < changes[entry+1].first; at += block)
            {
                const auto count = std::min(block,changes[entry+1].first - at);
                AudioBuffer<float> buffer(2,count);
                for (int n = 0; n < count; ++n)
                    for (int c : {0,1}) buffer.setSample(c,n,loud[size_t(at+n)][size_t(c)]);
                fx->processBlock(buffer,midi);
                for (int n = 0; n < count; ++n)
                    result[size_t(at+n)] = {buffer.getSample(0,n),buffer.getSample(1,n)};
            }
        }
        fx->releaseResources();
        return result;
    };
    const auto automated = gesture(127);
    verify(automated == gesture(251) &&
               std::equal(automated.begin(),automated.begin() + 3503,legacy.begin()) &&
               rms(automated,5200,7550,1) < .30 * reference,
           "Wet duck automation changed boundaries, differed by callback or did not engage");
    for (int at : {3503,9701,13731})
        for (int c : {0,1})
            verify(std::abs(automated[at][c] - automated[at-1][c]) < .08f,"Wet duck automation jumped");

    set(*fx,"wetDuck",13.f);
    set(*fx,"duckReleaseMs",206.f);
    const auto authored = render(*fx,loud,{193});
    MemoryBlock current;
    fx->getStateInformation(current);
    auto recalled = devices::makeMotionEffect(Kind::chorus);
    recalled->setStateInformation(current.getData(),int(current.getSize()));
    verify(render(*recalled,loud,{17,249,5}) == authored,"Wet duck did not recall sample for sample");
    auto archived = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(current.getData(),int(current.getSize())));
    for (const auto id : {"wetDuck","duckReleaseMs"})
        archived.removeChild(archived.getChildWithProperty("id",id),nullptr);
    AudioProcessor::copyXmlToBinary(*archived.createXml(),current);
    recalled->setStateInformation(current.getData(),int(current.getSize()));
    verify(render(*recalled,loud,{127}) == legacy,"An archive inherited active chorus ducking");
    fx->setCurrentProgram(2);
    verify(depth->get() == 0.f && release->get() == 140.f,"A factory Program inherited a custom duck state");
}
}

void checkMotionEffects()
{
    chorus();
    orbitWetWidth();
    orbitWidthAnchor();
    orbitWetDuck();
    flanger();
    sweepLowCut();
    sweepCrossFeedback();
    crusher();
    grainLowProtect();
    Stereo rhythmic(100120);
    for (size_t i = 0; i < rhythmic.size(); ++i)
    {
        const auto angle = MathConstants<double>::twoPi * double(i % 120) / 120.;
        const auto tone = float(.24 * std::sin(angle) + .12 * std::cos(3. * angle) + .09 * std::sin(7. * angle));
        rhythmic[i] = {tone, tone};
    }
    noteClock(Kind::chorus, rhythmic);
    noteClock(Kind::flanger, rhythmic);
    phaseClock(Kind::chorus, rhythmic);
    phaseClock(Kind::flanger, rhythmic);
    stereoPhase(Kind::chorus, rhythmic);
    stereoPhase(Kind::flanger, rhythmic);
    Stereo programme(22141);
    for (size_t i = 0; i < programme.size(); ++i)
        programme[i] = {float(.27 * std::sin(i * .132)), float(.31 * std::sin(i * .078))};
    for (auto kind : {Kind::chorus, Kind::flanger, Kind::crusher})
    {
        bypassContinuity(kind);
        auto a = devices::makeMotionEffect(kind);
        verify(a->getNumPrograms() == (kind == Kind::crusher ? 4 : 5), "missing creative effects presets");
        a->setCurrentProgram(2);
        MemoryBlock state;
        a->getStateInformation(state);
        auto b = devices::makeMotionEffect(kind);
        b->setStateInformation(state.getData(), int(state.getSize()));
        const auto processed = render(*a, programme, {128});
        verify(b->getCurrentProgram() == 2 && processed == render(*b, programme, {1, 31, 235, 7, 83}),
               "effect program recall or callback partition changed PCM");
        set(*b, "mix", 0.f);
        set(*b, "trim", 0.f);
        verify(render(*b, programme, {121}) == programme, "zero wet mix changed the dry program");
        AudioProcessor::BusesLayout mono;
        mono.inputBuses.add(AudioChannelSet::mono());
        mono.outputBuses.add(AudioChannelSet::mono());
        verify(b->setBusesLayout(mono), "creative effect rejected a mono track");
    }
}
}
