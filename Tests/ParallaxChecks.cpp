#include "../Plugins/Parallax.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using Processor = parallax::Processor;
using Audio = AudioBuffer<float>;
void expect(bool pass, const String &why)
{
    if (!pass)
        throw std::runtime_error(("Parallax: " + why).toStdString());
}
void set(Processor &p, const String &id, float value)
{
    auto *a = p.state.getParameter(id);
    expect(a != nullptr, "Missing " + id);
    a->setValueNotifyingHost(a->convertTo0to1(value));
}
void all(Processor &p, const String &field, float value)
{
    for (int b = 0; b < 4; ++b)
        set(p, parallax::bandID(b, field), value);
}
Audio input(int frames, int rate, bool mono = false)
{
    Audio out(2, frames);
    uint32_t random = 3492;
    for (int i = 0; i < frames; ++i)
    {
        random = random * 1664525u + 1013904223u;
        const double t = i / double(rate);
        const float l = float(.19 * std::sin(MathConstants<double>::twoPi * 73 * t) +
                              .12 * std::sin(MathConstants<double>::twoPi * 1217 * t));
        const float r = mono ? l
                             : float(.21 * std::cos(MathConstants<double>::twoPi * 381 * t) +
                                     .105 * std::sin(MathConstants<double>::twoPi * 7982 * t) +
                                     .01 * (double(random) / 2147483648. - 1.));
        out.setSample(0, i, l);
        out.setSample(1, i, r);
    }
    return out;
}
Audio run(Processor &p, const Audio &src, int rate, bool bypass = false, bool scope = false)
{
    p.setRateAndBufferSizeDetails(rate, 512);
    p.prepareToPlay(rate, 512);
    p.setScopeActive(scope);
    const int total = src.getNumSamples() + p.getLatencySamples();
    Audio out(2, total);
    out.clear();
    for (int c = 0; c < 2; ++c)
        out.copyFrom(c, 0, src, c, 0, src.getNumSamples());
    MidiBuffer m;
    const int sizes[]{17, 63, 128, 31, 257, 96, 512};
    for (int n = 0, b = 0; n < total; ++b)
    {
        int count = std::min(sizes[b % 7], total - n);
        Audio view(out.getArrayOfWritePointers(), 2, n, count);
        if (bypass)
            p.processBlockBypassed(view, m);
        else
            p.processBlock(view, m);
        n += count;
    }
    return out;
}
void neutral()
{
    for (int hz : {44100, 48000, 96000, 192000})
    {
        auto signal = input(hz / 3, hz);
        Processor p;
        for (bool showing : {false, true})
        {
            auto y = run(p, signal, hz, false, showing);
            int delay = p.getLatencySamples();
            expect(delay == (hz <= 48000 ? 2048 : hz <= 96000 ? 4096 : 8192), "Declared latency");
            for (int c = 0; c < 2; ++c)
            {
                for (int i = 0; i < delay; ++i)
                    expect(y.getSample(c, i) == 0,
                           "Startup not silent at " + String(hz) + " / " + String(c) + " / " + String(i) +
                               " level " + String(y.getSample(c, i), 14) + " scope " + String(int(showing)));
                expect(std::memcmp(y.getReadPointer(c, delay), signal.getReadPointer(c),
                                   sizeof(float) * size_t(signal.getNumSamples())) == 0,
                       "Neutral changed the original PCM");
            }
        }
        p.setCurrentProgram(5);
        auto y = run(p, signal, hz, true);
        for (int c = 0; c < 2; ++c)
            expect(std::memcmp(y.getReadPointer(c, p.getLatencySamples()), signal.getReadPointer(c),
                               sizeof(float) * size_t(signal.getNumSamples())) == 0,
                   "Host bypass was not aligned");
    }
}
void widthAndRecovery()
{
    constexpr int hz = 48000;
    auto s = input(32768, hz);
    for (float width : {-100.f, 0.f, 60.f, 130.f, 200.f})
    {
        Processor p;
        all(p, "Width", width);
        auto y = run(p, s, hz);
        double peak = 0;
        for (int i = 0; i < s.getNumSamples(); ++i)
        {
            auto l = s.getSample(0, i), r = s.getSample(1, i), m = (l + r) * .5f,
                 side = (l - r) * .5f * width * .01f;
            int at = i + p.getLatencySamples();
            peak = std::max({peak, std::abs(double(y.getSample(0, at) - m - side)),
                             std::abs(double(y.getSample(1, at) - m + side))});
        }
        expect(peak < 1.5e-6, "Uniform width gain or reconstruction");
    }
    for (int i = 0; i < s.getNumSamples(); ++i)
        s.setSample(1, i, -s.getSample(0, i));
    for (float recovery : {-100.f, 0.f, 100.f})
    {
        Processor p;
        all(p, "Width", 0);
        all(p, "Recover", recovery);
        auto y = run(p, s, hz);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < s.getNumSamples(); ++i)
                expect(std::abs(y.getSample(ch, i + p.getLatencySamples()) -
                                s.getSample(0, i) * recovery * .01f) < 1.5e-6,
                       "Polarity recovery did not yield the selected channel");
    }
}
double tone(const Audio &a, int channel, int first, int count, double hz, int rate)
{
    std::complex<double> sum{}, z{1., 0.};
    const auto step = std::polar(1., -MathConstants<double>::twoPi * hz / rate);
    for (int i = 0; i < count; ++i)
    {
        double w = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / (count - 1));
        sum += w * double(a.getSample(channel, first + i)) * z;
        z *= step;
    }
    return 4. * std::abs(sum) / (count - 1);
}
void bandsAndGeneration()
{
    constexpr int hz = 48000, n = 48000;
    const std::array<double, 4> notes{46.875, 351.5625, 1875., 11250.};
    Audio anti(2, n);
    for (int i = 0; i < n; ++i)
    {
        double v = 0;
        for (auto f : notes)
            v += .065 * std::sin(MathConstants<double>::twoPi * f * i / hz);
        anti.setSample(0, i, float(v));
        anti.setSample(1, i, float(-v));
    }
    for (int band = 0; band < 4; ++band)
    {
        Processor p;
        set(p, parallax::bandID(band, "Width"), 0);
        const auto y = run(p, anti, hz);
        const int at = p.getLatencySamples() + 4096;
        for (int k = 0; k < 4; ++k)
        {
            const auto ratio = tone(y, 0, at, 32768, notes[k], hz) / tone(anti, 0, 4096, 32768, notes[k], hz);
            expect(k == band ? ratio < .14 : ratio > .90,
                   "Independent crossover separation at " + String(notes[k]) + " Hz");
        }
        set(p, parallax::bandID(band, "Bypass"), 1);
        auto original = run(p, anti, hz);
        expect(std::memcmp(original.getReadPointer(0, p.getLatencySamples()), anti.getReadPointer(0),
                           sizeof(float) * n) == 0,
               "Band bypass did not restore neutral");
        set(p, parallax::bandID(band, "Solo"), 1);
        auto solo = run(p, anti, hz);
        for (int k = 0; k < 4; ++k)
        {
            auto ratio = tone(solo, 0, at, 32768, notes[k], hz) / tone(anti, 0, 4096, 32768, notes[k], hz);
            expect(k == band ? ratio > .86 : ratio < .10, "Solo did not isolate the intended band");
        }
    }
    auto mono = input(n, hz, true);
    Processor p;
    all(p, "Generate", 100);
    auto y = run(p, mono, hz, false, true);
    double sideEnergy = 0;
    int delay = p.getLatencySamples();
    for (int i = 0; i < n; ++i)
    {
        const auto l = y.getSample(0, i + delay), r = y.getSample(1, i + delay);
        expect(std::abs((l + r) * .5f - mono.getSample(0, i)) < 2.e-7f,
               "Generated image changed the mono fold");
        if (i > 4096 && i < n - 4096)
            sideEnergy += .25 * (l - r) * (l - r);
    }
    expect(std::sqrt(sideEnergy / n) > .07, "Mono generator did not produce a material side signal");
    set(p, "monitor", 2);
    auto tap = run(p, mono, hz);
    for (int i = 0; i < n; ++i)
    {
        int at = i + delay;
        float wanted = .5f * (y.getSample(0, at) - y.getSample(1, at));
        expect(std::abs(tap.getSample(0, at) - wanted) < 1.5e-6f &&
                   std::abs(tap.getSample(1, at) - wanted) < 1.5e-6f,
               "Isolated generated side differs from program");
    }
    set(p, "monitor", 1);
    auto side = run(p, mono, hz);
    for (int i = 0; i < n; ++i)
        expect(std::abs(side.getSample(0, i + delay) - tap.getSample(0, i + delay)) < 1.e-6f,
               "Side monitor leaked center energy");
    AudioProcessor::BusesLayout layout;
    layout.inputBuses.add(AudioChannelSet::mono());
    layout.outputBuses.add(AudioChannelSet::stereo());
    expect(p.setBusesLayout(layout), "Mono input/stereo output rejected");
    set(p, "monitor", 0);
    Audio poison(mono);
    poison.applyGain(1, 0, n, -1);
    auto fromMono = run(p, poison, hz);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < n; ++i)
            expect(std::abs(fromMono.getSample(c, i + delay) - y.getSample(c, i + delay)) < 1.e-6f,
                   "Mono input used the spare channel as source");
    layout.outputBuses.set(0, AudioChannelSet::mono());
    expect(p.setBusesLayout(layout), "Mono bus rejected");
    auto folded = run(p, mono, hz);
    for (int i = 0; i < n; ++i)
        expect(std::abs(folded.getSample(0, i + delay) - mono.getSample(0, i)) < 1.e-6f,
               "Mono output fold changed");
}
// The 192 kHz scheduler decomposes an 8192-point transform into eight shorter transforms.
// Check a signed broadband matrix and an isolated component through irregular 17..512 frame blocks.
void highRateTransform()
{
    for (int hz : {176400, 192000})
    {
        constexpr int n = 50000;
        auto audio = input(n, hz);
        Processor p;
        all(p, "Width", -170.f);
        const auto y = run(p, audio, hz, false, true);
        const int delay = p.getLatencySamples();
        for (int i = 0; i < n; ++i)
        {
            const double l = audio.getSample(0, i), r = audio.getSample(1, i), mid = (l + r) * .5,
                         side = (l - r) * -.85;
            expect(std::abs(y.getSample(0, i + delay) - mid - side) < 2.e-6 &&
                       std::abs(y.getSample(1, i + delay) - mid + side) < 2.e-6,
                   "High-rate transform lost a lane, phase, or normalization");
        }
        p.setCurrentProgram(0);
        set(p, "band3Solo", 1);
        auto isolated = run(p, audio, hz);
        const double pass =
            tone(isolated, 0, delay + 8192, 32768, 1217., hz) / tone(audio, 0, 8192, 32768, 1217., hz);
        const double rejected =
            tone(isolated, 0, delay + 8192, 32768, 73., hz) / tone(audio, 0, 8192, 32768, 73., hz);
        expect(pass > .76 && rejected < .01,
               "High-rate crossover did not select the requested spectral band.");
    }
}

void bassGuard()
{
    Processor p;
    auto* control = p.state.getParameter("bassSideGuard");
    expect(control && p.getParameters()[29] == control && control->getVersionHint() == 2 &&
               control->isAutomatable() && control->getDefaultValue() == 0.f && control->getText(0.f,24) == "Off",
           "Bass side guard changed the host layout or Off default");
    const auto synth = [](int rate) {
        Audio score(2,int(1.46 * rate));
        for (int n = 0; n < score.getNumSamples(); ++n)
        {
            const double sec = double(n) / rate, phase = MathConstants<double>::twoPi * sec;
            const auto burst = jlimit(0.,1.,std::min((sec-.36)/.008,(.80-sec)/.008));
            const auto mid = .18 * std::sin(45. * phase);
            const auto side = (.08 + .52 * burst) * std::sin(45. * phase) + .14 * std::sin(2600. * phase);
            score.setSample(0,n,float(mid + side));
            score.setSample(1,n,float(mid - side));
        }
        return score;
    };
    const auto magnitude = [](const Audio& a,int fs,int shift,double start,double duration,double hz,bool side) {
        const int first = int(start * fs), length = int(duration * fs);
        std::complex<double> folded{};
        for (int i = 0; i < length; ++i)
        {
            const auto left = a.getSample(0,first+i+shift), right = a.getSample(1,first+i+shift);
            folded += std::polar(1.,-MathConstants<double>::twoPi * hz * (first+i) / fs) *
                      (.5 * (left + (side ? -right : right)));
        }
        return 2. * std::abs(folded) / length;
    };
    const auto equal = [](const Audio& a,const Audio& b) {
        for (int c : {0,1})
            if (std::memcmp(a.getReadPointer(c),b.getReadPointer(c),size_t(a.getNumSamples()) * sizeof(float)) != 0)
                return false;
        return true;
    };
    for (int fs : {48000,192000})
    {
        const auto score = synth(fs);
        set(p,"bassSideGuard",0.f);
        const auto baseline = run(p,score,fs);
        const auto delay = p.getLatencySamples();
        set(p,"bassSideGuard",100.f);
        const auto controlled = run(p,score,fs);
        const auto quiet = magnitude(controlled,fs,delay,.08,.20,45.,true);
        const auto hotSide = magnitude(controlled,fs,delay,.54,.20,45.,true);
        const auto hotMid = magnitude(controlled,fs,delay,.54,.20,45.,false);
        const auto recovering = magnitude(controlled,fs,delay,.845,.10,45.,true);
        const auto recovered = magnitude(controlled,fs,delay,1.23,.20,45.,true);
        const auto high = magnitude(controlled,fs,delay,.54,.20,2600.,true);
        expect(std::abs(quiet-.08) < 1.e-6 && hotSide / hotMid < 1.05 && hotSide / hotMid > .97 &&
                   recovering < .073 && std::abs(recovered-.08) < .004 && std::abs(high-.14) < .0001 &&
                   p.getLatencySamples() == delay,
               "The guard did not preserve centered lows/highs, cap a side-heavy low and recover. "
               "Quiet " + String(quiet,6) + ", hot side/mid " + String(hotSide / hotMid,4) +
                   ", recovering " + String(recovering,6) + ", recovered " + String(recovered,6));
        float worst = 0.f, level = 0.f;
        for (int n = 0; n < score.getNumSamples(); ++n)
        {
            const auto sum = controlled.getSample(0,n+delay) + controlled.getSample(1,n+delay);
            const auto dry = score.getSample(0,n) + score.getSample(1,n);
            worst = std::max(worst, std::abs(sum-dry));
            level = std::max(level, std::abs(dry));
        }
        // Float rounding in the inverse FFT leaves a few ulps in the mid channel (2.4e-7 with MSVC on x64, about
        // -123 dB below this signal). A guard that really altered the mid would be orders of magnitude larger.
        expect(worst < 5.e-7f,"Bass side guard changed the mono sum by up to " + String(worst, 10) + " (peak sum " +
                                  String(level, 4) + ") at " + String(fs) + " Hz");
        expect(equal(controlled,run(p,score,fs,false,true)) && equal(baseline,run(p,score,fs,true)),
               "Bass side guard changed when metering or bypassing");
        set(p,"band1Bypass",1.f);
        expect(equal(baseline,run(p,score,fs)),"Bass side guard acted on a bypassed Low band");
        set(p,"band1Bypass",0.f);
    }

    const auto score = synth(48000);
    set(p,"bassSideGuard",68.f);
    const auto savedAudio = run(p,score,48000);
    expect(p.programIsEdited(),"Preset status missed an active guard");
    MemoryBlock saved;
    p.getStateInformation(saved);
    Processor restored;
    restored.setStateInformation(saved.getData(),int(saved.getSize()));
    expect(equal(savedAudio,run(restored,score,48000)),"Active Bass side guard changed on recall");
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(),int(saved.getSize())));
    old.removeChild(old.getChildWithProperty("id","bassSideGuard"),nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(),saved);
    restored.setStateInformation(saved.getData(),int(saved.getSize()));
    set(p,"bassSideGuard",0.f);
    expect(!restored.programIsEdited() && equal(run(p,score,48000),run(restored,score,48000)),
           "An old preset inherited side protection");
    set(restored,"bassSideGuard",100.f);
    restored.setCurrentProgram(0);
    expect(!restored.programIsEdited(),"Factory Program inherited side protection");
}

void stateMetersAndAutomation()
{
    Processor p;
    expect(p.getNumPrograms() == 8, "Factory programs");
    p.setCurrentProgram(6);
    expect(!p.programIsEdited() && p.state.getRawParameterValue("band1Recover")->load() > 99.99f,
           "Factory repair state");
    set(p, "band2Pan", -41.3f);
    set(p, "band3Generate", 72.1f);
    set(p, "band4Solo", 1);
    MemoryBlock saved;
    p.getStateInformation(saved);
    p.setCurrentProgram(0);
    p.setStateInformation(saved.getData(), int(saved.getSize()));
    expect(p.getCurrentProgram() == 6 && p.programIsEdited() &&
               std::abs(p.state.getRawParameterValue("band2Pan")->load() + 41.3f) < .051f &&
               p.state.getRawParameterValue("band4Solo")->load() == 1,
           "Edited state recall");
    auto signal = input(48000, 48000);
    set(p, "band4Solo", 0);
    set(p, "outputDb", -3);
    set(p, "monitor", 0);
    auto programme = run(p, signal, 48000);
    set(p, "monitor", 3);
    auto diff = run(p, signal, 48000);
    int delay = p.getLatencySamples();
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 48000; ++i)
            expect(std::abs((programme.getSample(c, i + delay) - signal.getSample(c, i)) -
                            diff.getSample(c, i + delay)) < 2.e-6f,
                   "Difference monitor was not the trimmed program minus aligned dry");
    p.setCurrentProgram(0);
    Audio coherent(2, 24000);
    for (int i = 0; i < 24000; ++i)
    {
        coherent.setSample(0, i, .2f);
        coherent.setSample(1, i, -.2f);
    }
    auto meterOutput = run(p, coherent, 48000, false, true);
    parallax::MeterFrame meter;
    p.getMeters(meter);
    expect(meter.correlation < -.999f && meter.bandCorrelation[0] < -.99f && meter.peakDb[1] > -16.f,
           "Output or low-band correlation wrong");
    parallax::ScopeFrame scope;
    expect(p.readScope(scope) && scope.count == scope.size, "No real scope capture");
    for (int i = 0; i < scope.count; ++i)
        expect(std::abs(scope.left[i] - .2f) < 1.e-7 && std::abs(scope.right[i] + .2f) < 1.e-7,
               "Scope samples did not reflect actual stereo outputs");
    p.setScopeActive(false);
    expect(!p.readScope(scope), "Disabled capture produced a frame");
    auto automate = [&](bool irregular)
    {
        Processor v;
        v.prepareToPlay(48000, 512);
        Audio out(signal);
        MidiBuffer midi;
        const int moves[]{0, 1753, 6059, 12023, 29687};
        int next = 0, iteration = 0;
        for (int i = 0; i < out.getNumSamples();)
        {
            if (next < 5 && i == moves[next])
            {
                set(v, "cross1", next % 2 ? 1480.f : 72.f);
                set(v, "cross2", next % 2 ? 160.f : 2970.f);
                set(v, "cross3", next % 2 ? 800.f : 8800.f);
                set(v, "band1Width", float(50 - 30 * next));
                set(v, "bassSideGuard", next % 2 ? 0.f : 100.f);
                set(v, "band2Recover", float(20 * next));
                set(v, "band3Generate", float(next * 20));
                set(v, "band4Pan", float(next * 18 - 30));
                ++next;
            }
            int size = irregular ? std::array<int, 4>{29, 257, 43, 91}[size_t(iteration++) % 4] : 128;
            int n = std::min(
                {size, out.getNumSamples() - i, next < 5 ? moves[next] - i : out.getNumSamples() - i});
            Audio view(out.getArrayOfWritePointers(), 2, i, n);
            v.processBlock(view, midi);
            i += n;
        }
        parallax::MeterFrame meters;
        v.getMeters(meters);
        expect(meters.crossoversHz[0] < meters.crossoversHz[1] &&
                   meters.crossoversHz[1] < meters.crossoversHz[2],
               "Unordered crossover automation");
        return out;
    };
    auto a = automate(false), b = automate(true);
    for (int c = 0; c < 2; ++c)
        expect(std::memcmp(a.getReadPointer(c), b.getReadPointer(c),
                           size_t(a.getNumSamples()) * sizeof(float)) == 0,
               "Host block boundaries affected automated audio");
    set(p, "cross2", 9000);
    set(p, "cross3", 18000);
    run(p, coherent, 8000);
    p.getMeters(meter);
    expect(meter.crossoversHz[2] <= 3680.01f && meter.crossoversHz[1] * 1.12245f <= meter.crossoversHz[2],
           "Low-rate Nyquist clamp or crossover spacing");
}

} // namespace
void checkParallax()
{
    neutral();
    widthAndRecovery();
    highRateTransform();
    bandsAndGeneration();
    bassGuard();
    stateMetersAndAutomation();
}
} // namespace studio
