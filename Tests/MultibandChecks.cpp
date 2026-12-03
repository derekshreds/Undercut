#include "../Plugins/Multiband.h"
#include <array>
#include <cmath>
#include <functional>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;

void require(bool condition, const String &message)
{
    if (!condition)
        throw std::runtime_error(("Prism Multiband: " + message).toStdString());
}

void setControl(AudioProcessor &p, const String &id, float value)
{
    for (auto *entry : p.getParameters())
        if (auto *parameter = dynamic_cast<RangedAudioParameter *>(entry);
            parameter && parameter->getParameterID() == id)
        {
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
            return;
        }
    require(false, "missing parameter " + id);
}

void neutral(AudioProcessor &p)
{
    for (int band = 1; band <= 4; ++band)
        setControl(p, "b" + String(band) + ".ratio", 1.f);
}

void prepare(AudioProcessor &p, double rate, int channels = 2)
{
    auto layout = p.getBusesLayout();
    auto set = channels == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo();
    layout.inputBuses.set(0, set);
    layout.outputBuses.set(0, set);
    require(p.setBusesLayout(layout), "bus configuration rejected");
    p.setRateAndBufferSizeDetails(rate, 257);
    p.prepareToPlay(rate, 257);
}

struct Response
{
    double gainDb, stereoRatio;
};
Response tone(AudioProcessor &p, double rate, double hz, double amplitude = .5)
{
    const int warmup = int(rate * .5), total = int(rate);
    double dry = 0, left = 0, right = 0;
    const int channels = p.getTotalNumOutputChannels();
    AudioBuffer<float> storage(channels, 257);
    MidiBuffer midi;
    for (int first = 0; first < total;)
    {
        int n = std::min(257, total - first);
        std::array<float, 257> input{};
        AudioBuffer<float> block(storage.getArrayOfWritePointers(), channels, n);
        for (int s = 0; s < n; ++s)
        {
            auto v = float(amplitude * std::sin(MathConstants<double>::twoPi * hz * (first + s) / rate));
            input[size_t(s)] = v;
            block.setSample(0, s, v);
            if (channels == 2)
                block.setSample(1, s, .125f * v);
        }
        p.processBlock(block, midi);
        for (int s = std::max(0, warmup - first); s < n; ++s)
        {
            auto l = block.getSample(0, s);
            require(std::isfinite(l), "non-finite output");
            dry += double(input[size_t(s)]) * input[size_t(s)];
            left += double(l) * l;
            if (channels == 2)
            {
                auto r = block.getSample(1, s);
                right += double(r) * r;
            }
        }
        first += n;
    }
    return {Decibels::gainToDecibels(std::sqrt(left / dry), -140.), left > 0 ? std::sqrt(right / left) : 0.};
}
float setting(AudioProcessor &processor, const String &id)
{
    for (auto *item : processor.getParameters())
        if (auto *p = dynamic_cast<RangedAudioParameter *>(item); p && p->getParameterID() == id)
            return p->convertFrom0to1(p->getValue());
    throw std::runtime_error("Missing Prism test parameter");
}

// DC sits entirely in the first band once the crossover has settled. Its
// known peak level isolates the transfer law from sine detector ballistics.
struct LevelResult
{
    float gainDb, signedMeter, output;
};
LevelResult dc(AudioProcessor &p, float inputDb, float keyDb = -200.f, bool keyed = false)
{
    auto layout = p.getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::stereo());
    layout.outputBuses.set(0, AudioChannelSet::stereo());
    layout.inputBuses.set(1, keyed ? AudioChannelSet::stereo() : AudioChannelSet::disabled());
    require(p.setBusesLayout(layout), "key layout");
    prepare(p, 48000.);
    const float input = inputDb <= -190 ? 0.f : Decibels::decibelsToGain(inputDb);
    const float key = keyDb <= -190 ? 0.f : Decibels::decibelsToGain(keyDb);
    AudioBuffer<float> audio(keyed ? 4 : 2, 257);
    MidiBuffer midi;
    float output = 0;
    for (int block = 0; block < 160; ++block)
    {
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            audio.setSample(0, i, input);
            audio.setSample(1, i, input * .25f);
            if (keyed)
            {
                audio.setSample(2, i, key);
                audio.setSample(3, i, key * .25f);
            }
        }
        p.processBlock(audio, midi);
        output = audio.getSample(0, 256);
    }
    MultibandMeters m;
    require(readMultibandMeters(p, m), "missing signed dynamics reading");
    require(std::isfinite(output) && std::abs(audio.getSample(1, 256) - output * .25f) < 4.e-6f,
            "linked dynamics stereo image");
    return {input > 0 ? Decibels::gainToDecibels(std::abs(output) / input, -120.f) : 0.f, -m.reductionDb[0],
            output};
}

void fourLaws()
{
    auto p = createMultiband();
    auto idAt = [&](int i) {
        return dynamic_cast<RangedAudioParameter *>(p->getParameters()[i])->getParameterID();
    };
    require(idAt(0) == "x1" && idAt(4) == "output" && idAt(5) == "b1.threshold" && idAt(32) == "b4.mute" &&
                idAt(33) == "b1.externalKey" && idAt(36) == "b4.externalKey",
            "existing parameter indices moved");
    for (const char *id : {"b1.solo", "b1.mute", "b1.externalKey"})
    {
        const auto found = std::find_if(p->getParameters().begin(), p->getParameters().end(), [&](auto *v) {
            return dynamic_cast<RangedAudioParameter *>(v)->getParameterID() == id;
        });
        require(found != p->getParameters().end(), "missing host Boolean switch");
        auto *param = *found;
        require(param->isBoolean() && param->isDiscrete() && param->getNumSteps() == 2,
                "stable host Boolean flags");
        const auto saved = param->getValue();
        MemoryBlock state;
        p->getStateInformation(state);
        param->setValueNotifyingHost(saved > .5f ? .66f : .34f);
        require(param->getValue() == saved, "fractional host automation escaped Boolean normalization");
        p->setStateInformation(state.getData(), int(state.getSize()));
        require(param->getValue() == saved && param->getText(saved, 16).isNotEmpty(),
                "same-step Boolean restore");
    }
    neutral(*p);
    setControl(*p, "b1.ratio", 2);
    setControl(*p, "b1.threshold", -24);
    setControl(*p, "b1.attack", .2f);
    setControl(*p, "b1.release", 10);
    setControl(*p, "boostCap", 18);
    const std::array<float, 4> levels{-12, -36, -36, -12}, gains{-6, 6, -12, 12};
    for (int mode = 0; mode < 4; ++mode)
    {
        setControl(*p, "b1.mode", float(mode));
        setControl(*p, "b1.range", 96);
        auto actual = dc(*p, levels[size_t(mode)]);
        require(std::abs(actual.gainDb - gains[size_t(mode)]) < .04f &&
                    std::abs(actual.signedMeter - gains[size_t(mode)]) < .04f,
                "calibrated dynamics law " + String(mode) + " produced " + String(actual.gainDb, 3) + " dB");
        auto otherSide = dc(*p, levels[size_t(mode)] == -12 ? -36.f : -12.f);
        require(std::abs(otherSide.gainDb) < .05f, "gain changed on inactive side of threshold");
        setControl(*p, "b1.range", 3.f);
        auto bounded = dc(*p, levels[size_t(mode)]);
        require(std::abs(bounded.gainDb - std::copysign(3.f, gains[size_t(mode)])) < .04f, "per-band gain range");
    }
    setControl(*p, "b1.mode", 3);
    setControl(*p, "b1.range", 40);
    setControl(*p, "boostCap", 2);
    require(std::abs(dc(*p, -12).gainDb - 2.f) < .04f, "independent upward gain cap");
    setControl(*p, "b1.mode", 1);
    auto silent = dc(*p, -200);
    require(silent.output == 0 && std::abs(silent.signedMeter) < .01f, "silence produced upward gain");
    setControl(*p, "b1.mode", 3);
    setControl(*p, "boostCap", 18);
    setControl(*p, "b1.externalKey", 1);
    require(std::abs(dc(*p, -36, -12, true).gainDb - 12.f) < .05f, "external key upward expansion");
    setControl(*p, "b1.externalKey", 0);
    require(std::abs(dc(*p, -36, -12, true).gainDb) < .05f, "per-band internal/external switch");
    setControl(*p, "b1.externalKey", 1);
    setControl(*p, "b1.mode", 2);
    require(std::abs(dc(*p, -12, -36, true).gainDb + 12.f) < .05f, "external downward expansion");

    for (int preset = 5; preset < 8; ++preset)
    {
        p->setCurrentProgram(preset);
        MemoryBlock blob;
        p->getStateInformation(blob);
        auto restored = createMultiband();
        restored->setStateInformation(blob.getData(), int(blob.getSize()));
        require(restored->getCurrentProgram() == preset && restored->getProgramName(preset).isNotEmpty(),
                "dynamic program restore");
        for (int j = 0; j < p->getParameters().size(); ++j)
            require(std::abs(p->getParameters()[j]->getValue() - restored->getParameters()[j]->getValue()) <
                        1.e-5f,
                    "dynamic preset parameter restore");
    }

    auto legacy = createMultiband();
    neutral(*legacy);
    setControl(*legacy, "b1.ratio", 2);
    setControl(*legacy, "b1.threshold", -24);
    setControl(*legacy, "b1.attack", .2f);
    setControl(*legacy, "b1.release", 10);
    MemoryBlock bytes;
    legacy->getStateInformation(bytes);
    auto xml = AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize()));
    auto old = ValueTree::fromXml(*xml);
    for (int i = old.getNumChildren(); --i >= 0;)
    {
        auto key = old.getChild(i).getProperty("id").toString();
        if (key == "boostCap" || key.endsWith(".mode") || key.endsWith(".range") || key.endsWith(".externalKey"))
            old.removeChild(i, nullptr);
    }
    AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
    p->setStateInformation(bytes.getData(), int(bytes.getSize()));
    require(setting(*p, "b1.mode") == 0 && setting(*p, "b1.range") == 96 && setting(*p, "boostCap") == 6 &&
                setting(*p, "b1.externalKey") == 1,
            "older state inherited edited dynamics settings");
    require(std::abs(dc(*p, -12).gainDb - dc(*legacy, -12).gainDb) < 1.e-5,
            "legacy downward compression differs");
}

AudioBuffer<float> stereoGroove(double rate, int channels, int keyChannels, bool sideKey = false)
{
    AudioBuffer<float> audio(channels + keyChannels, roundToInt(.92 * rate));
    const double beat = 60. / 126., tau = MathConstants<double>::twoPi;
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const double t = i / rate;
        double middle = .18 * std::sin(tau * 48. * t);
        double side = .070 * std::sin(tau * 82. * t), key = 0.;
        for (int step : {0, 1})
        {
            const auto kick = t - .066 - step * beat;
            const auto clap = t - .257 - step * beat;
            const auto hat = t - .242 - step * beat;
            if (kick >= 0. && kick < .092)
                middle += .55 * std::sin(tau * (49. * kick + .54 * (1. - std::exp(-108. * kick)))) *
                          std::exp(-25. * kick) * std::min(1., (.092 - kick) / .009);
            if (clap >= 0. && clap < .084)
                middle += (.11 * std::sin(tau * 5623. * clap) + .12 * std::sin(tau * 2971. * clap)) *
                          std::exp(-41. * clap) * std::min(1., (.084 - clap) / .009);
            if (hat >= 0. && hat < .102)
            {
                const auto edge = std::exp(-25. * hat) * std::min(1., (.102 - hat) / .009);
                side += (step == 0 ? 1. : -1.) * edge *
                        (.34 * std::sin(tau * 8153. * hat) + .17 * std::sin(tau * 11983. * hat));
                key += .75 * edge * std::sin(tau * 6653. * hat);
            }
        }
        audio.setSample(0, i, float(middle + side));
        if (channels == 2) audio.setSample(1, i, float(middle - side));
        if (keyChannels > 0) audio.setSample(channels, i, float(key));
        if (keyChannels == 2) audio.setSample(channels+1, i, float(sideKey ? -key : key));
    }
    return audio;
}

void stereoSettings(AudioProcessor &p, int lowField, int highField)
{
    neutral(p);
    for (int band : {1, 4})
    {
        const auto prefix = "b" + String(band) + ".";
        const auto field = band == 1 ? lowField : highField;
        setControl(p, prefix + "stereoField", float(std::max(0, field)));
        setControl(p, prefix + "threshold", band == 1 ? -26.f : -28.f);
        setControl(p, prefix + "ratio", field < 0 ? 1.f : 5.f);
        setControl(p, prefix + "attack", band == 1 ? 2.1f : .8f);
        setControl(p, prefix + "release", band == 1 ? 95.f : 74.f);
    }
}

AudioBuffer<float> stereoPrint(AudioProcessor &p, const AudioBuffer<float> &input, double rate, int block,
                               const std::function<void(int)> &automate = {}, bool bypass = false)
{
    p.releaseResources();
    p.setRateAndBufferSizeDetails(rate, 512);
    p.prepareToPlay(rate, 512);
    auto result = input;
    const std::array<int, 3> edits{roundToInt(.208 * rate), roundToInt(.299 * rate), roundToInt(.314 * rate)};
    MidiBuffer midi;
    size_t next = 0;
    for (int at = 0; at < result.getNumSamples();)
    {
        if (automate && next < edits.size() && at == edits[next]) automate(int(next++));
        int count = std::min(block, result.getNumSamples() - at);
        if (automate && next < edits.size()) count = std::min(count, edits[next] - at);
        AudioBuffer<float> view(result.getArrayOfWritePointers(), result.getNumChannels(), at, count);
        if (bypass) p.processBlockBypassed(view, midi);
        else p.processBlock(view, midi);
        at += count;
    }
    return result;
}

double printResidual(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    double peak = 0.;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            const auto x = a.getSample(ch, i), y = b.getSample(ch, i);
            require(std::isfinite(x) && std::isfinite(y), "non-finite stereo field output");
            peak = std::max(peak, std::abs(double(x) - y));
        }
    return peak;
}

struct FieldSignal
{
    double midResidual = 0., sideResidual = 0.;
    double sideGainDb = 0., midGainDb = 0.;
};

FieldSignal fieldSignal(const AudioBuffer<float> &active, const AudioBuffer<float> &flat,
                       double rate, double from, double until)
{
    FieldSignal result;
    double dryMid = 0., drySide = 0., wetMid = 0., wetSide = 0.;
    for (int i = roundToInt(from * rate); i < roundToInt(until * rate); ++i)
    {
        const auto l = double(active.getSample(0, i)), r = double(active.getSample(1, i));
        const auto dryL = double(flat.getSample(0, i)), dryR = double(flat.getSample(1, i));
        const auto mid = .5 * (l + r), side = .5 * (l - r);
        const auto referenceMid = .5 * (dryL + dryR), referenceSide = .5 * (dryL - dryR);
        result.midResidual = std::max(result.midResidual, std::abs(mid - referenceMid));
        result.sideResidual = std::max(result.sideResidual, std::abs(side - referenceSide));
        dryMid += referenceMid * referenceMid;
        drySide += referenceSide * referenceSide;
        wetMid += mid * mid;
        wetSide += side * side;
    }
    result.sideGainDb = 10. * std::log10(std::max(1.e-18, wetSide) / std::max(1.e-18, drySide));
    result.midGainDb = 10. * std::log10(std::max(1.e-18, wetMid) / std::max(1.e-18, dryMid));
    return result;
}

void fields()
{
    auto p = createMultiband();
    for (int band = 0; band < 4; ++band)
    {
        auto *param = dynamic_cast<RangedAudioParameter *>(p->getParameters()[46 + band]);
        require(param && param->getVersionHint() == 2 && param->isAutomatable() && param->getNumSteps() == 3 &&
                    param->getParameterID() == "b" + String(band + 1) + ".stereoField" &&
                    param->getDefaultValue() == 0.f && param->getText(0.f, 32) == "Stereo linked" &&
                    param->getText(.5f, 32) == "Mid" && param->getText(1.f, 32) == "Side",
                "stereo field host layout");
    }
    for (const double rate : {48000., 96000.})
    {
        const auto fixture = stereoGroove(rate, 2, 0);
        const auto take = [&](int low, int high) {
            stereoSettings(*p, low, high);
            return stereoPrint(*p, fixture, rate, 257);
        };
        const auto flat = take(-1, -1), side = take(-1, 2), mid = take(1, -1), both = take(1, 2);
        const auto sideHat = fieldSignal(side, flat, rate, .249, .326);
        const auto midKick = fieldSignal(mid, flat, rate, .071, .147);
        const auto linked = fieldSignal(take(-1, 0), flat, rate, .249, .326);
        require(sideHat.sideGainDb < -6. && sideHat.midResidual < 7.e-8 && linked.midResidual > .025 &&
                    midKick.midGainDb < -7. && midKick.sideResidual < 7.e-8,
                "stereo groove did not isolate kick and hat (side " + String(sideHat.sideGainDb, 2) +
                " dB, mid " + String(midKick.midGainDb, 2) + " dB, linked center differential " +
                String(linked.midResidual, 8) + " FS)");
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < flat.getNumSamples(); ++i)
                require(std::abs(double(both.getSample(ch, i)) - mid.getSample(ch, i) -
                                 side.getSample(ch, i) + flat.getSample(ch, i)) < 1.4e-7,
                        "Per-band field settings were not independent");
        auto layout = p->getBusesLayout();
        const auto keyed = [&](int channels, bool anti) {
            layout.inputBuses.set(1, channels == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo());
            require(p->setBusesLayout(layout), "external field key layout");
            stereoSettings(*p, -1, 2);
            auto original = stereoGroove(rate, 2, channels, anti);
            auto output = stereoPrint(*p, original, rate, 193);
            for (int ch = 2; ch < output.getNumChannels(); ++ch)
                for (int i = 0; i < output.getNumSamples(); ++i)
                    require(output.getSample(ch, i) == original.getSample(ch, i), "field processing edited key input");
            return fieldSignal(output, flat, rate, .249, .326);
        };
        const auto monoKey = keyed(1, false), midKey = keyed(2, false), sideKey = keyed(2, true);
        require(monoKey.sideGainDb < -6.5 && midKey.sideResidual == 0. &&
                    std::abs(monoKey.sideGainDb - sideKey.sideGainDb) < 1.e-6,
                "Mono external key did not trigger or centered stereo key leaked into Side (mono " +
                String(monoKey.sideGainDb, 8) + " dB, center " + String(midKey.sideResidual, 12) +
                " FS, stereo Side " + String(sideKey.sideGainDb, 8) + " dB)");
        layout.inputBuses.set(1, AudioChannelSet::disabled());
        require(p->setBusesLayout(layout), "clear external field key");
        const auto live = [&](int block) {
            stereoSettings(*p, -1, 0);
            return stereoPrint(*p, fixture, rate, block, [&](int event) {
                const std::array<float, 3> choices{2.f, 1.f, 2.f};
                setControl(*p, "b4.stereoField", choices[size_t(event)]);
            });
        };
        const auto moving = live(97);
        require(printResidual(moving, live(243)) == 0. && printResidual(moving, side) > .016,
                "Stereo field automation was silent or partition-sensitive");
        setControl(*p, "mix", 0.f);
        require(printResidual(stereoPrint(*p, fixture, rate, 269), flat) == 0. &&
                    printResidual(stereoPrint(*p, fixture, rate, 279, {}, true), fixture) == 0. &&
                    p->getLatencySamples() == 0,
                "Stereo field changed dry, bypass or latency");
        setControl(*p, "mix", 100.f);
    }
    stereoSettings(*p, 1, 2);
    MemoryBlock state;
    p->getStateInformation(state);
    const auto xml = AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize()));
    require(xml != nullptr, "stereo field state could not be saved");
    auto earlier = ValueTree::fromXml(*xml);
    for (int band : {1, 2, 3, 4})
        earlier.removeChild(earlier.getChildWithProperty("id", "b" + String(band) + ".stereoField"), nullptr);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*earlier.createXml(), legacy);
    p->setStateInformation(legacy.getData(), int(legacy.getSize()));
    require(setting(*p, "b1.stereoField") == 0.f && setting(*p, "b4.stereoField") == 0.f &&
                setting(*p, "b4.ratio") > 3.f,
            "Older active patch inherited a new field or lost its compression");
    p->setStateInformation(state.getData(), int(state.getSize()));
    require(setting(*p, "b1.stereoField") == 1.f && setting(*p, "b4.stereoField") == 2.f,
            "Stereo field selection was lost on recall");
    p->setCurrentProgram(0);
    require(setting(*p, "b1.stereoField") == 0.f && setting(*p, "b4.stereoField") == 0.f,
            "Factory preset inherited a new field");

    auto mono = createMultiband();
    prepare(*mono, 48000., 1);
    const auto fixture = stereoGroove(48000., 1, 0);
    const auto take = [&](int high) {
        stereoSettings(*mono, -1, high);
        return stereoPrint(*mono, fixture, 48000., 197);
    };
    require(printResidual(take(0), take(1)) == 0. && printResidual(take(2), take(-1)) == 0.,
            "Mono Mid or Side reached the wrong field");
}

void crossoverAutomation()
{
    for (const auto rate : {44100., 48000., 96000.})
    {
        const auto groove = stereoGroove(rate, 2, 0);
        for (float wet : {58.f, 100.f})
        {
            const auto print = [&](int size, bool automate, bool offline) {
                auto p = createMultiband();
                stereoSettings(*p, 1, 2);
                setControl(*p, "mix", wet);
                p->setNonRealtime(offline);
                std::function<void(int)> edit;
                if (automate)
                    edit = [&](int event) {
                        const std::array<float, 3> low{405.f, 53.f, 291.f}, upper{7350.f, 3110.f, 4910.f};
                        setControl(*p, "x1", low[size_t(event)]);
                        setControl(*p, "x3", upper[size_t(event)]);
                    };
                return stereoPrint(*p, groove, rate, size, edit);
            };
            const auto playback = print(67, true, false);
            require(printResidual(playback, print(503, true, true)) == 0. &&
                        printResidual(playback, print(19, true, true)) == 0.,
                    "automated crossovers changed with callback partition");
            require(printResidual(playback, print(67, false, false)) > .02,
                    "the crossover automation did not affect the mix");
        }
    }
}
} // namespace

void checkMultiband()
{
    fourLaws();
    fields();
    crossoverAutomation();
    auto p = createMultiband();
    require(p && p->getName() == "Prism Multiband" && p->getParameters().size() == 50,
            "device identity or parameter count");
    neutral(*p);
    for (double rate : {44100., 96000.})
    {
        prepare(*p, rate);
        for (double hz : {40., 120., 380., 950., 2200., 4600., 12000.})
        {
            p->reset();
            auto response = tone(*p, rate, hz);
            require(std::abs(response.gainDb) < .035,
                    "neutral sum at " + String(hz, 0) + " Hz: " + String(response.gainDb, 3) + " dB");
            require(std::abs(response.stereoRatio - .125) < 1e-5, "stereo image changed");
        }
    }
    setControl(*p, "b1.solo", 1);
    prepare(*p, 48000.);
    require(std::abs(tone(*p, 48000, 120).gainDb + 6.0206) < .05, "wrong crossover attenuation");
    require(tone(*p, 48000, 4000).gainDb < -90., "low solo leaks treble");
    setControl(*p, "b1.mute", 1);
    require(tone(*p, 48000, 50).gainDb < -110., "mute must silence a soloed band");
    setControl(*p, "b1.mute", 0);
    setControl(*p, "b1.solo", 0);
    setControl(*p, "b1.threshold", -30);
    setControl(*p, "b1.ratio", 12);
    setControl(*p, "b1.attack", .2f);
    prepare(*p, 48000.);
    auto compressed = tone(*p, 48000., 48, .65);
    MultibandMeters meters;
    require(readMultibandMeters(*p, meters), "missing gain-reduction display");
    require(compressed.gainDb < -17 && meters.reductionDb[0] > 18 && meters.reductionDb[3] < .01f,
            "independent band compression");
    require(std::abs(compressed.stereoRatio - .125) < 1e-5, "compressor detector failed stereo linking");
    setControl(*p, "mix", 0);
    require(std::abs(tone(*p, 48000., 48, .65).gainDb) < .035, "phase-aligned parallel dry");
    neutral(*p);
    for (int i = 1; i <= 4; ++i)
        setControl(*p, "b" + String(i) + ".makeup", 6);
    setControl(*p, "mix", 50);
    setControl(*p, "output", -3);
    auto parallel = tone(*p, 48000, 950);
    auto expected = Decibels::gainToDecibels(.5 + .5 * Decibels::decibelsToGain(6.)) - 3.;
    require(std::abs(parallel.gainDb - expected) < .04, "parallel wet/makeup/global trim");

    setControl(*p, "x1", 380);
    setControl(*p, "x2", 1600);
    setControl(*p, "x3", 17000);
    setControl(*p, "b3.mute", 1);
    setControl(*p, "b2.solo", 1);
    MemoryBlock state;
    p->getStateInformation(state);
    auto restored = createMultiband();
    restored->setStateInformation(state.getData(), int(state.getSize()));
    for (int i = 0; i < p->getParameters().size(); ++i)
        require(std::abs(p->getParameters()[i]->getValue() - restored->getParameters()[i]->getValue()) < .00001f,
                "parameter state mismatch");
    prepare(*restored, 8000., 1);
    auto mono = tone(*restored, 8000., 700, .35);
    readMultibandMeters(*restored, meters);
    require(std::isfinite(mono.gainDb) && meters.crossoversHz[0] < meters.crossoversHz[1] &&
                meters.crossoversHz[1] < meters.crossoversHz[2] && meters.crossoversHz[2] < 4000,
            "ordered crossovers and mono operation at low rates");
}
} // namespace studio
