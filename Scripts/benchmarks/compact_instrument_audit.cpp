// Output-spectrum and parameter-transition measurements for the actual small-instrument VST3s.
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
namespace
{
using namespace juce;
constexpr int fs = 48000, block = 128, order = 15, nfft = 1 << order, start = 16384;
constexpr double tau = MathConstants<double>::twoPi;
using Stereo = std::array<std::vector<float>, 2>;
void check(bool ok, const String &s)
{
    if (!ok)
        throw std::runtime_error(s.toStdString());
}
AudioProcessorParameter &find(AudioProcessor &p, const String &name)
{
    for (auto *x : p.getParameters())
        if (x->getName(128) == name)
            return *x;
    throw std::runtime_error(("Missing " + name).toStdString());
}
std::unique_ptr<AudioPluginInstance> load(AudioPluginFormatManager &fm, const File &path)
{
    OwnedArray<PluginDescription> d;
    for (auto *f : fm.getFormats())
        if (f->getName() == "VST3")
            f->findAllTypesForFile(d, path.getFullPathName());
    check(d.size() == 1, "Could not identify " + path.getFullPathName());
    String error;
    auto p = fm.createPluginInstance(*d[0], fs, block, error);
    check(p != nullptr, error);
    std::cout << d[0]->name << " VST3 " << d[0]->version << " class hash " << d[0]->uniqueId << "\n";
    p->disableNonMainBuses();
    p->prepareToPlay(fs, block);
    return p;
}
void config(AudioProcessor &p, bool pad, float tone, float blend, float spread)
{
    find(p, "Cutoff").setValueNotifyingHost(tone);
    find(p, pad ? "Harmonics" : "Saw / square").setValueNotifyingHost(blend);
    find(p, pad ? "Spread" : "Detune").setValueNotifyingHost(spread);
    find(p, "Attack").setValueNotifyingHost(0);
    find(p, "Release").setValueNotifyingHost(0);
    auto &level = find(p, "Output");
    level.setValueNotifyingHost(level.getValueForText("-13"));
}
void clear(AudioProcessor &p)
{
    AudioBuffer<float> b(2, block);
    MidiBuffer m;
    m.addEvent(MidiMessage::allSoundOff(1), 0);
    for (int i = 0; i < 45; ++i)
    {
        b.clear();
        p.processBlock(b, m);
        m.clear();
    }
}
Stereo actual(AudioProcessor &p, int note, AudioProcessorParameter *step = nullptr, int at = -1, float value = 0)
{
    clear(p);
    Stereo s;
    for (auto &c : s)
        c.resize(start + nfft);
    MidiBuffer m;
    m.addEvent(MidiMessage::noteOn(1, note, 1.f), 0);
    for (int i = 0; i < start + nfft; i += block)
    {
        if (i == at && step)
            step->setValueNotifyingHost(value);
        float *ptrs[]{s[0].data() + i, s[1].data() + i};
        AudioBuffer<float> b(ptrs, 2, block);
        p.processBlock(b, m);
        m.clear();
    }
    return s;
}
// Independent additive saw/square/sine target with the measured architecture's stereo mixer, gain and
// steady-state complex response of its one-pole LP. No harmonic above Nyquist is synthesized.
Stereo ideal(bool pad, int note, double tone, double mix, double detune)
{
    Stereo s;
    for (auto &c : s)
        c.assign(nfft, 0.f);
    const double base = MidiMessage::getMidiNoteInHertz(note), r = std::exp2(detune / 1200.),
                 width = pad ? .82 : .62, gain = std::pow(10., -13. / 20.),
                 alpha = 1. - std::exp(-tau * tone / fs);
    auto add = [&](double freq, double phase, double saw, double pulse, double sine, double l, double right)
    {
        int last = (int)std::floor(fs * .5 / freq);
        for (int h = 1; h <= last; ++h)
        {
            double amp =
                (-2 * saw + (h % 2 ? 4 * pulse : 0)) / (MathConstants<double>::pi * h) + (h == 1 ? sine : 0.);
            if (amp == 0.)
                continue;
            const double omega = tau * freq * h / fs, re = 1. - (1. - alpha) * std::cos(omega),
                         im = (1. - alpha) * std::sin(omega);
            amp *= gain * alpha / std::hypot(re, im);
            double angle = tau * h * phase + omega * start - std::atan2(im, re);
            double si = std::sin(angle), co = std::cos(angle), ds = std::sin(omega), dc = std::cos(omega);
            for (int i = 0; i < nfft; ++i)
            {
                s[0][(size_t)i] += (float)(amp * si * l);
                s[1][(size_t)i] += (float)(amp * si * right);
                double next = si * dc + co * ds;
                co = co * dc - si * ds;
                si = next;
            }
        }
    };
    if (pad)
    {
        add(base / r, 0, .75 * mix, 0, .75 * (1. - mix), width, 1 - width);
        add(base * r, .24, .75 * mix, 0, .75 * (1. - mix), 1 - width, width);
        add(base * .5, 0, 0, 0, .25, 1, 1);
    }
    else
    {
        add(base / r, 0, 1 - mix, mix, 0, width, 1 - width);
        add(base * r, .09, .72, 0, 0, 1 - width, width);
        add(base * .5, 0, 0, 0, .28, 1 - width, width);
    }
    return s;
}
struct Stats
{
    double residual, spur, where;
};
Stats measure(const Stereo &s, int offset, int note, double detune)
{
    const double f = MidiMessage::getMidiNoteInHertz(note), ratio = std::exp2(detune / 1200.), a = f / ratio,
                 b = f * ratio;
    dsp::FFT fft(order);
    std::vector<double> power(nfft / 2);
    for (auto &ch : s)
    {
        std::vector<float> x(2 * nfft);
        for (int i = 0; i < nfft; ++i)
        {
            double t = tau * i / (nfft - 1);
            double win = .35875 - .48829 * std::cos(t) + .14128 * std::cos(2 * t) - .01168 * std::cos(3 * t);
            x[(size_t)i] = (float)(ch[(size_t)(i + offset)] * win);
        }
        fft.performFrequencyOnlyForwardTransform(x.data(), true);
        for (int k = 0; k < nfft / 2; ++k)
            power[(size_t)k] += (double)x[(size_t)k] * x[(size_t)k];
    }
    double bad = 0, total = 0, largest = 0, largestAllowed = 0, where = 0;
    auto harmonic = [&](double hz, double series)
    {
        const double h = std::round(hz / series);
        return h >= 1 && std::abs(hz - h * series) < 8. * fs / nfft;
    };
    for (int k = 14; k < nfft / 2; ++k)
    {
        double hz = (double)k * fs / nfft, pwr = power[(size_t)k];
        total += pwr;
        if (harmonic(hz, a) || harmonic(hz, b) || std::abs(hz - .5 * f) < 8. * fs / nfft)
        {
            largestAllowed = std::max(largestAllowed, pwr);
            continue;
        }
        bad += pwr;
        if (pwr > largest)
        {
            largest = pwr;
            where = hz;
        }
    }
    return {10 * std::log10(bad / total), 10 * std::log10(largest / largestAllowed), where};
}
void run(AudioProcessor &p, bool pad)
{
    const std::array<int, 5> notes{36, 69, 96, 108, 120};
    for (int note : notes)
        for (float spread : {0.f, 1.f})
            for (float mix : {0.f, 1.f})
            {
                float cutoff = 1.f;
                config(p, pad, cutoff, mix, spread);
                auto wet = actual(p, note);
                double detune = spread * (pad ? 40. : 35.);
                auto ref = ideal(pad, note, pad ? 16000. : 18000., mix, detune);
                auto sig = measure(wet, start, note, detune), model = measure(ref, 0, note, detune);
                std::cout << "note=" << note << " cutoff=" << (pad ? 16000 : 18000) << " blend=" << mix * 100
                          << " detune=" << detune << " ct | off-harm=" << sig.residual
                          << " dB | ideal floor=" << model.residual << " dB | strongest=" << sig.spur << " dBc at "
                          << sig.where << " Hz\n";
            }
    for (int note : {36, 108})
    {
        config(p, pad, 0, 1, 1);
        auto sig = measure(actual(p, note), start, note, pad ? 40. : 35.);
        std::cout << "note=" << note << " cutoff=60, max blend/detune; off-harm=" << sig.residual
                  << " dB; strongest=" << sig.spur << " dBc at " << sig.where << " Hz\n";
    }
    // A single parameter step at the same phase is compared with leaving that control fixed.
    for (String label : {"Output", "Cutoff"})
    {
        float worst = 0, peak2ms = 0;
        for (int phase = 0; phase < 10; ++phase)
        {
            config(p, pad, label == String("Cutoff") ? 0.f : 1.f, 1, 0);
            auto &param = find(p, label);
            const auto low = label == String("Output") ? param.getValueForText("-48") : 0.f,
                       high = label == String("Output") ? param.getValueForText("0") : 1.f;
            param.setValueNotifyingHost(low);
            auto dry = actual(p, 69);
            param.setValueNotifyingHost(low);
            int when = start + phase * block;
            auto wet = actual(p, 69, &param, when, high);
            for (int c = 0; c < 2; ++c)
            {
                worst = std::max(worst, std::abs(wet[c][when] - dry[c][when]));
                for (int j = when; j < when + 96; ++j)
                    peak2ms = std::max(peak2ms, std::abs(wet[c][j] - dry[c][j]));
            }
        }
        std::cout << label << " step: max first-sample extra jump versus unautomated reference=" << worst
                  << " FS; max difference within 2 ms=" << peak2ms << " FS\n";
    }
}
} // namespace
int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    try
    {
        check(argc == 2 || (argc == 3 && (String(argv[2]) == "--legacy" || String(argv[2]) == "--bandlimited")),
              "Pass the suite's VST3 folder and optional --legacy/--bandlimited");
        File folder(String::fromUTF8(argv[1]));
        AudioPluginFormatManager fm;
        addDefaultFormatsToManager(fm);
        std::cout << std::fixed << std::setprecision(6);
        for (bool pad : {false, true})
        {
            auto p = load(fm, folder.getChildFile(pad ? "Drift Pad.vst3" : "Ember Synth.vst3"));
            if (argc == 3)
            {
                bool quality = String(argv[2]) == "--bandlimited";
                std::cout << "Band-limited = " << quality << "\n";
                find(*p, "Band-limited").setValueNotifyingHost(quality ? 1.f : 0.f);
            }
            run(*p, pad);
            p->releaseResources();
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
