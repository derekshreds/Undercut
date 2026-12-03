// Compare real VST3 and Apple AU wet impulse responses and render matched musical examples.
#include "apple_offline.h"
#include <chrono>
#include "../../Source/Engine/LoudnessMeter.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <iomanip>

namespace
{
using namespace juce;
using namespace apple_reference;
using Buffer = juce::AudioBuffer<float>;

Stereo matrix(const Stereo &input)
{
    return renderApple(input, kAudioUnitSubType_MatrixReverb, "Apple MatrixReverb", [](AudioUnit au) {
        check(AudioUnitSetParameter(au, kReverbParam_DryWetMix, kAudioUnitScope_Global, 0, 100, 0),
              "100% wet AU");
        // Factory defaults apart from the wet endpoint. Report the actual values.
        for (auto id : {kReverbParam_LargeSize, kReverbParam_PreDelay, kReverbParam_SmallLargeMix})
        {
            AudioUnitParameterValue value{};
            check(AudioUnitGetParameter(au, id, kAudioUnitScope_Global, 0, &value),
                  "Read MatrixReverb parameter");
            std::cout << "  Apple parameter " << id << " = " << value << '\n';
        }
    });
}
struct Host
{
    AudioPluginFormatManager fm;
    OwnedArray<PluginDescription> descriptions;
    explicit Host(File vst)
    {
        addDefaultFormatsToManager(fm);
        for (auto *f : fm.getFormats())
            if (f->getName() == "VST3")
                f->findAllTypesForFile(descriptions, vst.getFullPathName());
        require(descriptions.size() == 1 && descriptions[0]->name == "Halo Reverb",
                "Expected the real Halo Reverb module");
        std::cout << descriptions[0]->name << " " << descriptions[0]->version << '\n';
    }
    void profile()
    {
        constexpr int frames = 64, cycles = 8192;
        String error;
        auto p = fm.createPluginInstance(*descriptions[0], fs, frames, error);
        require(bool(p), "Cannot host real-time profile instance");
        AudioProcessorParameter *room = nullptr;
        AudioProcessorParameter *pre = nullptr;
        for (auto *param : p->getParameters())
        {
            if (param->getName(128) == "Room size")
                room = param;
            if (param->getName(128) == "Pre-delay")
                pre = param;
        }
        require(room && pre, "Missing profile controls");
        p->setNonRealtime(false);
        p->prepareToPlay(fs, frames);
        Buffer blockData(2, frames);
        MidiBuffer midi;
        Random random(3473981);
        std::vector<double> micros;
        micros.reserve(cycles);
        for (int j = -128; j < cycles; ++j)
        {
            if (j % 8 == 0)
            {
                auto t = random.nextFloat();
                room->setValueNotifyingHost(t);
                pre->setValueNotifyingHost(1 - t);
            }
            for (int c = 0; c < 2; ++c)
                for (int n = 0; n < frames; ++n)
                    blockData.setSample(c, n, (random.nextFloat() - .5f) * .25f);
            const auto start = std::chrono::steady_clock::now();
            p->processBlock(blockData, midi);
            auto elapsed =
                std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
            if (j >= 0)
                micros.push_back(elapsed);
            require(std::isfinite(blockData.getMagnitude(0, frames)) &&
                        blockData.getMagnitude(0, frames) < 4,
                    "Invalid output during rapid geometry edits");
        }
        std::sort(micros.begin(), micros.end());
        std::cout << "Halo stereo 48 kHz/64, randomized size/pre-delay every eight blocks: p50 "
                  << micros[cycles / 2] << " us, p99 " << micros[size_t(cycles * .99)] << " us, max "
                  << micros.back() << " us, deadline 1333.33 us.\n";
        p->releaseResources();
    }
    Stereo render(const Stereo &in, float decay, bool calibrated, float bassRatio = 1,
                  float trebleRatio = 1)
    {
        String error;
        auto p = fm.createPluginInstance(*descriptions[0], fs, block, error);
        require(bool(p), "Could not instantiate Halo VST3");
        auto set = [&](String name, float value) {
            for (auto *param : p->getParameters())
                if (param->getName(100) == name)
                {
                    auto norm = param->getValueForText(String(value, 5));
                    param->setValueNotifyingHost(norm);
                    return;
                }
            throw std::runtime_error("Missing VST parameter " + name.toStdString());
        };
        set("Decay", decay);
        if (calibrated)
        {
            set("Bass decay", bassRatio);
            set("Treble decay", trebleRatio);
            set("Modulation", 0);
            set("Late blend", 100);
        }
        p->setNonRealtime(true);
        p->prepareToPlay(fs, block);
        Stereo out = in;
        MidiBuffer midi;
        for (size_t pos = 0; pos < out[0].size(); pos += block)
        {
            float *channels[]{out[0].data() + pos, out[1].data() + pos};
            Buffer buf(channels, 2, int(std::min<size_t>(block, out[0].size() - pos)));
            p->processBlock(buf, midi);
        }
        p->releaseResources();
        return out;
    }
};

Stereo bandpass(Stereo signal, double hz)
{
    // Four cascaded constant-peak bandpasses isolate each probe band before Schroeder integration.
    const double w = MathConstants<double>::twoPi * hz / fs, alpha = std::sin(w) / 4.;
    const double b = alpha / (1. + alpha), a1 = -2. * std::cos(w) / (1. + alpha),
                 a2 = (1. - alpha) / (1. + alpha);
    for (auto &channel : signal)
        for (int stage = 0; stage < 4; ++stage)
        {
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for (auto &x : channel)
            {
                const double y = b * (x - x2) - a1 * y1 - a2 * y2;
                x2 = x1;
                x1 = x;
                y2 = y1;
                y1 = y;
                x = float(y);
            }
        }
    return signal;
}
struct Response
{
    double t20{}, t30{}, correlation{}, density{};
    int first{};
};
Response characterise(const Stereo &ir)
{
    const auto count = ir[0].size();
    std::vector<double> edc(count);
    double sum = 0;
    for (size_t i = count; i-- > 0;)
    {
        sum += std::pow(double(ir[0][i]), 2) + std::pow(double(ir[1][i]), 2);
        edc[i] = sum;
    }
    require(sum > 1.e-6, "Silent impulse response");
    auto regress = [&](double limit) {
        double x = 0, y = 0, xx = 0, xy = 0, n = 0;
        for (size_t i = 0; i < count; i += 8)
        {
            auto level = 10 * std::log10(std::max(1.e-18, edc[i] / sum));
            if (level < limit)
                break;
            if (level > -5)
                continue;
            auto t = double(i) / fs;
            x += t;
            y += level;
            xx += t * t;
            xy += t * level;
            ++n;
        }
        require(n > 10, "No T20/T30 fit");
        return -60. * (n * xx - x * x) / (n * xy - x * y);
    };
    Response r;
    r.t20 = regress(-25);
    r.t30 = regress(-35);
    double ll = 0, rr = 0, lr = 0;
    for (int i = fs / 5; i < fs; ++i)
    {
        double a = ir[0][i], b = ir[1][i];
        ll += a * a;
        rr += b * b;
        lr += a * b;
    }
    r.correlation = lr / std::sqrt(ll * rr);
    auto first = std::find_if(ir[0].begin(), ir[0].end(), [](float x) { return std::abs(x) > 1.e-6f; });
    r.first = int(first - ir[0].begin());
    // Normalized echo density (Abel & Huang): fraction beyond one local standard deviation, relative to
    // Gaussian noise.
    for (int i = fs / 4; i < fs / 2; i += 1024)
    {
        double mean = 0, squares = 0;
        for (int j = 0; j < 1024; ++j)
        {
            double a = ir[0][i + j];
            mean += a;
            squares += a * a;
        }
        mean /= 1024.;
        double sd = std::sqrt(std::max(0., squares / 1024. - mean * mean));
        int hits = 0;
        for (int j = 0; j < 1024; ++j)
            hits += std::abs(ir[0][i + j] - mean) > sd;
        r.density += double(hits) / (1024. * .3173105);
    }
    r.density /= std::ceil((fs / 2. - fs / 4.) / 1024.);
    return r;
}
void print(const char *label, const Response &r)
{
    std::cout << label << " T20=" << r.t20 << " s, T30=" << r.t30 << " s, L onset=" << r.first
              << " frames, late L/R correlation=" << r.correlation
              << ", normalized echo density at 250–500 ms=" << r.density << '\n';
}
void audition(const Stereo &dry, Stereo &a, Stereo &b, const File &folder)
{
    // First match the isolated wet returns, then add the identical dry track and match the complete
    // examples.
    auto loudness = [](const Stereo &s) {
        auto m = std::make_unique<studio::LoudnessMeter>();
        m->prepare(fs);
        m->push(s[0].data(), s[1].data(), int(s[0].size()));
        return m;
    };
    auto match = [&](Stereo &u, Stereo &v, float offset) {
        auto um = loudness(u), vm = loudness(v);
        float target = std::min(um->read().integrated, vm->read().integrated) + offset;
        require(std::isfinite(target), "Insufficient material for gated matching");
        auto scale = [&](Stereo &s, const studio::LoudnessMeter &meter) {
            float lo = 0, hi = 1;
            for (int i = 0; i < 28; ++i)
            {
                auto mid = .5f * (lo + hi);
                if (meter.integratedAtGain(mid) < target)
                    lo = mid;
                else
                    hi = mid;
            }
            for (auto &channel : s)
                for (float &value : channel)
                    value *= .5f * (lo + hi);
        };
        scale(u, *um);
        scale(v, *vm);
        return target;
    };
    float wet = match(a, b, -2.f);
    for (size_t i = 0; i < dry[0].size(); ++i)
        for (int ch = 0; ch < 2; ++ch)
        {
            a[ch][i] += dry[ch][i];
            b[ch][i] += dry[ch][i];
        }
    match(a, b, -1.f);
    auto save = [&](Stereo &s, String name) {
        auto f = folder.getChildFile(name);
        std::unique_ptr<OutputStream> os = f.createOutputStream();
        auto writer = WavAudioFormat().createWriterFor(
            os, AudioFormatWriterOptions()
                    .withNumChannels(2)
                    .withSampleRate(fs)
                    .withBitsPerSample(32)
                    .withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
        float *ptrs[]{s[0].data(), s[1].data()};
        Buffer buffer(ptrs, 2, int(s[0].size()));
        require(writer && writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()),
                "Failed to write listening pair");
    };
    const bool flip = Random::getSystemRandom().nextBool();
    String x = flip ? "Y" : "X", y = flip ? "X" : "Y";
    save(a, "Room " + x + ".wav");
    save(b, "Room " + y + ".wav");
    const auto la = loudness(a)->read().integrated, lb = loudness(b)->read().integrated;
    auto notes = "Apple AUMatrixReverb = " + x + "\nHalo Reverb = " + y + "\nWet returns matched to " +
                 String(wet, 3) + " LUFS before adding the same dry source. Final stereo files measure " +
                 String(la, 3) + " and " + String(lb, 3) + " LUFS.\n";
    require(folder.getChildFile("Answer key.txt").replaceWithText(notes), "Failed to write key");
    std::cout << notes;
}
} // namespace
int main(int argc, char **argv)
{
    using namespace juce;
    using namespace apple_reference;
    try
    {
        ScopedJuceInitialiser_GUI gui;
        require(argc == 4, "Usage: reverb_reference Halo.vst3 original-stereo-48k.wav new-output-dir");
        auto path = [](const char *s) {
            return File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(s));
        };
        auto output = path(argv[3]);
        require(!output.exists(), "Choose a new output folder");
        Host host(path(argv[1]));
        host.profile();
        auto ir = makeStereo(10 * fs);
        ir[0][0] = .5f;
        std::cout << std::fixed << std::setprecision(5);
        auto ref = characterise(matrix(ir));
        print("Apple default, fully wet", ref);
        for (auto seconds : {.5f, 2.f, 5.f})
        {
            auto v = characterise(host.render(ir, seconds, true));
            print(("Halo flat decay target " + String(seconds, 1)).toRawUTF8(), v);
            require(std::abs(v.t20 - seconds) < seconds * .08,
                    "Halo broadband calibrated decay missed tolerance");
        }
        auto coloured = host.render(ir, 2.f, true, 1.6f, .4f);
        for (double frequency : {90., 1200., 15500.})
        {
            auto measured = characterise(bandpass(coloured, frequency));
            print(("Halo with 2 s mid, 1.6x bass, 0.4x treble at " + String(frequency, 0) + " Hz")
                      .toRawUTF8(),
                  measured);
            const double expected = frequency < 200 ? 3.2 : frequency > 10000 ? .8 : 2.;
            require(std::abs(measured.t20 - expected) < .10 * expected,
                    "Band-specific RT60 missed the 10% tolerance");
        }
        // Adjust the Halo chamber decay to the Apple broadband T20, leaving factory tonal/space controls
        // intact.
        float tune = float(ref.t20);
        for (int i = 0; i < 3; ++i)
        {
            auto v = characterise(host.render(ir, tune, false));
            tune *= float(ref.t20 / v.t20);
        }
        auto tuned = characterise(host.render(ir, tune, false));
        print("Halo matched chamber", tuned);
        std::cout << "Halo chamber decay dial = " << tune << " s\n";
        require(std::abs(tuned.t20 - ref.t20) < .035 * ref.t20, "Decay matching failed");
        WavAudioFormat wav;
        auto src = path(argv[2]);
        std::unique_ptr<AudioFormatReader> reader(
            wav.createReaderFor(src.createInputStream().release(), true));
        require(reader && reader->sampleRate == fs && reader->numChannels == 2 &&
                    reader->lengthInSamples > fs && reader->lengthInSamples < fs * 180,
                "Select 48 kHz stereo musical WAV");
        int frames = int(reader->lengthInSamples);
        auto music = makeStereo(frames + 4 * fs);
        float *chans[]{music[0].data(), music[1].data()};
        Buffer buffer(chans, 2, frames);
        require(reader->read(&buffer, 0, frames, 0, true, true), "Cannot read music");
        auto a = matrix(music), b = host.render(music, tune, false);
        require(output.createDirectory().wasOk(), "Could not create paired render folder");
        audition(music, a, b, output);
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
