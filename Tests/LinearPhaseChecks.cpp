#include "../Plugins/ParametricEQ.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <stdexcept>
#include <ostream>
#include <iomanip>
#include <vector>
#include <chrono>
#include <thread>

namespace studio
{
namespace
{
using namespace juce;
using spectral::Placement;
using spectral::Processor;
using spectral::Shape;
using Sample = std::array<float, 2>;
using Audio = std::vector<Sample>;
constexpr double pi = MathConstants<double>::pi;

void check(bool ok, const String &text)
{
    if (!ok)
        throw std::runtime_error(("Spectral linear phase: " + text).toStdString());
}

void set(Processor &p, const String &name, float value)
{
    auto *parameter = p.parameters.getParameter(name);
    check(parameter != nullptr, "missing " + name);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

void field(Processor &p, int band, const char *name, float value)
{
    set(p, spectral::parameterID(band, name), value);
}

void single(Processor &p, Shape shape, float hz, float gain, float q, Placement place = Placement::stereo)
{
    for (int i = 0; i < spectral::bandCount; ++i)
        field(p, i, "enabled", i == 0 ? 1.f : 0.f);
    field(p, 0, "shape", float(int(shape)));
    field(p, 0, "hz", hz);
    field(p, 0, "gain", gain);
    field(p, 0, "q", q);
    field(p, 0, "placement", float(int(place)));
    field(p, 0, "dynamic", 0.f);
}

void prepare(Processor &p, double rate, bool linear = true, int channels = 2)
{
    p.setNonRealtime(true);
    auto layout = p.getBusesLayout();
    const auto bus = channels == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo();
    layout.inputBuses.set(0, bus);
    layout.outputBuses.set(0, bus);
    check(p.setBusesLayout(layout), "bus layout");
    set(p, "phaseMode", linear ? 1.f : 0.f);
    p.setRateAndBufferSizeDetails(rate, 511);
    p.prepareToPlay(rate, 511);
}

struct Event
{
    int sample;
    String id;
    float value;
};

Audio render(Processor &p, const Audio &source, int frames, bool bypass = false, bool irregular = true,
             const std::vector<Event> &events = {}, bool paced = false)
{
    Audio output(size_t(frames), Sample{});
    AudioBuffer<float> work(2, 511);
    MidiBuffer midi;
    constexpr int blockSizes[]{1, 37, 249, 7, 511, 93, 131, 16, 80};
    int blocks = 0;
    size_t event = 0;
    const auto startTime = std::chrono::steady_clock::now();
    for (int pos = 0; pos < frames;)
    {
        while (event < events.size() && events[event].sample == pos)
        {
            set(p, events[event].id, events[event].value);
            ++event;
        }
        int n = std::min(irregular ? blockSizes[blocks++ % int(std::size(blockSizes))] : 256, frames - pos);
        if (event < events.size())
            n = std::min(n, events[event].sample - pos);
        const int channels = p.getTotalNumOutputChannels();
        AudioBuffer<float> chunk(work.getArrayOfWritePointers(), channels, n);
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < channels; ++ch)
                chunk.setSample(ch, i,
                                size_t(pos + i) < source.size() ? source[size_t(pos + i)][size_t(ch)] : 0.f);
        if (bypass)
            p.processBlockBypassed(chunk, midi);
        else
            p.processBlock(chunk, midi);
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < channels; ++ch)
                output[size_t(pos + i)][size_t(ch)] = chunk.getSample(ch, i);
        pos += n;
        if (paced)
            std::this_thread::sleep_until(startTime +
                                          std::chrono::microseconds(int64_t(1.e6 * pos / p.getSampleRate())));
    }
    return output;
}

// Independent RBJ low/high-pass, peak and shelf transfer functions. This
// reference does not use Spectral's state-variable filter or its FIR designer.
double reference(Shape shape, double rate, double centre, double gain, double q, double f)
{
    const double w = 2 * pi * centre / rate, c = std::cos(w), sn = std::sin(w), alpha = sn / (2 * q),
                 A = std::pow(10., gain / 40.);
    double b0, b1, b2, a0, a1, a2;
    if (shape == Shape::bell)
    {
        b0 = 1 + alpha * A;
        b1 = -2 * c;
        b2 = 1 - alpha * A;
        a0 = 1 + alpha / A;
        a1 = -2 * c;
        a2 = 1 - alpha / A;
    }
    else if (shape == Shape::highPass || shape == Shape::lowPass)
    {
        bool hp = shape == Shape::highPass;
        b0 = (1 + (hp ? c : -c)) * .5;
        b1 = (hp ? -2 : 2) * b0;
        b2 = b0;
        a0 = 1 + alpha;
        a1 = -2 * c;
        a2 = 1 - alpha;
    }
    else
    {
        const double sum = A + 1, diff = A - 1, beta = std::sqrt(A) * sn / q;
        if (shape == Shape::lowShelf)
        {
            b0 = A * (sum - diff * c + beta);
            b1 = 2 * A * (diff - sum * c);
            b2 = A * (sum - diff * c - beta);
            a0 = sum + diff * c + beta;
            a1 = -2 * (diff + sum * c);
            a2 = sum + diff * c - beta;
        }
        else
        {
            b0 = A * (sum + diff * c + beta);
            b1 = -2 * A * (diff + sum * c);
            b2 = A * (sum + diff * c - beta);
            a0 = sum - diff * c + beta;
            a1 = 2 * (diff - sum * c);
            a2 = sum - diff * c - beta;
        }
    }
    const auto z = std::polar(1., -2 * pi * f / rate);
    return std::abs((b0 + b1 * z + b2 * z * z) / (a0 + a1 * z + a2 * z * z));
}

std::complex<double> measured(const Audio &impulse, int channel, int centre, double rate, double hz)
{
    const auto step = std::polar(1., -2 * pi * hz / rate);
    auto phase = std::polar(1., 2 * pi * hz * centre / rate);
    std::complex<double> sum{};
    for (const auto &x : impulse)
    {
        sum += double(x[size_t(channel)]) * phase;
        phase *= step;
    }
    return sum;
}

float difference(const Audio &a, const Audio &b)
{
    check(a.size() == b.size(), "capture size mismatch");
    float worst = 0;
    for (size_t i = 0; i < a.size(); ++i)
        for (int j = 0; j < 2; ++j)
            worst = std::max(worst, std::abs(a[i][size_t(j)] - b[i][size_t(j)]));
    return worst;
}

void staticResponse()
{
    const Audio impulse{{1.f, 0.f}};
    for (double rate : {44100., 48000., 96000.})
    {
        Processor p;
        prepare(p, rate);
        int delay = p.getLatencySamples();
        check(delay > 0 && p.linearPhaseTaps() % 2 == 1 &&
                  p.linearPhaseHop() + (p.linearPhaseTaps() - 1) / 2 == delay,
              "reported group plus scheduling delay");
        for (auto shape : {Shape::highPass, Shape::lowShelf, Shape::bell, Shape::highShelf, Shape::lowPass})
        {
            single(p, shape, 1000, 9, 1.4f);
            p.reset();
            const auto ir = render(p, impulse, 2 * delay + 17);
            double symmetry = 0;
            for (int k = 1; k <= delay; ++k)
                symmetry =
                    std::max(symmetry, std::abs(double(ir[size_t(delay - k)][0]) - ir[size_t(delay + k)][0]));
            check(symmetry < 2.e-6, "FIR impulse is not symmetric");
            for (double f : {65., 183., 417., 803., 1000., 1847., 5021., 13457.})
            {
                const auto h = measured(ir, 0, delay, rate, f);
                const auto expected = reference(shape, rate, 1000, 9, 1.4, f);
                const auto db = 20. * std::log10(std::abs(h) / expected);
                check(std::abs(db) < .055 && std::abs(std::arg(h)) < .0012,
                      spectral::shapeNames()[int(shape)] + " magnitude/phase mismatch at " + String(f, 0) +
                          " Hz");
                check(std::abs(measured(ir, 1, delay, rate, f)) < 3.e-6,
                      "linked stereo leaked across channels");
            }
        }
        single(p, Shape::bell, 65, -8, 3.0f);
        p.reset();
        const auto bass = render(p, impulse, 2 * delay + 17);
        for (double f : {48., 65., 80.})
            check(std::abs(20. * std::log10(std::abs(measured(bass, 0, delay, rate, f)) /
                                            reference(Shape::bell, rate, 65, -8, 3, f))) < .15,
                  "bass resolution");
    }
}

void alignmentAndRouting()
{
    Processor p;
    prepare(p, 48000);
    auto *mode = p.parameters.getParameter("phaseMode");
    check(mode && !mode->isAutomatable() && p.getParameters()[97] == mode,
          "phase mode order or automation contract");
    Audio dry(29000);
    for (size_t i = 0; i < dry.size(); ++i)
        dry[i] = {float(.13 * std::sin(.071 * i) + .08 * std::sin(.008 * i)), float(.2 * std::sin(.031 * i))};
    single(p, Shape::bell, 1000, 12, 2);
    set(p, "output", -7);
    p.reset();
    int delay = p.getLatencySamples();
    auto bypass = render(p, dry, int(dry.size()) + delay, true);
    for (size_t i = 0; i < dry.size(); ++i)
        check(dry[i] == bypass[i + size_t(delay)], "bypass not bit-aligned to dry input");
    set(p, "output", 0);
    single(p, Shape::bell, 1000, 0, 2);
    p.reset();
    auto neutral = render(p, dry, int(dry.size()) + delay);
    for (size_t i = 0; i < dry.size(); ++i)
        check(dry[i] == neutral[i + size_t(delay)], "flat FIR altered the program");

    for (auto place : {Placement::left, Placement::right, Placement::mid, Placement::side})
    {
        single(p, Shape::bell, 1000, 12, 1, place);
        p.reset();
        auto ir = render(p, {{1, 0}}, 2 * delay + 4);
        double a = std::pow(10., 12. / 20.), wantL = place == Placement::left    ? a
                                                     : place == Placement::right ? 1.
                                                                                 : (a + 1) * .5;
        double wantR = place == Placement::mid ? (a - 1) * .5 : place == Placement::side ? -(a - 1) * .5 : 0.;
        check(std::abs(measured(ir, 0, delay, 48000, 1000) - wantL) < .0006 &&
                  std::abs(measured(ir, 1, delay, 48000, 1000) - wantR) < .0006,
              "L/R or M/S projection phase");
    }
    single(p, Shape::bell, 1000, 12, 1, Placement::left);
    field(p, 1, "enabled", 1);
    field(p, 1, "shape", float(int(Shape::bell)));
    field(p, 1, "hz", 1000);
    field(p, 1, "gain", 6);
    field(p, 1, "placement", float(int(Placement::side)));
    p.reset();
    auto mixed = render(p, {{1, 0}}, 2 * delay + 4);
    double left = std::pow(10., 12. / 20.), side = std::pow(10., 6. / 20.);
    check(std::abs(measured(mixed, 0, delay, 48000, 1000) - left * (side + 1) * .5) < .001 &&
              std::abs(measured(mixed, 1, delay, 48000, 1000) + left * (side - 1) * .5) < .001,
          "mixed matrix cascade order");

    prepare(p, 48000, true, 1);
    single(p, Shape::bell, 1000, 12, 1, Placement::side);
    p.reset();
    auto mono = render(p, {{1, 0}}, 2 * delay + 4);
    check(mono[size_t(delay)][0] == 1.f, "mono side placement");
}

void automationAndState()
{
    Processor p;
    single(p, Shape::lowShelf, 320, 0, .7071f);
    prepare(p, 48000);
    const int delay = p.getLatencySamples(), hop = p.linearAutomationHop();
    const String gain = spectral::parameterID(0, "gain"), hz = spectral::parameterID(0, "hz"),
                 q = spectral::parameterID(0, "q");
    const std::vector<Event> automation{{3497, gain, 6}, {8293, hz, 620}, {16278, q, 1.6f}, {22177, gain, -8}};
    Audio programme(38573, Sample{.15f, .075f});
    p.setNonRealtime(false);
    auto live = render(p, programme, int(programme.size()) + delay, false, true, automation, true);
    check(p.lateLinearKernels() == 0, "kernel designer missed a live automation deadline");
    const int firstChange = ((automation[0].sample + hop - 1) / hop) * hop;
    for (int i = 0; i < firstChange; ++i)
        check(std::abs(live[size_t(delay + i)][0] - .15f) < 2.e-5f,
              "automation anticipated the source-time grid");
    for (int i = firstChange + 2 * hop; i < 8000; ++i)
        check(std::abs(live[size_t(delay + i)][0] - .15f * std::pow(10.f, .3f)) < .001f,
              "automation did not settle");
    float largestStep = 0;
    for (int i = delay + firstChange + 1; i < delay + int(programme.size()) - hop; ++i)
        largestStep = std::max(largestStep, std::abs(live[size_t(i)][0] - live[size_t(i - 1)][0]));
    check(largestStep < .001f, "filter update produced an abrupt discontinuity");
    p.setNonRealtime(true);
    single(p, Shape::lowShelf, 320, 0, .7071f);
    p.reset();
    auto offline = render(p, programme, int(programme.size()) + delay, false, false, automation);
    check(difference(live, offline) < 1.e-6f, "offline/block-size dependence");

    single(p, Shape::bell, 1000, 0, 2);
    field(p, 0, "dynamic", 1);
    field(p, 0, "range", -12);
    field(p, 0, "threshold", -50);
    p.reset();
    auto staticSignal = render(p, programme, int(programme.size()) + delay);
    check(p.gainMotion(0) == 0.f && p.band(0).dynamic,
          "linear phase did not retain and suspend dynamic band settings");
    check(staticSignal[size_t(delay + 16000)][0] == programme[16000][0],
          "dynamic gain leaked into static linear phase");
    MemoryBlock blob;
    p.getStateInformation(blob);
    Processor restored;
    restored.setStateInformation(blob.getData(), int(blob.getSize()));
    restored.setRateAndBufferSizeDetails(48000, 257);
    restored.prepareToPlay(48000, 257);
    check(restored.linearPhaseEnabled() && restored.getLatencySamples() == delay && restored.band(0).dynamic,
          "state did not restore phase mode and stored dynamics");
    auto xml = AudioProcessor::getXmlFromBinary(blob.getData(), int(blob.getSize()));
    auto old = ValueTree::fromXml(*xml);
    old.removeChild(old.getChildWithProperty("id", "phaseMode"), nullptr);
    AudioProcessor::copyXmlToBinary(*old.createXml(), blob);
    restored.setStateInformation(blob.getData(), int(blob.getSize()));
    check(!restored.linearPhaseEnabled() && restored.getLatencySamples() == 0,
          "legacy preset failed to restore zero-latency minimum phase");
}
void resolutionResponse(std::ostream *csv = nullptr)
{
    if (csv)
        *csv << "rate,tier,taps,latency,hz,target_db,measured_db,error_db,aligned_phase_rad\n"
             << std::setprecision(9);
    constexpr double rates[]{44100., 48000., 88200., 96000., 192000.};
    for (double rate : rates)
    {
        for (int tier : {0, 1, 2})
        {
            Processor p;
            single(p, Shape::bell, 20, -12, 12);
            set(p, "linearResolution", float(tier));
            prepare(p, rate);
            const int delay = p.getLatencySamples();
            const int standardDelay = rate >= 192000 ? 32768 : rate >= 88200 ? 16384 : 8192;
            check(delay == standardDelay * (tier == 2 ? 8 : tier == 1 ? 4 : 1), "resolution latency");
            const auto ir = render(p, {{1, 0}}, 2 * delay + 7);
            double largestPhase = 0, errorAtCentre = 0;
            for (double f : {18., 19., 19.5, 20., 20.5, 21., 22., 30.})
            {
                const auto h = measured(ir, 0, delay, rate, f);
                const double error =
                    20. * std::log10(std::abs(h) / reference(Shape::bell, rate, 20, -12, 12, f));
                if (csv)
                {
                    const auto db = 20. * std::log10(std::abs(h));
                    *csv << rate << ',' << tier << ',' << p.linearPhaseTaps() << ',' << delay << ',' << f << ','
                         << db - error << ',' << db << ',' << error << ',' << std::arg(h) << '\n';
                }
                std::array<spectral::Band, spectral::bandCount> bands;
                for (int b = 0; b < spectral::bandCount; ++b)
                    bands[size_t(b)] = p.band(b);
                const auto preview = spectral::linearCurveDb(bands, f, rate, false, delay, p.linearPhaseTaps());
                check(std::abs(preview[0] - 20. * std::log10(std::abs(h))) < .035,
                      "finite-FIR editor curve disagrees with the audio");
                largestPhase = std::max(largestPhase, std::abs(std::arg(h)));
                if (f == 20.)
                    errorAtCentre = error;
                if (tier == 2)
                    check(std::abs(error) < .15,
                          "maximum-resolution narrow bell response at " + String(rate) + " Hz");
            }
            check(largestPhase < .0001, "resolution-dependent phase error");
            if (tier == 1)
                check(std::abs(errorAtCentre) < .7, "high-resolution sub-bass response");
            if (tier == 0 && rate == 48000.)
                check(std::abs(errorAtCentre - 4.94652) < .0005, "0.6 standard response changed");
        }
    }
}

void resolutionStateAndAutomation()
{
    Processor p;
    auto *resolution = p.parameters.getParameter("linearResolution");
    check(resolution && !resolution->isAutomatable() && p.getParameters()[98] == resolution,
          "append-only resolution parameter");
    set(p, "linearResolution", 2);
    prepare(p, 48000, false);
    check(!p.linearPhaseEnabled() && p.linearActiveBytes() == 0 && p.getLatencySamples() == 0,
          "minimum phase woke an unused resolution");
    set(p, "phaseMode", 1);
    for (int tier : {0, 1, 2, 0})
    {
        set(p, "linearResolution", float(tier));
        const int delay = 8192 * (tier == 0 ? 1 : tier == 1 ? 4 : 8);
        check(p.getLatencySamples() == delay && p.linearPhaseEnabled(), "live resolution did not publish PDC");
        const Audio impulses{{1.f, -.5f}, {.2f, .75f}};
        const auto y = render(p, impulses, delay + 5, true);
        check(y[size_t(delay)] == impulses[0] && y[size_t(delay) + 1] == impulses[1],
              "resolution bypass alignment");
        for (int i = 0; i < delay; ++i)
            check(y[size_t(i)] == Sample{}, "resolution switch reused previous audio");
    }
    set(p, "linearResolution", 2);
    p.setCurrentProgram(3);
    check(p.getLatencySamples() == 65536 && resolution->getValue() == 1.f,
          "preset changed chosen FIR resolution");
    MemoryBlock state;
    p.getStateInformation(state);
    Processor loaded;
    loaded.setStateInformation(state.getData(), int(state.getSize()));
    loaded.prepareToPlay(48000, 64);
    check(loaded.getLatencySamples() == 65536, "maximum resolution state recall");
    auto xml = AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize()));
    auto legacy = ValueTree::fromXml(*xml);
    legacy.removeChild(legacy.getChildWithProperty("id", "linearResolution"), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), state);
    loaded.setStateInformation(state.getData(), int(state.getSize()));
    check(loaded.getLatencySamples() == 8192, "0.6 linear state loaded over Maximum failed to select Standard");

    for (int tier : {1, 2})
    {
        Processor q;
        single(q, Shape::lowShelf, 500, 0, .7071f);
        set(q, "linearResolution", float(tier));
        prepare(q, 48000);
        const int hop = q.linearAutomationHop(), delay = q.getLatencySamples();
        const String gain = spectral::parameterID(0, "gain");
        const std::vector<Event> events{{hop - 59, gain, 6}, {4 * hop + 29, gain, -6}};
        Audio source(size_t(10 * hop), Sample{.15f, -.075f});
        q.setNonRealtime(false);
        const auto live = render(q, source, int(source.size()) + delay, false, true, events, true);
        check(q.lateLinearKernels() == 0, "long FIR live curve missed its scheduled update");
        check(std::abs(live[size_t(delay + 4 * hop)][0] - .15f * std::pow(10.f, .3f)) < .0001f &&
                  std::abs(live[size_t(delay + 8 * hop)][0] - .15f * std::pow(10.f, -.3f)) < .0001f,
              "long FIR automation failed to reach requested gain");
        set(q, gain, 0);
        q.setNonRealtime(true);
        q.reset();
        const auto offline = render(q, source, int(source.size()) + delay, false, false, events);
        check(difference(live, offline) < 1.e-6f,
              "long FIR paced live and irregular offline automation differ");
    }
}
void compactDefaultAndShiftInvariance()
{
    Processor p;
    p.setRateAndBufferSizeDetails(48000, 64);
    p.prepareToPlay(48000, 64);
    check(p.getLatencySamples() == 0 && p.linearPhaseTaps() == 0,
          "minimum phase activated an unused FIR engine");
    single(p, Shape::bell, 720, 7, 1.4f);
    prepare(p, 48000);
    const int delay = p.getLatencySamples(), shift = 347;
    const Audio impulse{{1.f, 0.f}};
    auto original = render(p, impulse, 2 * delay + 500);
    Audio shifted(size_t(shift + 1), Sample{});
    shifted.back() = impulse[0];
    p.reset();
    auto later = render(p, shifted, int(original.size()) + shift);
    float error = 0;
    for (size_t i = 0; i < original.size(); ++i)
        error = std::max(error, std::abs(original[i][0] - later[i + size_t(shift)][0]));
    check(error < 2.e-6f, "impulse response changes with input position inside a convolution partition");
    p.setCurrentProgram(2);
    check(p.linearPhaseEnabled() && p.getLatencySamples() == delay,
          "factory EQ preset changed the chosen phase mode");
}

} // namespace
// Used by the optional standalone benchmark to emit the same black-box measurements checked here.
void measureSpectralResolution(std::ostream &output)
{
    resolutionResponse(&output);
}

void measureSpectralTones(std::ostream &csv)
{
    csv << "rate,tier,measured_db,aligned_phase_deg\n" << std::setprecision(9);
    for (double rate : {44100., 48000., 88200., 96000., 192000.})
    {
        for (int tier : {0, 1, 2})
        {
            Processor p;
            single(p, Shape::bell, 20, -12, 12);
            set(p, "linearResolution", float(tier));
            prepare(p, rate);
            const int delay = p.getLatencySamples(), start = 2 * delay + 2048, cycleSamples = int(rate / 2);
            Audio source(size_t(start + cycleSamples), Sample{});
            for (size_t i = 0; i < source.size(); ++i)
                source[i][0] = float(.25 * std::cos(2 * pi * 20 * double(i) / rate));
            const auto output = render(p, source, int(source.size()));
            // Fit ten steady cycles after the entire FIR has been primed.
            std::complex<double> fit{};
            for (int i = start; i < start + cycleSamples; ++i)
                fit += double(output[size_t(i)][0]) * std::polar(1., -2 * pi * 20 * (i - delay) / rate);
            fit *= 2. / (.25 * cycleSamples);
            const auto db = 20. * std::log10(std::abs(fit));
            check(tier != 2 || std::abs(db + 12) < .15, "Maximum steady 20 Hz tone");
            csv << rate << ',' << tier << ',' << db << ',' << std::arg(fit) * 180 / pi << '\n';
        }
    }
}
void checkLinearPhase()
{
    compactDefaultAndShiftInvariance();
    staticResponse();
    alignmentAndRouting();
    automationAndState();
    resolutionResponse();
    resolutionStateAndAutomation();
}
} // namespace studio
