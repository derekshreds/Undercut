#include "OscillatorTables.h"
#include "Processor.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace studio::devices
{
namespace
{
struct Voice
{
    int note = -1, channel = 1;
    uint64_t age = 0;
    bool held = false, releasing = false;
    float velocity = 0.0f, envelope = 0.0f;
    double frequency = 0.0, phaseA = 0.0, phaseB = 0.0, phaseSub = 0.0;
    float lowL = 0.0f, lowR = 0.0f;
    float keyPressure = 0, smoothWheel = 0, smoothPressure = 0, lastL = 0, lastR = 0, stealL = 0, stealR = 0;
    double vibratoPhase = 0;
};

// The polynomial cancels the discontinuity at each waveform edge.
inline float polyBlep(double phase, double step)
{
    if (phase < step)
    {
        auto x = phase / step;
        return static_cast<float>(2.0 * x - x * x - 1.0);
    }
    if (phase > 1.0 - step)
    {
        auto x = (phase - 1.0) / step;
        return static_cast<float>(x * x + 2.0 * x + 1.0);
    }
    return 0.0f;
}

inline float saw(double phase, double step)
{
    return static_cast<float>(phase * 2.0 - 1.0) - polyBlep(phase, step);
}

inline double advance(double phase, double step)
{
    const auto next = phase + step;
    return next >= 1.0 ? next - 1.0 : next;
}

struct InstrumentPreset
{
    const char *name;
    std::array<float, 6> controls;
};
constexpr std::array<InstrumentPreset, 6> emberPrograms{{{"Ember / Original", {3100, 20, 5, 8, 260, -13}},
                                                         {"Bass / Copper Rail", {560, 68, 2, 3, 87, -8}},
                                                         {"Keys / Neon Clav", {4900, 87, 8, 2, 63, -14}},
                                                         {"Lead / Afterburn", {7100, 16, 17, 24, 195, -15}},
                                                         {"Poly / Night Highway", {2380, 39, 24, 78, 550, -16}},
                                                         {"Lead / Hollow Reed", {1420, 96, 3, 38, 290, -10}}}};
constexpr std::array<InstrumentPreset, 6> driftPrograms{
    {{"Drift / Original", {1800, 42, 13, 580, 1850, -13}},
     {"Pad / Winter Window", {690, 13, 8, 1470, 3900, -11}},
     {"Pad / Sunlit Dust", {3960, 70, 25, 470, 2400, -15}},
     {"Keys / Water Glass", {5700, 7, 5, 18, 760, -12}},
     {"Pad / Wide Horizon", {2270, 48, 37, 990, 4600, -16}},
     {"Strings / Amber Room", {3100, 89, 15, 170, 1280, -15}}}};

class Instrument final : public Processor
{
  public:
    explicit Instrument(Kind k) : Processor(k), tables(oscillators::Wavetables::get())
    {
        const auto &descriptors = parametersFor(k);
        for (size_t i = 0; i < controls.size(); ++i)
            controls[i] = state.getParameter(descriptors[i].id);
        for (size_t i = 0; i < sine.size(); ++i)
            sine[i] = static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * i / (sine.size() - 1)));
        quality = state.getParameter("bandlimit");
        if (quality)
            setCurrentProgram(2); // A fresh stage-ready sound; program zero remains the original voicing.
    }

    int getNumPrograms() override { return (int)bank().size(); }
    int getCurrentProgram() override { return selected.load(std::memory_order_relaxed); }
    const juce::String getProgramName(int i) override
    {
        return juce::isPositiveAndBelow(i, getNumPrograms()) ? bank()[(size_t)i].name : "";
    }
    void setCurrentProgram(int i) override
    {
        if (!juce::isPositiveAndBelow(i, getNumPrograms()))
            return;
        patchRevision.fetch_add(1, std::memory_order_acq_rel);
        const auto &patch = bank()[(size_t)i];
        for (size_t j = 0; j < patch.controls.size(); ++j)
        {
            auto *param = controls[j];
            param->setValueNotifyingHost(param->convertTo0to1(patch.controls[j]));
        }
        if (quality)
            quality->setValueNotifyingHost(i == 0 ? 0.f : 1.f);
        selected.store(i, std::memory_order_relaxed);
        patchRevision.fetch_add(1, std::memory_order_release);
    }
    void getStateInformation(juce::MemoryBlock &data) override
    {
        auto snapshot = state.copyState();
        snapshot.setProperty("factoryProgram", getCurrentProgram(), nullptr);
        if (auto xml = snapshot.createXml())
            copyXmlToBinary(*xml, data);
    }
    void setStateInformation(const void *data, int size) override
    {
        if (auto xml = getXmlFromBinary(data, size); xml && xml->hasTagName(state.state.getType().toString()))
        {
            auto patch = juce::ValueTree::fromXml(*xml);
            int index = juce::jlimit(0, getNumPrograms() - 1, (int)patch.getProperty("factoryProgram", 0));
            if (quality && !patch.getChildWithProperty("id", "bandlimit").isValid())
            {
                juce::ValueTree legacy("PARAM");
                legacy.setProperty("id", "bandlimit", nullptr);
                legacy.setProperty("value", 0, nullptr);
                patch.appendChild(legacy, nullptr);
            }
            patchRevision.fetch_add(1, std::memory_order_acq_rel);
            state.replaceState(patch);
            selected.store(index, std::memory_order_relaxed);
            patchRevision.fetch_add(1, std::memory_order_release);
        }
    }

    void prepareToPlay(double sampleRate, int) override
    {
        rate = std::max(1000.0, sampleRate);
        expressionPole = (float)(1. - std::exp(-1. / (.004 * rate)));
        stealDecay = (float)std::exp(-1. / (.00075 * rate));
        toneRamp.reset(rate, .005);
        gainRamp.reset(rate, .006);
        blendRamp.reset(rate, .006);
        detuneRamp.reset(rate, .009);
        qualityRamp.reset(rate, .004);
        updateSettings();
        reset();
    }

    void releaseResources() override { reset(); }

    void reset() override
    {
        snapParameters();
        voices.fill({});
        sustain.fill(false);
        bend.fill(1.0);
        wheel.fill(0);
        pressure.fill(0);
        serial = 0;
        outputPeak.store(0);
    }

    void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        buffer.clear();
        updateSettings();
        // No audible signal crosses a control change between phrases. New notes may start immediately at their
        // edited settings.
        if (std::none_of(voices.begin(), voices.end(), [](const auto &v) { return v.note >= 0; }))
            snapParameters();

        int cursor = 0;
        for (const auto metadata : midi)
        {
            if (metadata.numBytes > 3 || metadata.samplePosition >= buffer.getNumSamples())
                continue;
            const int next = juce::jlimit(cursor, buffer.getNumSamples(), metadata.samplePosition);
            render(buffer, cursor, next);
            handle(metadata.getMessage());
            cursor = next;
        }
        render(buffer, cursor, buffer.getNumSamples());
        midi.clear();
        meter(buffer);
    }

  private:
    void snapParameters()
    {
        toneRamp.setCurrentAndTargetValue(settings.tone);
        gainRamp.setCurrentAndTargetValue(settings.level);
        blendRamp.setCurrentAndTargetValue(settings.blend);
        detuneRamp.setCurrentAndTargetValue(settings.detune);
        qualityRamp.setCurrentAndTargetValue(settings.quality);
    }
    void updateSettings()
    {
        const auto before = patchRevision.load(std::memory_order_acquire);
        if (before & 1u)
            return;
        std::array<float, 6> v{};
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = value(i);
        if (patchRevision.load(std::memory_order_acquire) != before)
            return;
        settings.tone =
            static_cast<float>(1.0 - std::exp(-juce::MathConstants<double>::twoPi *
                                              std::min(rate * 0.45, static_cast<double>(v[0])) / rate));
        settings.blend = v[1] * 0.01f;
        settings.detune = std::exp2(v[2] / 1200.0);
        settings.attack = static_cast<float>(1.0 - std::exp(-4.6 / (v[3] * 0.001 * rate)));
        settings.release = static_cast<float>(std::exp(-8.0 / (v[4] * 0.001 * rate)));
        settings.level = juce::Decibels::decibelsToGain(v[5]);
        settings.quality = quality && quality->getValue() >= .5f ? 1.f : 0.f;
        toneRamp.setTargetValue(settings.tone);
        gainRamp.setTargetValue(settings.level);
        blendRamp.setTargetValue(settings.blend);
        detuneRamp.setTargetValue(settings.detune);
        qualityRamp.setTargetValue(settings.quality);
    }
    void handle(const juce::MidiMessage &message)
    {
        auto channel = message.getChannel();
        if (channel < 1 || channel > 16)
            return;
        const auto index = static_cast<size_t>(channel - 1);

        if (message.isNoteOn())
        {
            auto voice = std::find_if(voices.begin(), voices.end(), [](const auto &v) { return v.note < 0; });
            if (voice == voices.end())
                voice = std::min_element(voices.begin(), voices.end(),
                                         [](const auto &a, const auto &b)
                                         {
                                             if (a.releasing != b.releasing)
                                                 return a.releasing;
                                             return a.age < b.age;
                                         });
            const float oldL = voice->lastL, oldR = voice->lastR;
            *voice = Voice{};
            voice->stealL = oldL;
            voice->stealR = oldR;
            voice->note = message.getNoteNumber();
            voice->channel = channel;
            voice->held = true;
            voice->age = ++serial;
            voice->frequency = juce::MidiMessage::getMidiNoteInHertz(voice->note);
            voice->velocity = message.getFloatVelocity();
            voice->phaseB = kind == Kind::pad ? 0.24 : 0.09;
        }
        else if (message.isNoteOff())
        {
            Voice *first = nullptr;
            for (auto &v : voices)
                if (v.channel == channel && v.note == message.getNoteNumber() && v.held &&
                    (first == nullptr || v.age < first->age))
                    first = &v;
            if (first != nullptr)
            {
                first->held = false;
                first->releasing = !sustain[index];
            }
        }
        else if (message.isPitchWheel())
            bend[index] = std::exp2((message.getPitchWheelValue() - 8192) / (8192.0 * 6.0));
        else if (message.isAllSoundOff() || message.isAllNotesOff())
        {
            for (auto &v : voices)
                if (v.channel == channel)
                {
                    if (message.isAllSoundOff())
                        v = Voice{};
                    else
                    {
                        v.held = false;
                        v.releasing = true;
                    }
                }
        }
        else if (message.isChannelPressure())
            pressure[index] = message.getChannelPressureValue() / 127.f;
        else if (message.isAftertouch())
        {
            for (auto &v : voices)
                if (v.channel == channel && v.note == message.getNoteNumber())
                    v.keyPressure = message.getAfterTouchValue() / 127.f;
        }
        else if (message.isController())
        {
            const auto cc = message.getControllerNumber();
            if (cc == 1)
                wheel[index] = message.getControllerValue() / 127.f;
            if (cc == 121)
            {
                bend[index] = 1.;
                pressure[index] = wheel[index] = 0.f;
                for (auto &v : voices)
                    if (v.channel == channel)
                        v.keyPressure = 0.f;
            }
            if (cc == 64 || cc == 121)
            {
                sustain[index] = cc == 64 && message.getControllerValue() >= 64;
                if (!sustain[index])
                    for (auto &v : voices)
                        if (v.channel == channel && !v.held)
                            v.releasing = true;
            }
        }
    }

    float sinAt(double phase) const
    {
        auto position = phase * (sine.size() - 1);
        auto index = static_cast<size_t>(position);
        return sine[index] + static_cast<float>(position - index) * (sine[index + 1] - sine[index]);
    }

    struct FrameControls
    {
        float tone, level, blend, quality;
        double detune;
    };
    static float bandSample(const oscillators::Wavetables::Band &band, double phase)
    {
        constexpr int size = oscillators::Wavetables::size, mask = size - 1;
        const double pos = phase * size;
        const int i = (int)pos;
        const float f = (float)(pos - i);
        const auto interpolate = [&](const float *wave)
        {
            float a = wave[(i - 1) & mask], b = wave[i], c = wave[i + 1], d = wave[(i + 2) & mask];
            return b + .5f * f * ((c - a) + f * ((2 * a - 5 * b + 4 * c - d) + f * (3 * (b - c) + d - a)));
        };
        const float lo = interpolate(band.dark), hi = interpolate(band.bright);
        return lo + band.blend * (hi - lo);
    }
    void render(juce::AudioBuffer<float> &buffer, int begin, int end)
    {
        if (end <= begin || buffer.getNumChannels() == 0)
            return;
        while (begin < end)
        {
            if (!toneRamp.isSmoothing() && !gainRamp.isSmoothing() && !blendRamp.isSmoothing() &&
                !detuneRamp.isSmoothing() && !qualityRamp.isSmoothing())
            {
                renderSpan(buffer, begin, end, nullptr);
                return;
            }
            std::array<FrameControls, 64> curve;
            const auto n = std::min((int)curve.size(), end - begin);
            for (int i = 0; i < n; ++i)
                curve[(size_t)i] = {toneRamp.getNextValue(), gainRamp.getNextValue(), blendRamp.getNextValue(),
                                    qualityRamp.getNextValue(), detuneRamp.getNextValue()};
            renderSpan(buffer, begin, begin + n, curve.data());
            begin += n;
        }
    }
    void renderSpan(juce::AudioBuffer<float> &buffer, int begin, int end, const FrameControls *curve)
    {
        auto *left = buffer.getWritePointer(0);
        auto *right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        const bool pad = kind == Kind::pad;
        for (auto &voice : voices)
        {
            if (voice.note < 0)
                continue;
            const auto base = voice.frequency * bend[static_cast<size_t>(voice.channel - 1)] / rate;
            const auto naturalA = juce::jlimit(0.000001, 0.45, base / settings.detune);
            const auto naturalB = juce::jlimit(0.000001, 0.45, base * settings.detune);
            const auto naturalSub = juce::jlimit(0.000001, 0.45, base * 0.5);
            const auto channel = (size_t)(voice.channel - 1);
            const auto wheelTarget = wheel[channel],
                       pressureTarget = std::max(pressure[channel], voice.keyPressure);
            const bool expressive = wheelTarget > 0 || pressureTarget > 0 || voice.smoothWheel > .00001f ||
                                    voice.smoothPressure > .00001f;
            const double lfoStep = (pad ? .65 : 5.4) / rate;
            for (int i = begin; i < end; ++i)
            {
                if (voice.releasing)
                {
                    voice.envelope *= settings.release;
                    if (voice.envelope < 0.00008f)
                    {
                        voice = Voice{};
                        break;
                    }
                }
                else
                    voice.envelope += settings.attack * (1.0f - voice.envelope);

                double da = naturalA, db = naturalB, ds = naturalSub;
                float tone = settings.tone, blend = settings.blend, pressureGain = 1.f, levelGain = settings.level,
                      qualityMix = settings.quality;
                if (curve)
                {
                    const auto &f = curve[i - begin];
                    tone = f.tone;
                    blend = f.blend;
                    levelGain = f.level;
                    qualityMix = f.quality;
                    da = juce::jlimit(.000001, .45, base / f.detune);
                    db = juce::jlimit(.000001, .45, base * f.detune);
                }
                if (expressive)
                {
                    voice.smoothWheel += expressionPole * (wheelTarget - voice.smoothWheel);
                    voice.smoothPressure += expressionPole * (pressureTarget - voice.smoothPressure);
                    const double wave = sinAt(voice.vibratoPhase), w = voice.smoothWheel;
                    // Ember's wheel supplies vibrato. Drift opens the stereo detune in opposite directions.
                    const double motion = 1. + wave * w * (pad ? .0035 : .022);
                    const double spread = pad ? 1. + w * .013 : 1.;
                    da = std::min(.45, da * motion / spread);
                    db = std::min(.45, db * motion * spread);
                    ds = std::min(.45, naturalSub * motion);
                    tone = std::min(.995f, tone * (1.f + 3.f * voice.smoothPressure + .6f * voice.smoothWheel));
                    blend += (1.f - blend) * voice.smoothPressure * (pad ? .5f : .25f);
                    pressureGain = 1.f + voice.smoothPressure * .2f;
                    voice.vibratoPhase = advance(voice.vibratoPhase, lfoStep);
                }
                float a = 0, b = 0, pulse = 0;
                if (qualityMix < 1.f)
                {
                    a = saw(voice.phaseA, da);
                    b = saw(voice.phaseB, db);
                    if (!pad)
                    {
                        const auto other = advance(voice.phaseA, .5);
                        pulse =
                            (voice.phaseA < .5 ? 1.f : -1.f) + polyBlep(voice.phaseA, da) - polyBlep(other, da);
                    }
                }
                if (qualityMix > 0.f)
                {
                    const auto bandA = tables.extendedBand(0, .48 / da), bandB = tables.extendedBand(0, .48 / db);
                    const auto newA = bandSample(bandA, voice.phaseA), newB = bandSample(bandB, voice.phaseB);
                    if (!pad)
                    {
                        const float newPulse = bandSample(bandA, advance(voice.phaseA, .5)) - newA;
                        pulse += qualityMix * (newPulse - pulse);
                    }
                    a += qualityMix * (newA - a);
                    b += qualityMix * (newB - b);
                }
                const auto sub = sinAt(voice.phaseSub);
                if (pad)
                {
                    a = .75f * (sinAt(voice.phaseA) * (1.f - blend) + a * blend) + .25f * sub;
                    b = .75f * (sinAt(voice.phaseB) * (1.f - blend) + b * blend) + .25f * sub;
                }
                else
                {
                    a = a + (pulse - a) * blend;
                    b = b * .72f + sub * .28f;
                }
                const auto width = pad ? 0.82f : 0.62f;
                voice.lowL += tone * (width * a + (1.0f - width) * b - voice.lowL);
                voice.lowR += tone * (width * b + (1.0f - width) * a - voice.lowR);
                const auto level = levelGain * voice.velocity * voice.envelope;
                const auto l = voice.lowL * level * pressureGain + voice.stealL,
                           r = voice.lowR * level * pressureGain + voice.stealR;
                if (right != nullptr)
                {
                    left[i] += l;
                    right[i] += r;
                }
                else
                    left[i] += (voice.lowL + voice.lowR) * .5f * level * pressureGain +
                               (voice.stealL + voice.stealR) * .5f;
                voice.lastL = l;
                voice.lastR = r;
                voice.stealL *= stealDecay;
                voice.stealR *= stealDecay;
                voice.phaseA = advance(voice.phaseA, da);
                voice.phaseB = advance(voice.phaseB, db);
                voice.phaseSub = advance(voice.phaseSub, ds);
            }
        }
    }

    const std::array<InstrumentPreset, 6> &bank() const noexcept
    {
        return kind == Kind::pad ? driftPrograms : emberPrograms;
    }
    std::array<juce::RangedAudioParameter *, 6> controls{};
    std::atomic<int> selected{0};
    std::atomic<unsigned> patchRevision{0};
    std::array<float, 16> wheel{}, pressure{};
    float expressionPole = .01f, stealDecay = .98f;

    const oscillators::Wavetables &tables;
    juce::RangedAudioParameter *quality = nullptr;
    juce::SmoothedValue<float> toneRamp, gainRamp, blendRamp, qualityRamp;
    juce::SmoothedValue<double> detuneRamp;

    struct Settings
    {
        float tone, blend, attack, release, level, quality;
        double detune;
    } settings{};
    std::array<Voice, 24> voices{};
    std::array<bool, 16> sustain{};
    std::array<double, 16> bend{};
    std::array<float, 2049> sine{};
    uint64_t serial = 0;
    double rate = 48000;
};
} // namespace

std::unique_ptr<juce::AudioProcessor> makeInstrument(Kind kind)
{
    return std::make_unique<Instrument>(kind);
}
} // namespace studio::devices
