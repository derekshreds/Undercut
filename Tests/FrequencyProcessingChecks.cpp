#include "../Plugins/ParametricEQ.h"
#include "../Plugins/SpectralDynamics.h"
#include "../Plugins/SpectralGraphEditing.h"
#include <cmath>
#include <complex>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using namespace spectral;
constexpr double rate = 48000, tau = MathConstants<double>::twoPi;
constexpr int bandIndex = 8;
void expect(bool success, const String &why)
{
    if (!success)
        throw std::runtime_error(("Frequency processing: " + why).toStdString());
}
void set(Processor &p, const String &id, float value)
{
    auto *parameter = p.parameters.getParameter(id);
    expect(parameter != nullptr, "missing " + id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}
void region(Processor &p, const char *id, float value)
{
    set(p, parameterID(bandIndex, id), value);
}
void prepare(Processor &p, bool linear, bool frequency, bool external, double sr = rate, int channels = 2,
             int resolution = 0)
{
    auto buses = p.getBusesLayout();
    auto main = channels == 2 ? AudioChannelSet::stereo() : AudioChannelSet::mono();
    buses.inputBuses.set(0, main);
    buses.outputBuses.set(0, main);
    buses.inputBuses.set(1, external ? AudioChannelSet::stereo() : AudioChannelSet::disabled());
    expect(p.setBusesLayout(buses), "requested bus layout");
    for (int i = 0; i < bandCount; ++i)
        set(p, parameterID(i, "enabled"), 0);
    region(p, "enabled", 1);
    region(p, "shape", float(Shape::bell));
    region(p, "gain", 0);
    region(p, "hz", 1650);
    region(p, "q", .7f);
    region(p, "dynamic", 1);
    region(p, "spectral", 1);
    region(p, "key", external ? 1 : 0);
    region(p, "threshold", -28);
    region(p, "range", -10);
    region(p, "selectivity", 100);
    region(p, "attack", 2);
    region(p, "release", 53);
    set(p, "linearResolution", float(resolution));
    set(p, "phaseMode", linear ? 1 : 0);
    set(p, "frequencyProcessing", frequency ? 1 : 0);
    p.setNonRealtime(true);
    p.setRateAndBufferSizeDetails(sr, 257);
    p.prepareToPlay(sr, 257);
}
double dbRatio(double a, double b)
{
    return 20 * std::log10(std::max(1.e-15, a) / std::max(1.e-15, b));
}
float tone(double hz, int frame)
{
    return float(std::sin(tau * hz * frame / rate));
}
struct Level
{
    double strong = 0, quiet = 0;
};
enum class Key
{
    internal,
    external,
    missing,
    otherChannel
};
Level tones(Processor &p, Key key, bool bypass = false, int frames = 45056)
{
    const int delay = p.getLatencySamples(), start = frames - 8192;
    std::complex<double> strong{}, quiet{};
    AudioBuffer<float> audio(p.getTotalNumInputChannels(), 411);
    MidiBuffer midi;
    constexpr int blocks[]{16, 73, 411, 29, 128, 251, 31, 17};
    const float a = key == Key::internal ? .48f : .17f, b = key == Key::internal ? .012f : .17f;
    for (int at = 0, j = 0; at < frames + delay; ++j)
    {
        const int n = std::min(blocks[size_t(j) % std::size(blocks)], frames + delay - at);
        AudioBuffer<float> block(audio.getArrayOfWritePointers(), audio.getNumChannels(), n);
        for (int i = 0; i < n; ++i)
        {
            const auto l = a * tone(1500, at + i) + b * tone(1968.75, at + i);
            block.setSample(0, i, l);
            if (p.getTotalNumOutputChannels() > 1)
                block.setSample(1, i, l);
            if (audio.getNumChannels() >= 4)
            {
                block.setSample(2, i, key == Key::external ? .6f * tone(1500, at + i) : 0.f);
                block.setSample(3, i, key == Key::otherChannel ? .6f * tone(1500, at + i) : 0.f);
            }
        }
        if (bypass)
            p.processBlockBypassed(block, midi);
        else
            p.processBlock(block, midi);
        for (int i = 0; i < n; ++i)
        {
            const int time = at + i - delay;
            if (time < start)
                continue;
            const double x = block.getSample(0, i);
            strong += x * std::polar(1., -tau * 1500 * time / rate);
            quiet += x * std::polar(1., -tau * 1968.75 * time / rate);
        }
        at += n;
    }
    return {dbRatio(2 * std::abs(strong) / 8192, a), dbRatio(2 * std::abs(quiet) / 8192, b)};
}
void frequencyModes()
{
    for (bool linear : {false, true})
        for (auto source : {Key::internal, Key::external, Key::otherChannel})
        {
            Processor p;
            prepare(p, linear, true, source != Key::internal);
            p.requestMotionBand(bandIndex);
            auto level = tones(p, source);
            expect(level.strong < -3. && std::abs(level.quiet) < .35,
                   "selective attenuation " + String(level.strong, 2) + "/" + String(level.quiet, 2) +
                       " dB, linear " + String(int(linear)));
            expect(p.gainMotion(bandIndex) < -3 && p.detectorDb(bandIndex) > -23,
                   "frequency meters did not follow region");
            SpectralMotionFrame marks;
            expect(p.readMotionFrame(marks) && marks.band == bandIndex, "selected spectral curve not available");
            const auto span = std::minmax_element(marks.gainDb.begin(), marks.gainDb.end());
            expect(*span.first < -3 && *span.second > -.3, "per-frequency curve has no variation");
            auto driven = level;
            region(p, "gain", 6);
            p.reset();
            level = tones(p, source);
            expect(level.quiet - driven.quiet > 4., "conventional static bell disappeared in spectral mode");
        }
    Processor off;
    prepare(off, false, false, false);
    const auto dry = tones(off, Key::internal);
    expect(off.getLatencySamples() == 0 && std::abs(dry.strong) < .002 && std::abs(dry.quiet) < .002,
           "inactive spectral mode applied broadband gain");
    Processor missing;
    prepare(missing, false, true, true);
    auto result = tones(missing, Key::missing);
    expect(std::abs(result.strong) < .003 && std::abs(result.quiet) < .003,
           "silent key triggered unrelated spectral cut");
    Processor lifting;
    prepare(lifting, false, true, false);
    region(lifting, "range", 8);
    lifting.reset();
    const auto boost = tones(lifting, Key::internal);
    expect(boost.strong > 4. && std::abs(boost.quiet) < .35, "upward partial movement");
}
void delayAndMonitors()
{
    // Full-scale impulses plus deterministic signed, nonperiodic samples catch off-by-one PDC.
    auto noise = [](int at, int channel) {
        uint32_t x = uint32_t(at + 1) * 0x85ebca6bu + uint32_t(channel + 13);
        x ^= x >> 16;
        x *= 0xc2b2ae35;
        x ^= x >> 13;
        return float(x >> 8) / 33554432.f - .25f;
    };
    for (auto config : std::array<std::pair<int, int>, 3>{{{48000, -1}, {48000, 0}, {192000, 2}}})
    {
        Processor p;
        const auto sr = config.first;
        prepare(p, config.second >= 0, true, true, sr, 2, std::max(0, config.second));
        p.enableAnalyser(true);
        const int d = p.getLatencySamples(), stft = SpectralDynamics::latencyForRate(sr);
        const int fir = config.second < 0 ? 0 : (config.second == 0 ? 8192 : 262144);
        expect(p.frequencyLatencySamples() == stft && d == fir + stft, "combined delay reporting");
        p.setNonRealtime(false);
        p.setMonitor(MonitorMode::band, bandIndex);
        const int window = sr == 192000 ? 32768 : 8192;
        const int frames = d + 2 * window + 73;
        AudioBuffer<float> buffer(4, 2069);
        MidiBuffer midi;
        float residual = 0;
        for (int at = 0; at < frames;)
        {
            const auto n = std::min(2069, frames - at);
            AudioBuffer<float> a(buffer.getArrayOfWritePointers(), 4, n);
            for (int c = 0; c < 4; ++c)
                for (int j = 0; j < n; ++j)
                    a.setSample(c, j, noise(at + j, c));
            p.processBlockBypassed(a, midi);
            for (int c = 0; c < 2; ++c)
                for (int j = 0; j < n; ++j)
                    residual = std::max(
                        residual, std::abs(a.getSample(c, j) - (at + j >= d ? noise(at + j - d, c) : 0.f)));
            at += n;
        }
        expect(residual == 0.f, "host bypass failed to deliver the exact original stereo stream");
        SpectrumFrame frame;
        expect(p.takeSpectrum(frame) && frame.latencySamples == d && frame.keyChannels == 2,
               "analyser does not accept the combined delay");
        for (size_t i = 0; i < frame.left.size(); i += 173)
            expect(frame.left[i] == frame.preLeft[i] && frame.right[i] == frame.preRight[i] &&
                       frame.keyLeft[i] == noise(int(frame.sourceStart + i), 2),
                   "misaligned frequency/FIR capture");
        p.releaseAnalyser();
    }
    for (bool linear : {false, true})
    {
        Processor p;
        prepare(p, linear, true, true);
        p.setNonRealtime(false);
        p.setMonitor(MonitorMode::difference, bandIndex);
        const auto wetMinusDry = tones(p, Key::external);
        expect(wetMinusDry.strong > -20 && wetMinusDry.quiet < -60,
               "Delta did not isolate affected frequencies " + String(wetMinusDry.strong) + "/" +
                   String(wetMinusDry.quiet));
        p.setMonitor(MonitorMode::detector, bandIndex);
        p.reset();
        const auto cue = tones(p, Key::external);
        expect(cue.strong > -3 && cue.quiet < -60, "Detector did not audition the key region");
        p.setNonRealtime(true);
        p.reset();
        const auto offline = tones(p, Key::external);
        expect(offline.strong < -3 && std::abs(offline.quiet) < .35, "monitor leaked into offline program");
    }
}
void broadbandKeyAlignment()
{
    Processor spectral, reference;
    prepare(spectral, false, true, true);
    prepare(reference, false, false, true);
    region(spectral, "spectral", 0);
    region(reference, "spectral", 0);
    spectral.reset();
    reference.reset();
    const int d = spectral.getLatencySamples();
    MidiBuffer midi;
    AudioBuffer<float> wet(4, 257), control(4, 257);
    float worst = 0;
    for (int at = 0; at < 32768; at += 257)
    {
        auto sample = [](int c, int f) {
            if (f < 0)
                return 0.f;
            const auto value = tone(1500, f);
            return c < 2 ? .2f * value : c == 3 && f > 6500 && f < 10500 ? .6f * value : 0.f;
        };
        for (int c = 0; c < 4; ++c)
            for (int j = 0; j < 257; ++j)
            {
                wet.setSample(c, j, sample(c, at + j));
                control.setSample(c, j, sample(c, at + j - d));
            }
        spectral.processBlock(wet, midi);
        reference.processBlock(control, midi);
        for (int c = 0; c < 2; ++c)
            for (int j = 0; j < 257; ++j)
                worst = std::max(worst, std::abs(wet.getSample(c, j) - control.getSample(c, j)));
    }
    expect(worst < 1.e-6f, "frequency stage did not align external key for a broadband follower");
}
void recallAndPrepare()
{
    Processor p;
    prepare(p, false, false, false);
    const int n = p.getParameters().size();
    expect(n == 364, "layout count");
    const auto global = p.parameters.getParameter("frequencyProcessing");
    expect(global == p.getParameters()[291] && !global->isAutomatable(), "host topology or parameter ordering");
    set(p, "frequencyProcessing", 1);
    const auto d = SpectralDynamics::latencyForRate(rate);
    expect(p.getLatencySamples() == d, "live frequency latency switch");
    set(p, "phaseMode", 1);
    expect(p.getLatencySamples() == d + 8192, "live additive FIR latency switch");
    set(p, "frequencyProcessing", 0);
    expect(p.getLatencySamples() == 8192, "disarm lost FIR state");
    set(p, "phaseMode", 0);
    p.setCurrentProgram(9);
    expect(p.frequencyProcessingEnabled() && p.band(8).spectral && p.band(8).external,
           "external preset not armed");
    MemoryBlock bytes;
    p.getStateInformation(bytes);
    auto old = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize())));
    for (int i = old.getNumChildren(); --i >= 0;)
    {
        auto id = old.getChild(i).getProperty("id").toString();
        if (id == "frequencyProcessing" || id.endsWith("_spectral") || id.endsWith("_relative") ||
            id.endsWith("_selectivity"))
            old.removeChild(i, nullptr);
    }
    AudioProcessor::copyXmlToBinary(*old.createXml(), bytes);
    p.setStateInformation(bytes.getData(), int(bytes.getSize()));
    expect(!p.frequencyProcessingEnabled() && p.getLatencySamples() == 0 && !p.band(8).spectral &&
               !p.band(8).relative && p.band(8).selectivity == 65.f,
           "loading legacy state over an edited STFT instance did not restore legacy defaults");
    SpectralGraphEditing graph(p);
    BandSelection selection;
    selection.set(bandIndex);
    region(p, "spectral", 1);
    region(p, "relative", 1);
    region(p, "selectivity", 12);
    graph.reset(selection);
    const auto reset = p.band(bandIndex);
    expect(!reset.spectral && !reset.relative && reset.selectivity == 65.f,
           "graph reset retained frequency controls");
    for (int i = 8; i <= 10; ++i)
    {
        p.setCurrentProgram(i);
        MemoryBlock state;
        p.getStateInformation(state);
        Processor other;
        other.setStateInformation(state.getData(), int(state.getSize()));
        other.prepareToPlay(rate, 128);
        expect(other.frequencyProcessingEnabled() && other.getCurrentProgram() == i &&
                   other.band(other.programFocus()).spectral,
               "new program state roundtrip");
    }
}
} // namespace
void checkFrequencyProcessing()
{
    frequencyModes();
    delayAndMonitors();
    broadbandKeyAlignment();
    recallAndPrepare();
}
} // namespace studio
