#include "Builtins.h"
#include "Halo.h"
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void require(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(("Halo Reverb: " + why).toStdString());
}
void set(AudioProcessor &fx, const String &id, float value)
{
    for (auto *p : fx.getParameters())
        if (auto *q = dynamic_cast<RangedAudioParameter *>(p); q && q->getParameterID() == id)
        {
            q->setValueNotifyingHost(q->convertTo0to1(value));
            return;
        }
    require(false, "Missing parameter " + id);
}
AudioBuffer<float> impulse(AudioProcessor &fx, int fs, int block, int samples, int inputChannel)
{
    fx.setRateAndBufferSizeDetails(fs, block);
    fx.prepareToPlay(fs, block);
    AudioBuffer<float> ir(2, samples);
    ir.clear();
    ir.setSample(inputChannel, 0, .5f);
    MidiBuffer midi;
    for (int pos = 0; pos < samples; pos += block)
    {
        AudioBuffer<float> part(ir.getArrayOfWritePointers(), 2, pos, std::min(block, samples - pos));
        fx.processBlock(part, midi);
    }
    return ir;
}
double decayT20(const AudioBuffer<float> &b, int fs)
{
    // Schroeder backward integration of the two-channel wet impulse. Regress -5 to -25 dB.
    std::vector<double> e(size_t(b.getNumSamples()));
    double sum = 0;
    for (int i = b.getNumSamples(); --i >= 0;)
    {
        for (int c = 0; c < 2; ++c)
        {
            double x = b.getSample(c, i);
            sum += x * x;
        }
        e[size_t(i)] = sum;
    }
    double st = 0, sy = 0, stt = 0, sty = 0, n = 0;
    for (int i = 0; i < b.getNumSamples(); i += 8)
    {
        const double y = 10 * std::log10(std::max(1.e-18, e[size_t(i)] / sum));
        if (y >= -25 && y <= -5)
        {
            double t = double(i) / fs;
            st += t;
            sy += y;
            stt += t * t;
            sty += t * y;
            ++n;
        }
    }
    return -60 * (n * stt - st * st) / (n * sty - st * sy);
}
double difference(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    double worst = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            worst = std::max(worst, std::abs(double(a.getSample(c, i)) - b.getSample(c, i)));
    return worst;
}

void duckPlate(AudioProcessor &fx, float amount, float release)
{
    fx.setCurrentProgram(2);
    for (const auto &setting : {std::pair{"predelay", 28.f}, {"decay", 1.7f}, {"size", 31.f},
         {"diffusion", 88.f}, {"bass", .76f}, {"air", .70f}, {"lowCross", 260.f}, {"highCross", 7000.f},
         {"motion", 17.f}, {"balance", 88.f}, {"width", 110.f}, {"mix", 100.f},
         {"ducking", amount}, {"duckRelease", release}})
        set(fx, setting.first, setting.second);
}

AudioBuffer<float> phrase(int channels, bool divided = true)
{
    AudioBuffer<float> input(channels, 78000);
    input.clear();
    for (int i = 1200; i < 17000; ++i)
    {
        const auto t = MathConstants<double>::twoPi * i / 48000.;
        const float signal = float(.39 * std::sin(233. * t) + .09 * std::cos(1103. * t));
        input.setSample(channels == 1 ? 0 : 1, i, signal);
        if (channels == 2 && !divided)
            input.setSample(0, i, signal);
    }
    return input;
}

void process(AudioProcessor &fx, AudioBuffer<float> &audio, int block, int start, int finish)
{
    MidiBuffer midi;
    for (int i = start; i < finish; i += block)
    {
        AudioBuffer<float> part(audio.getArrayOfWritePointers(), audio.getNumChannels(), i, std::min(block, finish-i));
        fx.processBlock(part, midi);
    }
}

AudioBuffer<float> render(AudioProcessor &fx, const AudioBuffer<float> &audio, int block)
{
    fx.prepareToPlay(48000, block);
    AudioBuffer<float> result(audio);
    process(fx, result, block, 0, result.getNumSamples());
    return result;
}

struct TempoHead : AudioPlayHead
{
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo position;
        position.setBpm(bpm);
        return position;
    }
    double bpm = 125.;
};

void checkHostBypass()
{
    constexpr int rate = 48000, enter = 2400, resume = 16320, samples = 32000, transition = 576;
    halo::Processor halo;
    TempoHead clock;
    clock.bpm = 120.;
    halo.setPlayHead(&clock);
    halo.setCurrentProgram(7);
    set(halo, "preDelaySync", 9.f); // Dotted eighth, 375 ms at 120 BPM.
    AudioBuffer<float> input(2, samples);
    input.clear();
    input.setSample(0, 6240, .86f);
    for (int i = 0; i < enter; ++i)
    {
        input.setSample(0, i, .2f * float(std::sin(i * .059)));
        input.setSample(1, i, .15f * float(std::cos(i * .047)));
    }
    const auto complete = render(halo, input, 197);
    const auto switched = [&](int block, int from)
    {
        AudioBuffer<float> result(input);
        halo.prepareToPlay(rate, block);
        MidiBuffer midi;
        for (int head = 0; head < samples;)
        {
            int size = std::min(block, samples - head);
            for (const auto edge : {from, resume})
                if (edge > head) size = std::min(size, edge - head);
            AudioBuffer<float> part(result.getArrayOfWritePointers(), 2, head, size);
            if (head >= from && head < resume) halo.processBlockBypassed(part, midi);
            else halo.processBlock(part, midi);
            head += size;
        }
        return result;
    };
    const auto bypassed = switched(251, enter);
    require(difference(bypassed, switched(193, enter)) == 0., "Host bypass depends on the audio buffer size");
    require(bypassed.getMagnitude(0, 24000, 5500) > .02f, "A hit during bypass missed its tempo-synced return");
    for (int channel = 0; channel < 2; ++channel)
    {
        for (int i = 0; i < samples; ++i)
        {
            const auto amount = i < enter ? 1.f : i < resume ? std::max(0.f, 1.f - float(i - enter + 1) / transition)
                : std::min(1.f, float(i - resume + 1) / transition);
            const auto before = input.getSample(channel, i);
            const auto expected = before + amount * (complete.getSample(channel, i) - before);
            require(std::abs(bypassed.getSample(channel, i) - expected) < 3.e-6f, "Host bypass changed the underlying reverb");
        }
        const auto initiallyBypassed = switched(263, 0);
        for (int i = 0; i < resume; ++i)
            require(initiallyBypassed.getSample(channel, i) == input.getSample(channel, i),
                    "A newly restored bypassed instance emits a wet startup transient");
    }
    halo.setPlayHead(nullptr);
}

void checkPreDelayClock()
{
    TempoHead tempo;
    auto fx = createBuiltin("reverb");
    auto *division = dynamic_cast<AudioParameterChoice *>(fx->getParameters()[14]);
    require(division && division->getParameterID() == "preDelaySync" &&
            division->getVersionHint() == 3 && division->choices.size() == 13 && division->getIndex() == 0,
            "Host clock choice shifted or lost its Free default");
    fx->setPlayHead(&tempo);
    fx->setCurrentProgram(7);
    set(*fx, "predelay", 90.f);
    const auto manual = impulse(*fx, 48000, 193, 15000, 0);
    set(*fx, "predelay", 18.f);
    set(*fx, "preDelaySync", 3.f);
    const auto synced = impulse(*fx, 48000, 127, 15000, 0);
    require(difference(manual, synced) == 0., "Dotted 32nd clock, initial tap or block invariance");
    require(difference(synced, impulse(*fx, 48000, 257, 15000, 0)) == 0., "Clock depends on block size");
    const auto doubleRate = impulse(*fx, 96000, 251, 30000, 0);
    set(*fx, "preDelaySync", 0.f);
    set(*fx, "predelay", 90.f);
    require(difference(doubleRate, impulse(*fx, 96000, 127, 30000, 0)) == 0., "Clock mishandled sample rate");

    tempo.bpm = std::numeric_limits<double>::quiet_NaN();
    set(*fx, "predelay", 18.f);
    set(*fx, "preDelaySync", 3.f);
    const auto noTempo = impulse(*fx, 48000, 193, 15000, 0);
    set(*fx, "preDelaySync", 0.f);
    require(difference(noTempo, impulse(*fx, 48000, 127, 15000, 0)) == 0., "Missing tempo did not use Free time");

    tempo.bpm = 20.;
    set(*fx, "preDelaySync", 12.f);
    const auto capped = impulse(*fx, 96000, 257, 198000, 0);
    require(capped.getMagnitude(0, 192000) == 0.f && capped.getMagnitude(192000, 6000) > .05f,
            "Slow tempo read beyond the two-second tap limit");

    constexpr int switchAt = 12000;
    AudioBuffer<float> source(2, 19000);
    source.clear();
    for (int i = 0; i < source.getNumSamples(); ++i)
        source.setSample(0, i, .5f * std::sin(float(i) * .044f));
    set(*fx, "preDelaySync", 5.f);
    tempo.bpm = 125.;
    const auto before = render(*fx, source, 144);
    tempo.bpm = 100.;
    const auto after = render(*fx, source, 257);
    tempo.bpm = 125.;
    AudioBuffer<float> change(source);
    fx->prepareToPlay(48000., 239);
    process(*fx, change, 239, 0, switchAt);
    tempo.bpm = 100.;
    process(*fx, change, 239, switchAt, source.getNumSamples());
    require(difference(before, after) > .05, "Live tempo change had no effect");
    for (int c = 0; c < change.getNumChannels(); ++c)
    {
        for (int i = 0; i <= switchAt + 48; ++i)
            require(change.getSample(c, i) == before.getSample(c, i), "Tempo jump moved the active tap abruptly");
        for (int i = switchAt + 3600; i < change.getNumSamples(); ++i)
            require(std::abs(change.getSample(c, i) - after.getSample(c, i)) < 1.e-6f,
                    "Crossfade did not settle on the new tempo");
    }

    auto &halo = dynamic_cast<halo::Processor &>(*fx);
    require(halo.syncedPreDelaySeconds() == .15 && fx->getLatencySamples() == 0,
            "Displayed sync time or dry latency changed");
    MemoryBlock state;
    fx->getStateInformation(state);
    set(*fx, "preDelaySync", 0.f);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(halo.value(halo::preDelaySync) == 5.f && fx->getCurrentProgram() == 7, "Clock state did not recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    old.removeChild(old.getChildWithProperty("id", "preDelaySync"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(halo.value(halo::preDelaySync) == 0.f && halo.value(halo::preDelay) == 18.f &&
            fx->getCurrentProgram() == 7, "Legacy recall did not reset the clock to Free");
    set(*fx, "preDelaySync", 11.f);
    fx->setCurrentProgram(0);
    require(halo.value(halo::preDelaySync) == 0.f, "Factory Program inherited a synced clock");
}

void checkEarlyReflectionPan()
{
    auto fx = createBuiltin("reverb");
    auto *pan = dynamic_cast<RangedAudioParameter *>(fx->getParameters()[15]);
    require(pan && pan->getParameterID() == "earlyPan" &&
            pan->getVersionHint() == 4 && pan->getDefaultValue() == .5f &&
            pan->convertFrom0to1(0.f) == -100.f && pan->convertFrom0to1(1.f) == 100.f,
            "Early pan host mapping");
    fx->setCurrentProgram(7);
    set(*fx, "width", 100.f);
    const auto source = phrase(2);
    auto renderAt = [&](float position, int block)
    {
        set(*fx, "earlyPan", position);
        return render(*fx, source, block);
    };
    const auto center = renderAt(0.f, 127);
    const auto left = renderAt(-100.f, 193);
    const auto right = renderAt(100.f, 251);
    require(left.getMagnitude(0, 0, left.getNumSamples()) > .05f &&
            left.getMagnitude(1, 0, left.getNumSamples()) < 1.e-7f &&
            right.getMagnitude(1, 0, right.getNumSamples()) > .05f &&
            right.getMagnitude(0, 0, right.getNumSamples()) < 1.e-7f, "Hard pan did not move the early field");

    set(*fx, "balance", 43.f);
    set(*fx, "mix", 68.f);
    const auto blendCenter = renderAt(0.f, 127);
    const auto blendLeft = renderAt(-82.f, 193);
    for (int i = 0; i < source.getNumSamples(); ++i)
    {
        auto sum = [i](const AudioBuffer<float> &b) { return b.getSample(0, i) + b.getSample(1, i); };
        require(std::abs(sum(center) - sum(left)) < 2.e-7f && std::abs(sum(center) - sum(right)) < 2.e-7f &&
                std::abs(sum(blendCenter) - sum(blendLeft)) < 2.e-7f, "Pan changed the mono fold sum");
    }
    require(difference(blendCenter, blendLeft) > .02, "Pan did not reach the mixed insert");
    set(*fx, "balance", 100.f);
    require(difference(renderAt(0.f, 127), renderAt(100.f, 193)) == 0., "Pan moved the late reverb");
    set(*fx, "mix", 0.f);
    require(difference(source, renderAt(100.f, 193)) == 0., "Pan moved the dry signal");
    set(*fx, "mix", 100.f);
    set(*fx, "balance", 0.f);
    set(*fx, "width", 0.f);
    require(difference(renderAt(0.f, 127), renderAt(-100.f, 193)) == 0., "Zero width did not fold panned early reflections");

    set(*fx, "width", 100.f);
    constexpr int switchAt = 7200;
    auto moving = [&](int block)
    {
        set(*fx, "earlyPan", 0.f);
        fx->prepareToPlay(48000., block);
        AudioBuffer<float> result(source);
        process(*fx, result, block, 0, switchAt);
        set(*fx, "earlyPan", 100.f);
        process(*fx, result, block, switchAt, source.getNumSamples());
        return result;
    };
    const auto motion = moving(197);
    require(difference(motion, moving(239)) == 0., "Pan smoothing depends on block layout");
    for (int c = 0; c < source.getNumChannels(); ++c)
        for (int i = 0; i < source.getNumSamples(); ++i)
        {
            const auto amount = jlimit(0.f, 1.f, float(i - switchAt + 1) / 1200.f);
            const auto from = center.getSample(c, i);
            const auto expected = from + amount * (right.getSample(c, i) - from);
            require(std::abs(motion.getSample(c, i) - expected) < 1.e-6f, "Pan automation failed its 25 ms ramp");
        }

    auto buses = fx->getBusesLayout();
    buses.inputBuses.set(0, AudioChannelSet::mono());
    buses.outputBuses.set(0, AudioChannelSet::mono());
    require(fx->setBusesLayout(buses), "Mono bus unavailable");
    const auto monoSource = phrase(1);
    const auto monoRight = render(*fx, monoSource, 193);
    set(*fx, "earlyPan", -100.f);
    const auto monoLeft = render(*fx, monoSource, 127);
    for (int i = 0; i < monoSource.getNumSamples(); ++i)
        require(monoLeft.getSample(0, i) == monoRight.getSample(0, i), "Pan changed the mono bus");

    auto &processor = dynamic_cast<halo::Processor &>(*fx);
    set(*fx, "earlyPan", -73.5f);
    MemoryBlock state;
    fx->getStateInformation(state);
    set(*fx, "earlyPan", 40.f);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(processor.value(halo::earlyPan) == -73.5f && fx->getCurrentProgram() == 7, "Early pan state recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    old.removeChild(old.getChildWithProperty("id", "earlyPan"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(processor.value(halo::earlyPan) == 0.f && fx->getCurrentProgram() == 7,
            "An old state inherited active early pan");
    set(*fx, "earlyPan", -80.f);
    fx->setCurrentProgram(0);
    require(processor.value(halo::earlyPan) == 0.f, "A Factory Program inherited active early pan");
}

void checkLateWidth()
{
    auto fx = createBuiltin("reverb");
    auto &reverb = dynamic_cast<halo::Processor &>(*fx);
    const auto &parameters = fx->getParameters();
    auto *control = dynamic_cast<RangedAudioParameter *>(parameters[18]);
    require(parameters.size() >= 19 && control && control->getParameterID() == "lateWidth" &&
                control->getVersionHint() == 7 && control->convertFrom0to1(0.f) == 0.f &&
                control->convertFrom0to1(1.f) == 150.f && reverb.value(halo::lateWidth) == 100.f,
            "Late width changed the host layout or its neutral setting");
    set(*fx, "earlyPan", -67.f);
    set(*fx, "width", 113.f);
    for (int rate : {48000, 96000})
    {
        const int samples = rate / 2;
        auto atWidth = [&](float value, int block) {
            set(*fx, "lateWidth", value);
            return impulse(*fx, rate, block, samples, 0);
        };
        set(*fx, "balance", 67.f);
        const auto normal = atWidth(100.f, 127);
        const auto wide = atWidth(150.f, 251);
        const auto narrow = atWidth(0.f, 193);
        const auto wideChange = difference(normal, wide), narrowChange = difference(normal, narrow);
        require(wideChange > .001 && narrowChange > .002, "Late width did not reach the wet field at " +
                String(rate) + " Hz (" + String(wideChange, 6) + ", " + String(narrowChange, 6) + ")");
        const auto beforeLate = int(.030 * rate);
        require(normal.getMagnitude(0, beforeLate) > .03f, "The early-width comparison missed the reflections");
        for (int i = 0; i < samples; ++i)
        {
            if (i < beforeLate)
                for (int c : {0, 1})
                    require(normal.getSample(c, i) == wide.getSample(c, i) &&
                                normal.getSample(c, i) == narrow.getSample(c, i),
                            "Late width moved the early response or pre-delay");
            auto sum = [&](const auto &audio) {
                return audio.getSample(0, i) + audio.getSample(1, i);
            };
            require(std::abs(sum(wide) - sum(normal)) < 2.e-7f &&
                        std::abs(sum(narrow) - sum(normal)) < 2.e-7f,
                    "Late width changed the wet mono fold");
        }
        set(*fx, "balance", 0.f);
        const auto earlyOnly = atWidth(100.f, 127);
        require(difference(earlyOnly, atWidth(0.f, 193)) == 0. &&
                    difference(earlyOnly, atWidth(150.f, 251)) == 0.,
                "Late width moved the reflection-only endpoint");
        set(*fx, "balance", 100.f);
        const auto lateOnly = atWidth(100.f, 127);
        const auto lateWide = atWidth(150.f, 251);
        const auto lateCenter = atWidth(0.f, 193);
        for (int i = 0; i < samples; ++i)
        {
            auto side = [&](const auto &audio) {
                return audio.getSample(0, i) - audio.getSample(1, i);
            };
            require(std::abs(side(lateCenter)) < 2.e-7f &&
                        std::abs(side(lateWide) - 1.5f * side(lateOnly)) < 2.e-7f,
                    "Late field did not follow its stated width");
        }
    }

    const auto source = phrase(2);
    set(*fx, "balance", 71.f);
    set(*fx, "mix", 58.f);
    set(*fx, "lateWidth", 100.f);
    const auto before = render(*fx, source, 127);
    set(*fx, "lateWidth", 35.f);
    const auto after = render(*fx, source, 251);
    constexpr int switchAt = 7200;
    auto moving = [&](int block) {
        set(*fx, "lateWidth", 100.f);
        fx->prepareToPlay(48000., block);
        AudioBuffer<float> result(source);
        process(*fx, result, block, 0, switchAt);
        set(*fx, "lateWidth", 35.f);
        process(*fx, result, block, switchAt, result.getNumSamples());
        return result;
    };
    const auto automated = moving(197);
    require(difference(automated, moving(239)) == 0., "Late width smoothing depends on block layout");
    double rampResidual = 0.;
    for (int c : {0, 1})
        for (int i = 0; i < source.getNumSamples(); ++i)
        {
            const auto amount = jlimit(0.f, 1.f, float(i - switchAt + 1) / 1200.f);
            const auto initial = before.getSample(c, i);
            const auto expected = initial + amount * (after.getSample(c, i) - initial);
            rampResidual = std::max(rampResidual, std::abs(double(automated.getSample(c, i)) - expected));
        }
    require(rampResidual < 2.e-6, "Late width automation did not follow its 25 ms ramp (" +
                String(rampResidual, 9) + " FS)");
    set(*fx, "width", 0.f);
    const auto centered = render(*fx, source, 127);
    set(*fx, "lateWidth", 150.f);
    require(difference(centered, render(*fx, source, 193)) == 0., "Late width bypassed global width zero");
    set(*fx, "width", 113.f);

    set(*fx, "lateWidth", 35.f);
    MemoryBlock state;
    fx->getStateInformation(state);
    auto recalled = createBuiltin("reverb");
    recalled->setStateInformation(state.getData(), int(state.getSize()));
    require(difference(after, render(*recalled, source, 193)) == 0., "Active late width did not recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    old.removeChild(old.getChildWithProperty("id", "lateWidth"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(reverb.value(halo::lateWidth) == 100.f && difference(before, render(*fx, source, 193)) == 0.,
            "An old state retained the previously active late width");
    set(*fx, "lateWidth", 150.f);
    fx->setCurrentProgram(2);
    require(reverb.value(halo::lateWidth) == 100.f, "A factory Program retained active late width");

    auto buses = fx->getBusesLayout();
    buses.inputBuses.set(0, AudioChannelSet::mono());
    buses.outputBuses.set(0, AudioChannelSet::mono());
    require(fx->setBusesLayout(buses), "Mono layout unavailable");
    const auto mono = phrase(1);
    const auto baseline = render(*fx, mono, 127);
    set(*fx, "lateWidth", 0.f);
    const auto collapsed = render(*fx, mono, 251);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        require(baseline.getSample(0, i) == collapsed.getSample(0, i), "Late width changed the native mono bus");
}

struct OrbitGrid
{
    double bpm = 132., beat = 6.35, downbeat = 5.;
    int numerator = 7, denominator = 8, barNumber = 9;
    bool connected = true;
    double barLength() const { return 4. * numerator / denominator; }
    double at(int frame, int rate) const { return beat + frame * bpm / (60. * rate); }
};

AudioBuffer<float> orbitPrint(AudioProcessor& fx, const AudioBuffer<float>& input, const OrbitGrid& grid,
                              int rate, int block, bool seek = false, bool turnOff = false)
{
    struct Head final : AudioPlayHead
    {
        PositionInfo position;
        Optional<PositionInfo> getPosition() const override { return position; }
    } head;
    fx.setPlayHead(grid.connected ? &head : nullptr);
    fx.setRateAndBufferSizeDetails(rate, block);
    fx.prepareToPlay(rate, block);
    AudioBuffer<float> result(input);
    MidiBuffer midi;
    constexpr int transition = 16000;
    for (int start = 0; start < result.getNumSamples();)
    {
        if (turnOff && start == transition) set(fx, "lateOrbitDepth", 0.f);
        const auto beat = grid.at(start, rate) + (seek && start >= transition ? 2.3 : 0.);
        const auto bar = int(std::floor((beat - grid.downbeat) / grid.barLength()));
        head.position.setBpm(grid.bpm);
        head.position.setIsPlaying(true);
        head.position.setTimeSignature(AudioPlayHead::TimeSignature{grid.numerator, grid.denominator});
        head.position.setPpqPosition(beat);
        head.position.setPpqPositionOfLastBarStart(grid.downbeat + bar * grid.barLength());
        head.position.setBarCount(grid.barNumber + bar);
        head.position.setTimeInSamples(start);
        int frames = std::min(block, result.getNumSamples() - start);
        if ((seek || turnOff) && start < transition) frames = std::min(frames, transition - start);
        AudioBuffer<float> part(result.getArrayOfWritePointers(), input.getNumChannels(), start, frames);
        fx.processBlock(part, midi);
        start += frames;
    }
    fx.releaseResources();
    fx.setPlayHead(nullptr);
    return result;
}

void orbitPlate(AudioProcessor &fx, float amount, int cycle, float offset)
{
    duckPlate(fx, 0.f, 240.f);
    for (const auto &setting : {std::pair{"balance", 100.f}, {"width", 100.f}, {"lateWidth", 0.f},
                                {"lateOrbitDepth", amount}, {"lateOrbitPeriod", float(cycle)}, {"lateOrbitPhase", offset}})
        set(fx, setting.first, setting.second);
}

void checkLateOrbit()
{
    auto fx = createBuiltin("reverb");
    const auto& params = fx->getParameters();
    const auto* depth = dynamic_cast<RangedAudioParameter*>(params[19]);
    const auto* period = dynamic_cast<AudioParameterChoice*>(params[20]);
    const auto* phase = dynamic_cast<RangedAudioParameter*>(params[21]);
    require(depth && depth->getParameterID() == "lateOrbitDepth" && depth->getVersionHint() == 8 &&
                depth->isAutomatable() && depth->convertFrom0to1(depth->getDefaultValue()) == 0.f &&
                depth->convertFrom0to1(1.f) == 100.f && period && period->getParameterID() == "lateOrbitPeriod" &&
                period->choices == StringArray{"1/4", "1/2", "1 bar", "2 bars", "4 bars"} && period->getIndex() == 2 &&
                phase && phase->getParameterID() == "lateOrbitPhase" && phase->getDefaultValue() == 0.f &&
                phase->convertFrom0to1(1.f) == 360.f, "Late orbit appended the wrong automation parameters");
    const auto input = phrase(2);
    const OrbitGrid grid;
    for (auto rate : {48000, 96000})
        for (int choice : {0, 1, 2, 3, 4})
        {
            orbitPlate(*fx, 0.f, choice, 0.f);
            const auto centre = orbitPrint(*fx, input, grid, rate, 127);
            orbitPlate(*fx, 80.f, choice, 0.f);
            const auto moving = orbitPrint(*fx, input, grid, rate, 251);
            require(difference(moving, orbitPrint(*fx, input, grid, rate, 127)) < 1.e-7,
                    "Grid motion followed buffer partitions");
            const int bars = choice >= 2 ? 1 << (choice - 2) : 0;
            const auto cycle = bars > 0 ? bars * grid.barLength() : double(choice + 1);
            const double origin = bars > 0 ? grid.downbeat - (grid.barNumber % bars) * grid.barLength() : 0.;
            float moved = 0.f;
            for (int i = 0; i < moving.getNumSamples(); ++i)
            {
                const auto sample = centre.getSample(0, i), a = moving.getSample(0, i), b = moving.getSample(1, i);
                const auto pan = .8 * std::sin(MathConstants<double>::twoPi * (grid.at(i, rate) - origin) / cycle);
                require(std::abs((a + b) - 2.f * sample) < 2.e-7f &&
                        std::abs(.5f * (b - a) - pan * sample) < 1.e-6,
                        "Orbit moved the mono sum or missed the host grid and 7/8 bar count");
                moved = std::max(moved, std::abs(a - sample));
            }
            require(moved > .002f, "The late tail did not audibly move");
        }

    const OrbitGrid fallback{120., 0., 0., 4, 4, 0, false};
    orbitPlate(*fx, 80.f, 0, 0.f);
    const auto free = orbitPrint(*fx, input, fallback, 48000, 173);
    require(difference(free, orbitPrint(*fx, input, fallback, 48000, 257)) < 1.e-7,
            "Tempo fallback changed with host buffer");
    set(*fx, "lateOrbitPhase", 180.f);
    const auto opposite = orbitPrint(*fx, input, fallback, 48000, 251);
    for (int i = 0; i < free.getNumSamples(); ++i)
        require(std::abs(free.getSample(0, i) - opposite.getSample(1, i)) < 1.e-7f,
                "Opposite free-running phases did not mirror the centered tail");

    orbitPlate(*fx, 92.f, 1, 33.f);
    const auto original = orbitPrint(*fx, input, grid, 48000, 173);
    const auto seek = orbitPrint(*fx, input, grid, 48000, 173, true);
    const auto moved = difference(original, seek);
    const auto buffered = difference(seek, orbitPrint(*fx, input, grid, 48000, 251, true));
    const auto jump = std::abs(seek.getSample(0, 16000) - original.getSample(0, 16000));
    require(moved > .004 && buffered < 1.e-7 && jump < 1.e-5f,
            "Orbit seek change " + String(moved, 9) + ", partition error " + String(buffered, 9) +
                ", boundary step " + String(jump, 9));
    const auto released = orbitPrint(*fx, input, grid, 48000, 173, false, true);
    set(*fx, "lateOrbitDepth", 0.f);
    const auto unmoved = orbitPrint(*fx, input, grid, 48000, 173);
    for (int i = 17300; i < released.getNumSamples(); ++i)
        require(released.getSample(0, i) == unmoved.getSample(0, i) &&
                    released.getSample(1, i) == unmoved.getSample(1, i),
                "Orbit wrote movement into the recirculating tail");

    for (const auto& setting : {std::pair{"balance", 0.f}, {"width", 0.f}, {"mix", 0.f}})
    {
        orbitPlate(*fx, 0.f, 3, 90.f);
        set(*fx, setting.first, setting.second);
        const auto neutral = orbitPrint(*fx, input, grid, 48000, 173);
        set(*fx, "lateOrbitDepth", 100.f);
        require(difference(neutral, orbitPrint(*fx, input, grid, 48000, 251)) == 0.,
                "Late orbit changed the reflections, zero width, or the dry endpoint");
    }
    auto buses = fx->getBusesLayout();
    buses.inputBuses.set(0, AudioChannelSet::mono());
    buses.outputBuses.set(0, AudioChannelSet::mono());
    require(fx->setBusesLayout(buses), "Mono layout unavailable for orbit isolation");
    const auto mono = phrase(1);
    orbitPlate(*fx, 100.f, 3, 41.f);
    const auto on = orbitPrint(*fx, mono, grid, 48000, 173);
    set(*fx, "lateOrbitDepth", 0.f);
    const auto off = orbitPrint(*fx, mono, grid, 48000, 251);
    for (int i = 0; i < on.getNumSamples(); ++i)
        require(on.getSample(0, i) == off.getSample(0, i), "Late orbit changed the native mono bus");
    set(*fx, "lateOrbitDepth", 79.f);
    MemoryBlock state;
    fx->getStateInformation(state);
    fx->setCurrentProgram(0);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    auto& processor = dynamic_cast<halo::Processor&>(*fx);
    require(std::abs(processor.value(halo::lateOrbitDepth) - 79.f) < .001f &&
            processor.value(halo::lateOrbitPeriod) == 3.f && std::abs(processor.value(halo::lateOrbitPhase) - 41.f) < .001f,
            "Active orbit values did not recall");
    auto earlier = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (auto id : {"lateOrbitDepth", "lateOrbitPeriod", "lateOrbitPhase"})
        earlier.removeChild(earlier.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*earlier.createXml(), state);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(processor.value(halo::lateOrbitDepth) == 0.f && processor.value(halo::lateOrbitPeriod) == 2.f &&
            processor.value(halo::lateOrbitPhase) == 0.f, "An archived preset inherited active late motion");
}

void checkWetDuck()
{
    auto fx = createBuiltin("reverb");
    auto &processor = dynamic_cast<halo::Processor &>(*fx);
    auto *control = dynamic_cast<RangedAudioParameter *>(fx->getParameters()[12]);
    auto *release = dynamic_cast<RangedAudioParameter *>(fx->getParameters()[13]);
    require(control && release && control->getParameterID() == "ducking" &&
            release->getParameterID() == "duckRelease" && control->getVersionHint() == 2,
            "Wet dynamics parameter IDs must follow the twelve legacy IDs");
    auto input = phrase(2);
    duckPlate(*fx, 0, 240);
    const auto clean = render(*fx, input, 127);
    const auto tail = fx->getTailLengthSeconds();
    duckPlate(*fx, 14.f, 240);
    const auto ducked = render(*fx, input, 127);
    require(difference(ducked, render(*fx, input, 231)) == 0., "Wet duck timing depends on callback partition");
    require(ducked.getRMSLevel(0, 8000, 8000) < clean.getRMSLevel(0, 8000, 8000)*.38f &&
            ducked.getRMSLevel(1, 8000, 8000) < clean.getRMSLevel(1, 8000, 8000)*.38f &&
            ducked.getRMSLevel(0, 41000, 3500) > clean.getRMSLevel(0, 41000, 3500)*.92f,
            "Fully wet return did not clear for the right-channel phrase and recover afterwards");
    for (int i = 2000; i < 35000; ++i)
        require(std::abs(clean.getSample(0,i)*ducked.getSample(1,i) -
                         clean.getSample(1,i)*ducked.getSample(0,i)) < 5.e-7f,
                "The dry detector moved the stereo reverb image");
    require(fx->getTailLengthSeconds() == tail && fx->getLatencySamples() == 0, "Duck altered latency or tail geometry");

    set(*fx, "mix", 40.f);
    const auto blended = render(*fx, input, 128);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < input.getNumSamples(); ++i)
            require(std::abs(blended.getSample(ch,i) - (.60f*input.getSample(ch,i) + .40f*ducked.getSample(ch,i))) < 2.e-7f,
                    "Duck level affected the insert's dry path");
    set(*fx, "mix", 0.f);
    require(difference(input, render(*fx, input, 128)) == 0., "Duck affected entirely dry audio");

    const auto atGap = [&] (float milliseconds)
    {
        duckPlate(*fx, 14.f, milliseconds);
        fx->prepareToPlay(48000, 128);
        AudioBuffer<float> test(input);
        process(*fx, test, 128, 0, 23000);
        return processor.duckReductionDb();
    };
    require(atGap(90.) < 1.2f && atGap(650.) > 6.f, "Wet return did not honor the release control");
    duckPlate(*fx, 14.f, 650);
    fx->prepareToPlay(48000, 128);
    AudioBuffer<float> restored(input);
    process(*fx, restored, 128, 0, 22000);
    set(*fx, "ducking", 0.f);
    process(*fx, restored, 128, 22000, 78000);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 23100; i < 78000; ++i)
            require(restored.getSample(ch,i) == clean.getSample(ch,i), "Switching duck off cleared or changed the tail");

    duckPlate(*fx, 14.f, 240);
    set(*fx, "width", 0.f);
    const auto wideBus = render(*fx, phrase(2, false), 197);
    auto buses = fx->getBusesLayout();
    buses.inputBuses.set(0, AudioChannelSet::mono());
    buses.outputBuses.set(0, AudioChannelSet::mono());
    require(fx->setBusesLayout(buses), "Mono layout refused");
    const auto mono = render(*fx, phrase(1), 193);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        require(mono.getSample(0,i) == wideBus.getSample(0,i), "Mono duck did not match the stereo fold");

    MemoryBlock state;
    duckPlate(*fx, 14.f, 650);
    fx->getStateInformation(state);
    auto reopened = createBuiltin("reverb");
    reopened->setStateInformation(state.getData(), int(state.getSize()));
    buses.inputBuses.set(0, AudioChannelSet::stereo());
    buses.outputBuses.set(0, AudioChannelSet::stereo());
    require(fx->setBusesLayout(buses) &&
            difference(render(*reopened, input, 149), render(*fx, input, 239)) < 1.e-6,
            "Wet dynamics state did not recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    for (const auto *id : {"ducking", "duckRelease"})
        old.removeChild(old.getChildWithProperty("id", id), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    reopened->setStateInformation(state.getData(), int(state.getSize()));
    auto &recall = dynamic_cast<halo::Processor &>(*reopened);
    require(recall.value(halo::ducking) == 0.f && std::abs(recall.value(halo::duckRelease)-240.f) < .01f &&
            reopened->getCurrentProgram() == 2, "Legacy state inherited wet duck settings");
}

AudioBuffer<float> addExternalKey(const AudioBuffer<float> &carrier, int keyChannels, bool lastChannel = false)
{
    const auto main = carrier.getNumChannels();
    AudioBuffer<float> inputs(main + keyChannels, carrier.getNumSamples());
    inputs.clear();
    for (int c = 0; c < main; ++c)
        inputs.copyFrom(c, 0, carrier, c, 0, carrier.getNumSamples());
    if (keyChannels > 0)
        for (int i = 23000; i < 37500; ++i)
            inputs.setSample(main + (lastChannel ? keyChannels - 1 : 0), i, lastChannel ? -.82f : .82f);
    return inputs;
}

void checkExternalDuck()
{
    auto fx = createBuiltin("reverb");
    auto &processor = dynamic_cast<halo::Processor &>(*fx);
    auto *source = dynamic_cast<AudioParameterChoice *>(fx->getParameters()[16]);
    require(source && source->getParameterID() == "duckSource" &&
            source->getVersionHint() == 5 && source->getIndex() == 0 &&
            source->choices == StringArray{"Input", "External"}, "External duck host parameter layout");
    require(fx->getBusCount(true) == 2 && fx->getBusCount(false) == 1 &&
            fx->getBus(true, 1)->getName() == "Sidechain" && !fx->getBus(true, 1)->isEnabled(),
            "Sidechain should start disabled");
    auto setKeyLayout = [&](const AudioChannelSet &key)
    {
        auto buses = fx->getBusesLayout();
        buses.inputBuses.set(1, key);
        return fx->setBusesLayout(buses);
    };
    require(!setKeyLayout(AudioChannelSet::create5point1()), "Unexpected multichannel sidechain layout accepted");

    duckPlate(*fx, 0.f, 180.f);
    const auto carrier = phrase(2);
    const auto open = render(*fx, carrier, 127);
    set(*fx, "ducking", 14.f);
    const auto internal = render(*fx, carrier, 193);
    set(*fx, "duckSource", 1.f);
    require(difference(open, render(*fx, carrier, 257)) == 0. && !processor.externalKeyAvailable(),
            "An unconnected external key followed the main input");
    require(setKeyLayout(AudioChannelSet::stereo()), "Stereo key refused");
    const auto leftKey = addExternalKey(carrier, 2);
    const auto rightKey = addExternalKey(carrier, 2, true);
    AudioBuffer<float> silentKey(leftKey);
    silentKey.clear(2, 0, silentKey.getNumSamples());
    require(difference(open, render(*fx, silentKey, 127)) == 0. && processor.externalKeyAvailable(),
            "A silent sidechain did not stay silent");
    const auto ducked = render(*fx, rightKey, 193);
    require(difference(ducked, render(*fx, leftKey, 257)) == 0., "External keys did not use a stereo-linked peak");
    for (int c = 0; c < carrier.getNumChannels(); ++c)
    {
        for (int i = 0; i < 23000; ++i)
            require(ducked.getSample(c, i) == open.getSample(c, i), "The external key followed the carrier before the cue");
        require(ducked.getRMSLevel(c, 26000, 7000) < .29f * open.getRMSLevel(c, 26000, 7000) &&
                ducked.getRMSLevel(c, 61000, 4000) > .98f * open.getRMSLevel(c, 61000, 4000),
                "External duck did not dip and recover the stored tail");
        for (int i = 0; i < ducked.getNumSamples(); ++i)
            require(ducked.getSample(c + 2, i) == rightKey.getSample(c + 2, i), "Halo wrote to the key bus");
    }
    for (int i = 23000; i < 45000; ++i)
        require(std::abs(ducked.getSample(0, i) * open.getSample(1, i) -
                         ducked.getSample(1, i) * open.getSample(0, i)) < 5.e-7f,
                "External key moved the stereo reverb image");

    set(*fx, "duckSource", 0.f);
    require(difference(internal, render(*fx, leftKey, 211)) == 0., "Input mode read the sidechain bus");
    set(*fx, "duckSource", 1.f);
    set(*fx, "mix", 0.f);
    require(difference(carrier, render(*fx, leftKey, 211)) == 0., "External duck touched the dry path");
    set(*fx, "mix", 100.f);
    AudioBuffer<float> keyOnly(rightKey);
    keyOnly.clear(0, 0, keyOnly.getNumSamples());
    keyOnly.clear(1, 0, keyOnly.getNumSamples());
    const auto keyLeak = render(*fx, keyOnly, 211);
    require(keyLeak.getMagnitude(0, 0, keyLeak.getNumSamples()) == 0.f &&
            keyLeak.getMagnitude(1, 0, keyLeak.getNumSamples()) == 0.f, "Key leaked into the reverb network");

    require(setKeyLayout(AudioChannelSet::mono()), "Mono key refused");
    require(difference(ducked, render(*fx, addExternalKey(carrier, 1), 127)) == 0.,
            "Mono key attenuation differed from the stereo key");
    set(*fx, "width", 0.f);
    const auto folded = render(*fx, addExternalKey(phrase(2, false), 1), 127);
    auto layout = fx->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    require(fx->setBusesLayout(layout), "Mono main with mono key refused");
    const auto mono = render(*fx, addExternalKey(phrase(1), 1), 193);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        require(mono.getSample(0, i) == folded.getSample(0, i), "External duck changed on the mono main bus");

    MemoryBlock bytes;
    fx->getStateInformation(bytes);
    set(*fx, "duckSource", 0.f);
    fx->setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(processor.value(halo::duckSource) == 1.f && fx->getCurrentProgram() == 2, "External source recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize())));
    old.removeChild(old.getChildWithProperty("id", "duckSource"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
    fx->setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(processor.value(halo::duckSource) == 0.f && fx->getCurrentProgram() == 2,
            "A pre-sidechain state did not restore Input ducking");
    set(*fx, "duckSource", 1.f);
    fx->setCurrentProgram(0);
    require(processor.value(halo::duckSource) == 0.f, "A stock Program inherited External ducking");
}

AudioBuffer<float> addDetectorTone(const AudioBuffer<float> &carrier, int keyChannels, double hz, bool fromRight = false)
{
    AudioBuffer<float> inputs(carrier.getNumChannels() + keyChannels, carrier.getNumSamples());
    inputs.clear();
    for (int c = 0; c < carrier.getNumChannels(); ++c)
        inputs.copyFrom(c, 0, carrier, c, 0, carrier.getNumSamples());
    const int keyChannel = carrier.getNumChannels() + (fromRight ? keyChannels - 1 : 0);
    const auto phase = MathConstants<double>::twoPi * hz / 48000.;
    for (int i = 23000; i < 46000; ++i)
        inputs.setSample(keyChannel, i, float((fromRight ? -.14 : .14) * std::sin(phase * (i - 23000))));
    return inputs;
}

void checkDetectorHighPass()
{
    auto fx = createBuiltin("reverb");
    auto &processor = dynamic_cast<halo::Processor &>(*fx);
    auto *filter = dynamic_cast<RangedAudioParameter *>(fx->getParameters()[17]);
    require(filter && filter->getParameterID() == "detectorHP" &&
            filter->getVersionHint() == 6 && filter->getDefaultValue() == 0.f && filter->getText(0.f, 32) == "Off" &&
            filter->convertFrom0to1(1.f) == 500.f, "Detector high-pass host mapping or Off default");
    auto buses = fx->getBusesLayout();
    buses.inputBuses.set(1, AudioChannelSet::stereo());
    require(fx->setBusesLayout(buses), "Stereo detector filter key refused");
    duckPlate(*fx, 14.f, 100.f);
    set(*fx, "duckSource", 1.f);
    const auto carrier = phrase(2);
    const auto lowKey = addDetectorTone(carrier, 2, 45.);
    const auto highKey = addDetectorTone(carrier, 2, 1800.);
    auto take = [&](const AudioBuffer<float> &inputs, float hz, int block)
    {
        set(*fx, "detectorHP", hz);
        return render(*fx, inputs, block);
    };
    const auto rawLow = take(lowKey, 0.f, 127), cutLow = take(lowKey, 240.f, 193);
    const auto rawHigh = take(highKey, 0.f, 127), cutHigh = take(highKey, 240.f, 251);
    constexpr int measureAt = 35000, measureFrames = 8000;
    for (int c = 0; c < carrier.getNumChannels(); ++c)
    {
        auto rms = [c](const AudioBuffer<float> &audio) { return audio.getRMSLevel(c, measureAt, measureFrames); };
        require(rms(cutLow) > 1.7f * rms(rawLow), "Detector high-pass did not lift bass-triggered reduction");
        require(std::abs(Decibels::gainToDecibels(rms(cutHigh) / rms(rawHigh))) < .2f,
                "Detector high-pass attenuated the upper key too much");
    }
    const auto opposite = addDetectorTone(carrier, 2, 45., true);
    require(difference(cutLow, take(opposite, 240.f, 257)) == 0., "High-passed key lost stereo linking or polarity");
    for (int i = 24500; i < 46000; ++i)
        require(std::abs(rawLow.getSample(0, i) * cutLow.getSample(1, i) -
                         rawLow.getSample(1, i) * cutLow.getSample(0, i)) < 5.e-7f,
                "Detector filtering moved the stereo wet image");

    constexpr int switchAt = 27000;
    auto automate = [&](int block)
    {
        set(*fx, "detectorHP", 0.f);
        fx->prepareToPlay(48000., block);
        AudioBuffer<float> result(lowKey);
        process(*fx, result, block, 0, switchAt);
        set(*fx, "detectorHP", 240.f);
        process(*fx, result, block, switchAt, result.getNumSamples());
        return result;
    };
    const auto motion = automate(127);
    require(difference(motion, automate(257)) == 0., "Detector cutoff automation depends on block partition");
    for (int c = 0; c < carrier.getNumChannels(); ++c)
    {
        for (int i = 0; i < switchAt; ++i)
            require(motion.getSample(c, i) == rawLow.getSample(c, i), "Detector filter changed audio ahead of automation");
        for (int i = switchAt; i < switchAt + 16; ++i)
            require(std::abs(motion.getSample(c, i) - rawLow.getSample(c, i)) < 1.e-5f,
                    "Detector filter jumped at the automation edge");
        for (int i = measureAt; i < measureAt + measureFrames; ++i)
            require(std::abs(motion.getSample(c, i) - cutLow.getSample(c, i)) < 1.e-6f,
                    "Detector filter did not settle after automation");
    }

    AudioBuffer<float> duplicated(lowKey);
    duplicated.copyFrom(0, 0, lowKey, 2, 0, lowKey.getNumSamples());
    duplicated.clear(1, 0, duplicated.getNumSamples());
    const auto external = take(duplicated, 240.f, 193);
    set(*fx, "duckSource", 0.f);
    require(difference(external, take(duplicated, 240.f, 257)) == 0., "Input and External cutoff response differ");
    set(*fx, "duckSource", 1.f);
    buses.inputBuses.set(1, AudioChannelSet::mono());
    require(fx->setBusesLayout(buses) && difference(cutLow, take(addDetectorTone(carrier, 1, 45.), 240.f, 127)) == 0.,
            "Mono sidechain cutoff response differs");
    set(*fx, "mix", 0.f);
    require(difference(carrier, take(addDetectorTone(carrier, 1, 45.), 240.f, 127)) == 0., "Detector cutoff altered dry audio");
    set(*fx, "mix", 100.f);
    auto invalid = addDetectorTone(carrier, 1, 45.);
    invalid.setSample(2, 29000, std::numeric_limits<float>::quiet_NaN());
    invalid.setSample(2, 31000, std::numeric_limits<float>::max());
    const auto safe = take(invalid, 1.f, 251);
    for (int c = 0; c < carrier.getNumChannels(); ++c)
        for (int i = 0; i < carrier.getNumSamples(); ++i)
            require(std::isfinite(safe.getSample(c, i)), "Unsafe external input poisoned the detector");

    buses.inputBuses.set(1, AudioChannelSet::disabled());
    require(fx->setBusesLayout(buses) && difference(take(carrier, 0.f, 127), take(carrier, 240.f, 257)) == 0.,
            "Filtered External without a key altered the tail");
    set(*fx, "detectorHP", 145.f);
    MemoryBlock bytes;
    fx->getStateInformation(bytes);
    set(*fx, "detectorHP", 500.f);
    fx->setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(processor.value(halo::detectorHP) == 145.f && processor.value(halo::duckSource) == 1.f &&
            fx->getCurrentProgram() == 2, "Detector cutoff or External mode state recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize())));
    old.removeChild(old.getChildWithProperty("id", "detectorHP"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
    fx->setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(processor.value(halo::detectorHP) == 0.f && processor.value(halo::duckSource) == 1.f &&
            fx->getCurrentProgram() == 2, "A legacy External preset did not restore the detector filter to Off");
    set(*fx, "detectorHP", 200.f);
    fx->setCurrentProgram(0);
    require(processor.value(halo::detectorHP) == 0.f, "A stock Program inherited a detector cutoff");
}
} // namespace
namespace
{
constexpr double clubBeat = 60./126., firstRim = .130, targetChange = .151;

AudioBuffer<float> duckTargetFixture(double rate)
{
    AudioBuffer<float> result(4,roundToInt(.96*rate));
    result.clear();
    constexpr auto tau=MathConstants<double>::twoPi;
    for (int i=0;i<result.getNumSamples();++i)
    {
        const auto at=i/rate;
        for (int hit=0;hit<2;++hit)
        {
            const auto rim=at-firstRim-hit*clubBeat;
            const auto kick=at-.068-hit*clubBeat;
            if (rim>=0. && rim<.074)
            {
                const auto note=float(std::exp(-43.*rim)*(.23*std::cos(tau*913.*rim)+.14*std::cos(tau*2461.*rim)));
                result.addSample(hit%2,i,note);
                result.addSample(1-hit%2,i,.37f*note);
            }
            if (kick>=0. && kick<.165)
                result.addSample(3,i,float(.89*std::exp(-11.*kick)*std::cos(tau*65.*kick)));
        }
    }
    return result;
}

void targetSettings(AudioProcessor& fx,float blend,float amount,float target)
{
    auto routing=fx.getBusesLayout();
    routing.inputBuses.set(1,AudioChannelSet::stereo());
    require(fx.setBusesLayout(routing),"The kick fixture could not connect its key");
    duckPlate(fx,amount,174.f);
    for (const auto& [id,value]:std::initializer_list<std::pair<const char*,float>>{
        {"predelay",8.f},{"balance",blend},{"earlyPan",-68.f},{"lateWidth",86.f},
        {"lateOrbitDepth",56.f},{"lateOrbitPeriod",1.f},{"lateOrbitPhase",57.f},
        {"duckSource",1.f},{"detectorHP",0.f},{"duckTarget",target}})
        set(fx,id,value);
}

AudioBuffer<float> targetPrint(AudioProcessor& fx,double rate,int block,
                               const std::function<void()>& automate = {})
{
    struct Head final : AudioPlayHead
    {
        PositionInfo info;
        Optional<PositionInfo> getPosition() const override { return info; }
    } head;
    head.info.setBpm(126.);
    head.info.setIsPlaying(true);
    head.info.setTimeSignature(AudioPlayHead::TimeSignature{4,4});
    head.info.setPpqPositionOfLastBarStart(0.);
    fx.releaseResources();
    fx.setPlayHead(&head);
    fx.setRateAndBufferSizeDetails(rate,512);
    fx.prepareToPlay(rate,512);
    auto output=duckTargetFixture(rate);
    MidiBuffer midi;
    const int change=roundToInt(targetChange*rate);
    for (int at=0;at<output.getNumSamples();)
    {
        head.info.setTimeInSamples(at);
        head.info.setPpqPosition(at/(rate*clubBeat));
        if (at==change && automate) automate();
        int size=std::min(block,output.getNumSamples()-at);
        if (at<change) size=std::min(size,change-at);
        AudioBuffer<float> part(output.getArrayOfWritePointers(),output.getNumChannels(),at,size);
        fx.processBlock(part,midi);
        at+=size;
    }
    fx.setPlayHead(nullptr);
    return output;
}

double wetPower(const AudioBuffer<float>& audio,double rate,double begin,double end)
{
    const auto start=roundToInt(begin*rate), frames=roundToInt((end-begin)*rate);
    double power=0.;
    for (int channel:{0,1})
    {
        const auto rms=audio.getRMSLevel(channel,start,frames);
        power+=double(rms)*rms;
    }
    return power;
}

void checkDuckTarget()
{
    auto unit=createBuiltin("reverb");
    auto* target=dynamic_cast<AudioParameterChoice*>(unit->getParameters()[22]);
    require(target && target->getParameterID()=="duckTarget" && target->getVersionHint()==9 &&
            target->choices==StringArray{"All wet","Late tail"} && target->getIndex()==0 &&
            target->isAutomatable(),"Duck target moved existing controls");
    for (double rate : {48000.,96000.})
    {
        const auto take=[&](float blend,float amount,float scope) {
            targetSettings(*unit,blend,amount,scope);
            return targetPrint(*unit,rate,137);
        };
        const auto openEarly=take(0.f,0.f,0.f), duckEarly=take(0.f,18.f,0.f), preservedEarly=take(0.f,18.f,1.f);
        const auto openTail=take(100.f,0.f,0.f), duckTail=take(100.f,18.f,0.f), keptDuck=take(100.f,18.f,1.f);
        // The kick starts before the rim, so the reflection must be preserved
        // despite an already-engaged duck envelope.
        const auto earlyPower=wetPower(openEarly,rate,.137,.185);
        const auto tailPower=wetPower(openTail,rate,.164,.251);
        require(earlyPower>.000005 && tailPower>.0000001 &&
                wetPower(duckEarly,rate,.137,.185)<.22*earlyPower &&
                wetPower(duckTail,rate,.164,.251)<.25*tailPower &&
                difference(openEarly,preservedEarly)==0. && difference(duckTail,keptDuck)==0.,
                "Late target erased initial reflections or stopped ducking the late tail");
        const auto mixed=take(66.f,18.f,1.f);
        const auto all=take(66.f,18.f,0.f);
        double worst=0.;
        for (int c=0;c<2;++c)
            for (int i=0;i<mixed.getNumSamples();++i)
                worst=std::max(worst,std::abs(double(mixed.getSample(c,i))-
                    (.34*openEarly.getSample(c,i)+.66*duckTail.getSample(c,i))));
        require(worst<3.e-7 && difference(mixed,all)>.012,
                "Mixed target did not retain the early image and the original late orbit");
        const auto source=duckTargetFixture(rate);
        for (int c : {2,3})
            for (int i=0;i<mixed.getNumSamples();++i)
                require(mixed.getSample(c,i)==source.getSample(c,i),"Ducking edited the key input");
        set(*unit,"mix",0.f);
        set(*unit,"duckTarget",1.f);
        require(difference(source,targetPrint(*unit,rate,257))==0. && unit->getLatencySamples()==0,
                "Late target touched the dry signal or added latency");
        const auto turn=[&](int block) {
            targetSettings(*unit,66.f,18.f,0.f);
            return targetPrint(*unit,rate,block,[&]{set(*unit,"duckTarget",1.f);});
        };
        const auto moving=turn(193);
        require(difference(moving,turn(57))<2.e-7 && difference(moving,all)>.006,
                "Duck target automation jumped or depended on callback partitions");
        const auto edge=roundToInt(targetChange*rate);
        for (int i=0;i<edge;++i)
            require(moving.getSample(0,i)==all.getSample(0,i) &&
                    moving.getSample(1,i)==all.getSample(1,i),"Automation changed the signal before the gesture");
    }
    MemoryBlock active;
    unit->getStateInformation(active);
    auto xml=AudioProcessor::getXmlFromBinary(active.getData(),int(active.getSize()));
    require(xml!=nullptr,"Could not save active Duck target");
    auto archive=ValueTree::fromXml(*xml);
    archive.removeChild(archive.getChildWithProperty("id","duckTarget"),nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*archive.createXml(),legacy);
    unit->setStateInformation(legacy.getData(),int(legacy.getSize()));
    require(target->getIndex()==0,"Old state kept late-only ducking");
    unit->setStateInformation(active.getData(),int(active.getSize()));
    require(target->getIndex()==1,"Portable state lost its duck target");
    unit->setCurrentProgram(2);
    require(target->getIndex()==0,"An earlier factory Program inherited late-only ducking");
}
AudioBuffer<float> monoAnchorTone(int rate, double hz)
{
    AudioBuffer<float> input(2, rate * 2);
    for (int i = 0; i < input.getNumSamples(); ++i)
    {
        const auto phase = MathConstants<double>::twoPi * hz * i / rate;
        input.setSample(0, i, float(.41 * std::sin(phase)));
        input.setSample(1, i, float(.22 * std::cos(phase)));
    }
    return input;
}

double sideRms(const AudioBuffer<float>& signal, int first)
{
    double sum = 0.;
    for (int i = first; i < signal.getNumSamples(); ++i)
    {
        const auto side = .5 * (double(signal.getSample(0, i)) - signal.getSample(1, i));
        sum += side * side;
    }
    return std::sqrt(sum / (signal.getNumSamples() - first));
}

void checkLateBassMono()
{
    auto fx = createBuiltin("reverb");
    const auto* cutoff = dynamic_cast<RangedAudioParameter*>(fx->getParameters()[23]);
    require(cutoff && cutoff->getParameterID() == "lateBassMono" && cutoff->getVersionHint() == 10 &&
                cutoff->getDefaultValue() == 0.f && cutoff->isAutomatable(),
            "Late bass mono must append a zero-default cutoff");
    const OrbitGrid timeline;
    for (const auto rate : {44100, 48000, 96000})
    {
        orbitPlate(*fx, 75.f, 1, 180.f);
        set(*fx, "motion", 0.f);
        set(*fx, "lateWidth", 121.f);
        for (const auto frequency : {53., 1437.})
        {
            const auto input = monoAnchorTone(rate, frequency);
            set(*fx, "lateBassMono", 0.f);
            const auto open = orbitPrint(*fx, input, timeline, rate, 179);
            set(*fx, "lateBassMono", 220.f);
            const auto center = orbitPrint(*fx, input, timeline, rate, 251);
            require(difference(center, orbitPrint(*fx, input, timeline, rate, 127)) < 2.e-7,
                    "Late bass mono changes with callback size");
            const double before = sideRms(open, rate), after = sideRms(center, rate), ratio = after / before;
            require(before > .001 && (frequency < 100. ? ratio < .15 : std::abs(ratio - 1.) < .012),
                    "Late bass mono crossover ratio " + String(ratio, 6) + " at " + String(frequency, 0) + " Hz");
            for (int i = 0; i < input.getNumSamples(); ++i)
            {
                const double sumA = double(open.getSample(0, i)) + open.getSample(1, i);
                const double sumB = double(center.getSample(0, i)) + center.getSample(1, i);
                require(std::isfinite(sumB) && std::abs(sumA - sumB) < 2.e-7, "Late bass mono changed the wet mono sum");
            }
        }
    }

    const auto input = phrase(2);
    for (const auto& field : {std::pair{"balance", 0.f}, {"width", 0.f}, {"mix", 0.f}})
    {
        orbitPlate(*fx, 75.f, 1, 180.f);
        set(*fx, "earlyPan", 43.f);
        set(*fx, field.first, field.second);
        const auto off = orbitPrint(*fx, input, timeline, 48000, 127);
        set(*fx, "lateBassMono", 170.f);
        require(difference(off, orbitPrint(*fx, input, timeline, 48000, 223)) == 0.,
                "Late bass mono touched early-only, centered, or dry audio");
    }

    const auto lowSignal = monoAnchorTone(48000, 53.);
    const auto animated = [&](int block, bool automate) {
        orbitPlate(*fx, 50.f, 0, 0.f);
        set(*fx, "lateWidth", 108.f);
        fx->setRateAndBufferSizeDetails(48000, block);
        fx->prepareToPlay(48000, block);
        AudioBuffer<float> out(lowSignal);
        process(*fx, out, block, 0, 22031);
        if (automate) set(*fx, "lateBassMono", 220.f);
        process(*fx, out, block, 22031, 42087);
        if (automate) set(*fx, "lateBassMono", 75.f);
        process(*fx, out, block, 42087, 66003);
        set(*fx, "lateBassMono", 0.f);
        process(*fx, out, block, 66003, out.getNumSamples());
        return out;
    };
    const auto moving = animated(197, true), off = animated(197, false);
    require(difference(moving, animated(271, true)) < 2.e-7 && difference(moving, off) > .005,
            "Cutoff automation did not render consistently");
    for (int c = 0; c < 2; ++c)
        for (int i = 67250; i < moving.getNumSamples(); ++i)
            require(moving.getSample(c, i) == off.getSample(c, i), "Turning off bass mono left a change in the original tail");

    orbitPlate(*fx, 82.f, 1, 33.f);
    const auto original = orbitPrint(*fx, lowSignal, timeline, 48000, 149);
    set(*fx, "lateBassMono", 195.f);
    MemoryBlock state;
    fx->getStateInformation(state);
    auto recall = createBuiltin("reverb");
    recall->setStateInformation(state.getData(), int(state.getSize()));
    const auto& revived = dynamic_cast<const halo::Processor&>(*recall);
    require(revived.value(halo::lateBassMono) == 195.f &&
                difference(orbitPrint(*fx, lowSignal, timeline, 48000, 149), orbitPrint(*recall, lowSignal, timeline, 48000, 149)) == 0.,
            "Active late bass mono did not recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    old.removeChild(old.getChildWithProperty("id", "lateBassMono"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    recall->setStateInformation(state.getData(), int(state.getSize()));
    require(revived.value(halo::lateBassMono) == 0.f && difference(original, orbitPrint(*recall, lowSignal, timeline, 48000, 149)) == 0.,
            "An earlier state retained the active mono anchor");
    set(*recall, "lateBassMono", 500.f);
    recall->setCurrentProgram(4);
    require(revived.value(halo::lateBassMono) == 0.f, "An old factory Program inherited the active cutoff");
}

void checkEarlyWidth()
{
    auto unit = createBuiltin("reverb");
    auto& halo = dynamic_cast<halo::Processor&>(*unit);
    auto* control = dynamic_cast<RangedAudioParameter*>(unit->getParameters()[24]);
    require(control && control->getParameterID() == "earlyWidth" && control->getVersionHint() == 11 &&
                control->isAutomatable() && halo.value(halo::earlyWidth) == 100.f,
            "Early width changed the host layout or its neutral setting");
    const auto source = phrase(2);
    const auto print = [&](float setting, int block) {
        set(*unit, "earlyWidth", setting);
        return render(*unit, source, block);
    };
    set(*unit, "balance", 0.f);
    const auto original = print(100.f, 127);
    const auto narrow = print(0.f, 251);
    const auto spread = print(150.f, 193);
    require(difference(original, narrow) > .001, "The reflection fixture did not reach the early stereo field");
    for (int i = 0; i < source.getNumSamples(); ++i)
    {
        const auto side = [&](const auto& audio) { return audio.getSample(0, i) - audio.getSample(1, i); };
        const auto sum = [&](const auto& audio) { return audio.getSample(0, i) + audio.getSample(1, i); };
        require(std::abs(side(narrow)) < 2.e-7 && std::abs(side(spread) - 1.5f * side(original)) < 2.e-7 &&
                    std::abs(sum(narrow) - sum(original)) < 2.e-7 && std::abs(sum(spread) - sum(original)) < 2.e-7,
                "Early width did not scale the reflections independently of the wet mid");
    }
    set(*unit, "balance", 100.f);
    const auto tail = print(100.f, 127);
    require(difference(tail, print(0.f, 193)) == 0. && difference(tail, print(150.f, 251)) == 0.,
            "Early width changed the tail-only response");

    targetSettings(*unit, 67.f, 12.f, 1.f);
    set(*unit, "earlyWidth", 100.f);
    const auto ducked = targetPrint(*unit, 48000., 127);
    set(*unit, "earlyWidth", 26.f);
    const auto duckedNarrow = targetPrint(*unit, 48000., 193);
    require(difference(ducked, duckedNarrow) > .001, "Early width did not reach the panned, separately ducked mix");
    for (int i = 0; i < ducked.getNumSamples(); ++i)
        require(std::abs(ducked.getSample(0, i) + ducked.getSample(1, i) -
                         duckedNarrow.getSample(0, i) - duckedNarrow.getSample(1, i)) < 3.e-7,
                "Changing the early width changed the mono mix during late-tail ducking");
    const auto automate = [&](int block) {
        set(*unit, "earlyWidth", 100.f);
        return targetPrint(*unit, 48000., block, [&] { set(*unit, "earlyWidth", 26.f); });
    };
    require(difference(automate(127), automate(251)) == 0., "Early width automation depends on callback partitioning");

    MemoryBlock state;
    unit->getStateInformation(state);
    set(*unit, "earlyWidth", 140.f);
    unit->setStateInformation(state.getData(), int(state.getSize()));
    require(halo.value(halo::earlyWidth) == 26.f && difference(duckedNarrow, targetPrint(*unit, 48000., 251)) == 0.,
            "Active early width did not recall sample for sample");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize())));
    old.removeChild(old.getChildWithProperty("id", "earlyWidth"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    unit->setStateInformation(state.getData(), int(state.getSize()));
    require(halo.value(halo::earlyWidth) == 100.f && difference(ducked, targetPrint(*unit, 48000., 193)) == 0.,
            "An earlier state retained its active early-width edit");
    set(*unit, "earlyWidth", 0.f);
    unit->setCurrentProgram(7);
    require(halo.value(halo::earlyWidth) == 100.f, "An old factory program inherited a width edit");
}

void checkEarlyTiming()
{
    auto unit = createBuiltin("reverb");
    auto& processor = dynamic_cast<halo::Processor&>(*unit);
    auto* p = dynamic_cast<RangedAudioParameter*>(unit->getParameters()[25]);
    require(p && p->getParameterID() == "earlyTimingMs" && p->getVersionHint() == 12 && p->isAutomatable() &&
                processor.value(halo::earlyTiming) == 0.f && p->getText(.5f, 32) == "Off",
            "Early timing displaced an earlier control or lost its Off default");
    for (const auto& [id, value] : {std::pair{"predelay", 0.f}, {"balance", 0.f}, {"mix", 100.f}, {"width", 100.f},
                                  {"earlyWidth", 100.f}, {"earlyPan", 0.f}, {"ducking", 0.f}})
        set(*unit, id, value);
    for (int rate : {48000, 96000})
    {
        const auto print = [&](float offset) {
            set(*unit,"earlyTimingMs",offset);
            return impulse(*unit,rate,193,12000,0);
        };
        const auto blank = print(0.f);
        const auto rightLate = print(12.f), leftLate = print(-12.f);
        const int samples = rate * 12 / 1000;
        for (int channel : {0,1})
        {
            const auto& moved = channel == 0 ? leftLate : rightLate;
            const auto& stationary = channel == 0 ? rightLate : leftLate;
            require(blank.getMagnitude(channel,0,11000) > .005f && moved.getMagnitude(channel,0,samples) == 0.f,
                    "The early reflection was missing or preceded the selected delay");
            for (int i = 0; i < 12000 - samples; ++i)
                require(std::abs(moved.getSample(channel,i + samples) - blank.getSample(channel,i)) < 1.e-7f &&
                            std::abs(stationary.getSample(channel,i) - blank.getSample(channel,i)) < 1.e-7f,
                        "Early timing did not delay exactly one speaker, or its sign reversed incorrectly");
        }
    }

    const auto source = phrase(2);
    set(*unit,"balance",100.f);
    set(*unit,"earlyTimingMs",0.f);
    const auto tail = render(*unit,source,193);
    set(*unit,"earlyTimingMs",24.f);
    require(difference(tail,render(*unit,source,127)) == 0.,"Early timing moved the late-only network");
    set(*unit,"mix",0.f);
    require(difference(source,render(*unit,source,211)) == 0.,"Early timing moved dry audio");

    set(*unit,"mix",100.f);
    set(*unit,"balance",38.f);
    auto mono = createBuiltin("reverb");
    auto layout = mono->getBusesLayout();
    layout.inputBuses.set(0,AudioChannelSet::mono());
    layout.outputBuses.set(0,AudioChannelSet::mono());
    require(mono->setBusesLayout(layout),"Could not prepare a mono Halo");
    const auto monoPhrase = phrase(1);
    const auto monoOff = render(*mono,monoPhrase,193);
    set(*mono,"earlyTimingMs",-24.f);
    const auto monoOn = render(*mono,monoPhrase,211);
    for (int i = 0; i < monoPhrase.getNumSamples(); ++i)
        require(monoOff.getSample(0,i) == monoOn.getSample(0,i),"Early timing changed mono layout");

    const auto gesture = [&](int block,bool edit) {
        set(*unit,"earlyTimingMs",0.f);
        unit->prepareToPlay(48000.,block);
        auto signal = source;
        std::array changes{std::pair{0,0.f},std::pair{5851,13.f},std::pair{8491,0.f},
                           std::pair{11203,-14.f},std::pair{13657,0.f},
                           std::pair{signal.getNumSamples(),0.f}};
        MidiBuffer midi;
        for (size_t i = 0; i + 1 < changes.size(); ++i)
        {
            if (edit) set(*unit,"earlyTimingMs",changes[i].second);
            for (int at = changes[i].first; at < changes[i+1].first; at += block)
            {
                AudioBuffer<float> slice(signal.getArrayOfWritePointers(),2,at,std::min(block,changes[i+1].first - at));
                unit->processBlock(slice,midi);
            }
        }
        return signal;
    };
    const auto off = gesture(127,false), automated = gesture(193,true);
    require(difference(automated,gesture(257,true)) == 0. && difference(automated,off) > .005,
            "Early timing automation depended on block partition or made no audible change");
    for (int channel : {0,1})
    {
        for (int i : {5851,8491,11203,13657})
            require(std::abs(automated.getSample(channel,i) - automated.getSample(channel,i-1)) < .03f,
                    "Crossing zero created a discontinuity");
        for (int i = 15100; i < source.getNumSamples(); ++i)
            require(automated.getSample(channel,i) == off.getSample(channel,i),"Returning to zero changed the rest of the room");
    }

    set(*unit,"earlyTimingMs",-18.f);
    const auto active = render(*unit,source,127);
    MemoryBlock saved;
    unit->getStateInformation(saved);
    auto restored = createBuiltin("reverb");
    auto& recalled = dynamic_cast<halo::Processor&>(*restored);
    restored->setStateInformation(saved.getData(),int(saved.getSize()));
    require(recalled.value(halo::earlyTiming) == -18.f && difference(active,render(*restored,source,193)) == 0.,
            "Active Early timing did not recall");
    auto previous = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize())));
    previous.removeChild(previous.getChildWithProperty("id","earlyTimingMs"),nullptr);
    AudioProcessor::copyXmlToBinary(*previous.createXml(),saved);
    restored->setStateInformation(saved.getData(),int(saved.getSize()));
    require(recalled.value(halo::earlyTiming) == 0.f && difference(off,render(*restored,source,193)) == 0.,
            "An archived patch inherited active Early timing");
    set(*restored,"earlyTimingMs",20.f);
    restored->setCurrentProgram(5);
    require(recalled.value(halo::earlyTiming) == 0.f,"Factory recall inherited a custom Early timing");
}
}

void checkHalo()
{
    auto fx = createBuiltin("reverb");
    require(fx && fx->getName() == "Halo Reverb" && fx->getNumPrograms() == 8, "Factory registration");
    require(fx->getLatencySamples() == 0, "The dry path must be immediate");
    checkHostBypass();
    checkWetDuck();
    checkExternalDuck();
    checkDetectorHighPass();
    checkPreDelayClock();
    checkEarlyReflectionPan();
    checkLateWidth();
    checkLateOrbit();
    checkDuckTarget();
    checkLateBassMono();
    checkEarlyWidth();
    checkEarlyTiming();
    fx->setCurrentProgram(0);
    for (auto x :
         {std::pair{"air", 1.f}, {"bass", 1.f}, {"motion", 0.f}, {"balance", 100.f}, {"predelay", 0.f}})
        set(*fx, x.first, x.second);
    for (int fs : {44100, 48000, 96000})
    {
        for (float target : {.48f, 2.f})
        {
            set(*fx, "decay", target);
            auto ir = impulse(*fx, fs, 251, int(fs * (target * 1.6f + .1f)), 0);
            auto t20 = decayT20(ir, fs);
            require(std::abs(t20 - target) < target * .08, "Requested " + String(target, 2) +
                                                               " s measured " + String(t20, 4) + " s at " +
                                                               String(fs));
            require(ir.getRMSLevel(1, 0, ir.getNumSamples()) > .0001,
                    "Left excitation failed to reach the right tail");
        }
    }
    fx->setCurrentProgram(2);
    auto l = impulse(*fx, 48000, 127, 96000, 0);
    auto same = impulse(*fx, 48000, 256, 96000, 0);
    require(difference(l, same) == 0, "Wet output depends on host block boundaries");
    auto r = impulse(*fx, 48000, 256, 96000, 1);
    require(difference(l, r) > .01, "Stereo inputs collapse before processing");
    set(*fx, "width", 0);
    auto mono = impulse(*fx, 48000, 256, 96000, 1);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        require(mono.getSample(0, i) == mono.getSample(1, i), "Width zero failed mono fold");
    set(*fx, "mix", 0);
    auto dry = impulse(*fx, 48000, 17, 4800, 1);
    require(dry.getSample(1, 0) == .5f && dry.getMagnitude(1, 1, 4799) == 0 &&
                dry.getMagnitude(0, 0, 4800) == 0,
            "Dry endpoint changes signal");
    fx->setCurrentProgram(7);
    auto near = impulse(*fx, 48000, 190, 9600, 0);
    set(*fx, "predelay", 62.5f);
    auto far = impulse(*fx, 48000, 64, 12600, 0);
    require(far.getMagnitude(0, 3000) == 0, "Signal leaked into pre-delay");
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 9600; ++i)
            require(std::abs(far.getSample(c, i + 3000) - near.getSample(c, i)) < 2.e-7f,
                    "Pre-delay shifts changed the reflection pattern");
    auto prior = fx->getCurrentProgram();
    MemoryBlock state;
    fx->getStateInformation(state);
    fx->setCurrentProgram(4);
    fx->setStateInformation(state.getData(), int(state.getSize()));
    require(fx->getCurrentProgram() == prior && difference(far, impulse(*fx, 48000, 511, 12600, 0)) < 1.e-6,
            "Edited preset recall");
    std::unique_ptr<AudioProcessorEditor> editor(fx->createEditor());
    require(editor && editor->getWidth() >= 680, "Native editor");
    editor->setSize(680, 523);
    const auto controls = editor->getChildren();
    const auto tail = std::find_if(controls.begin(), controls.end(), [](auto *child) {
        return child->getTitle() == "Late width";
    });
    auto *slider = tail == controls.end() ? nullptr : dynamic_cast<Slider *>(*tail);
    require(slider && slider->isVisible() && slider->getWidth() >= 130 && slider->getHeight() >= 18 &&
                editor->getLocalBounds().contains(slider->getBounds()) &&
                editor->getComponentAt(slider->getBounds().getCentre()) != editor.get(),
            "Late width slider is inaccessible at the minimum editor size");
    slider->setValue(144.f, sendNotificationSync);
    require(dynamic_cast<halo::Processor &>(*fx).value(halo::lateWidth) == 144.f,
            "Late width slider did not write the host parameter");
    const auto orbitControl = [&](const String& title, int index) {
        for (auto* child : controls)
            if (child->getTitle() == title)
            {
                require(child->isVisible() && editor->getLocalBounds().contains(child->getBounds()) &&
                            editor->getComponentAt(child->getBounds().getCentre()) != editor.get() &&
                            editor->getControlParameterIndex(*child) == index,
                        "A compact Late orbit control became inaccessible");
                return child;
            }
        throw std::runtime_error("Missing Late orbit control");
    };
    auto* orbitDepth = dynamic_cast<Slider *>(orbitControl("Late orbit depth", 19));
    auto* orbitPeriod = dynamic_cast<ComboBox *>(orbitControl("Late orbit period", 20));
    auto* orbitPhase = dynamic_cast<Slider *>(orbitControl("Late orbit phase", 21));
    auto* lateAnchor = dynamic_cast<Slider *>(orbitControl("Late bass mono", 23));
    auto* earlySpread = dynamic_cast<Slider *>(orbitControl("Early width", 24));
    require(orbitDepth && orbitPeriod && orbitPhase && lateAnchor, "Late spatial control types changed");
    orbitDepth->setValue(82.5, sendNotificationSync);
    orbitPeriod->setSelectedId(4, sendNotificationSync);
    orbitPhase->setValue(180., sendNotificationSync);
    lateAnchor->setValue(167., sendNotificationSync);
    require(earlySpread && earlySpread->getHeight() >= 18, "Early width is inaccessible in the stereo field");
    earlySpread->setValue(37., sendNotificationSync);
    auto& halo = dynamic_cast<halo::Processor&>(*fx);
    require(std::abs(halo.value(halo::lateOrbitDepth) - 82.5f) < .001f && halo.value(halo::lateOrbitPeriod) == 3.f &&
                halo.value(halo::lateOrbitPhase) == 180.f && halo.value(halo::lateBassMono) == 167.f &&
                halo.value(halo::earlyWidth) == 37.f,
            "The compact editor did not bind late spatial controls");
    editor->setSize(792, 576);
    // Find a visible graph handle through the same hover surface as a pointer user.
    fx->setCurrentProgram(0);
    auto event = [&](juce::Point<float> pos, juce::Point<float> start, bool down, bool moved) {
        auto now = Time::getCurrentTime();
        return MouseEvent(Desktop::getInstance().getMainMouseSource(), pos,
                          down ? ModifierKeys(ModifierKeys::leftButtonModifier) : ModifierKeys{}, 1, 0, 0,
                          0, 0, editor.get(), editor.get(), now, start, now, 1, moved);
    };
    juce::Point<float> grip{-1, -1};
    for (int y = 82; y < 250 && grip.x < 0; y += 4)
        for (int x = 60; x < editor->getWidth() - 30; x += 5)
        {
            juce::Point<float> pos{float(x), float(y)};
            editor->mouseMove(event(pos, pos, false, false));
            if (editor->getMouseCursor() == MouseCursor::LeftRightResizeCursor)
            {
                grip = pos;
                break;
            }
        }
    require(grip.x >= 0, "Missing editable decay graph handle");
    auto *typed = dynamic_cast<halo::Processor *>(fx.get());
    require(typed, "Wrong editor processor");
    const auto before = typed->value(halo::bass) + typed->value(halo::air) + typed->value(halo::decay);
    auto end = grip.translated(45, 0);
    editor->mouseDown(event(grip, grip, true, false));
    editor->mouseDrag(event(end, grip, true, true));
    editor->mouseUp(event(end, grip, false, true));
    require(typed->value(halo::bass) + typed->value(halo::air) + typed->value(halo::decay) > before + .02f,
            "Dragging the decay graph did not write the host parameter");
}
} // namespace studio
