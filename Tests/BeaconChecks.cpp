#include "../Plugins/Beacon.h"
#include "../Plugins/KWeighting.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>
#include <vector>

namespace studio
{
namespace
{
using namespace juce;
using Frames = std::vector<std::array<float, 2>>;
void verify(bool pass, const String &reason)
{
    if (!pass)
        throw std::runtime_error(("Beacon: " + reason).toStdString());
}
RangedAudioParameter &parameter(AudioProcessor &p, const String &id)
{
    for (auto *item : p.getParameters())
        if (auto *r = dynamic_cast<RangedAudioParameter *>(item); r && r->getParameterID() == id)
            return *r;
    throw std::runtime_error(("Missing Beacon parameter " + id).toStdString());
}
void set(AudioProcessor &p, const String &id, float v)
{
    auto &r = parameter(p, id);
    r.setValueNotifyingHost(r.convertTo0to1(v));
}
float get(AudioProcessor &p, const String &id)
{
    auto &r = parameter(p, id);
    return r.convertFrom0to1(r.getValue());
}
void prepare(AudioProcessor &p, double rate)
{
    p.setRateAndBufferSizeDetails(rate, 512);
    p.prepareToPlay(rate, 512);
}

Frames run(AudioProcessor &p, const Frames &in, bool bypass = false, bool variable = true,
           int automationFrame = -1, float nextValue = 0.f, const char* automationId = "drive",
           const std::function<void(int)>& beforeBlock = {})
{
    const int delay = p.getLatencySamples(), total = int(in.size()) + delay + 160;
    Frames all(size_t(total), std::array<float, 2>{});
    const int steps[] = {1, 63, 257, 15, 512, 9, 121};
    AudioBuffer<float> storage(2, 512);
    MidiBuffer midi;
    int step = 0;
    for (int start = 0; start < total;)
    {
        int n = std::min(total - start, variable ? steps[step++ % 7] : 128);
        if (start == automationFrame)
            set(p, automationId, nextValue);
        else if (start < automationFrame)
            n = std::min(n, automationFrame - start);
        if (beforeBlock) beforeBlock(start);
        AudioBuffer<float> block(storage.getArrayOfWritePointers(), 2, n);
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < 2; ++ch)
                block.setSample(ch, i, size_t(start + i) < in.size() ? in[size_t(start + i)][size_t(ch)] : 0.f);
        if (bypass)
            p.processBlockBypassed(block, midi);
        else
            p.processBlock(block, midi);
        for (int i = 0; i < n; ++i)
            all[size_t(start + i)] = {block.getSample(0, i), block.getSample(1, i)};
        start += n;
    }
    for (int i = 0; i < delay; ++i)
        verify(all[size_t(i)][0] == 0.f && all[size_t(i)][1] == 0.f, "signal precedes reported latency");
    return Frames(all.begin() + delay, all.end());
}

// Validation oracle: 16x interpolation with a much longer Lanczos kernel.
// Coefficients, phases and window are separate from both production FIRs.
float referencePeak(const Frames &samples)
{
    constexpr int bank = 16, taps = 128;
    static const auto coefficients = [] {
        std::array<std::array<double, taps>, bank> out{};
        auto sinc = [](double x) {
            return std::abs(x) < 1.e-12
                       ? 1.
                       : std::sin(MathConstants<double>::pi * x) / (MathConstants<double>::pi * x);
        };
        for (int p = 0; p < bank; ++p)
        {
            double sum = 0;
            for (int i = 0; i < taps; ++i)
            {
                auto x = i - (taps / 2 - 1) - double(p) / bank;
                out[p][i] = sinc(x) * sinc(x / (taps / 2));
                sum += out[p][i];
            }
            for (auto &v : out[p])
                v /= sum;
        }
        return out;
    }();
    std::vector<double> src(samples.size() + taps * 2, 0.);
    for (size_t i = 0; i < samples.size(); ++i)
        src[i + taps] = samples[i][0];
    double highest = 0.;
    for (size_t start = 0; start + taps <= src.size(); ++start)
        for (const auto &h : coefficients)
        {
            double y = 0.;
            for (int i = 0; i < taps; ++i)
                y += src[start + size_t(i)] * h[size_t(i)];
            highest = std::max(highest, std::abs(y));
        }
    return float(highest);
}

Frames sineFixture(double rate)
{
    Frames data(size_t(rate * .075));
    for (size_t i = 0; i < data.size(); ++i)
    {
        double taper = std::min(1., std::min(double(i), double(data.size() - 1 - i)) / (rate * .010));
        float x = float(taper * 1.25 * std::sin(MathConstants<double>::twoPi * (double(i) * .25 + .125)));
        data[i] = {x, -.371f * x};
    }
    return data;
}
Frames burstFixture(double rate)
{
    Frames data(size_t(rate * .085));
    uint32_t word = 0x28ac14fdu;
    float previous = 0;
    for (size_t i = 0; i < data.size(); ++i)
    {
        word = word * 1664525u + 1013904223u;
        const float noise = float(double(word) / 4294967295. * 2. - 1.);
        const double t = i / rate;
        const bool burst = t > .011 && t < .029 || t > .043 && t < .061;
        const float s = burst ? float(1.08 * std::sin(2. * MathConstants<double>::pi * .4375 * double(i)) +
                                      .5 * previous + .28 * noise)
                              : .12f * noise;
        previous = noise;
        data[i] = {s, -.371f * s};
    }
    data[data.size() / 2] = {3.4f, -1.2614f};
    return data;
}
void same(const Frames &a, const Frames &b, int count, float tolerance, const char *reason)
{
    for (int i = 0; i < count; ++i)
        for (int c = 0; c < 2; ++c)
            if (std::abs(a[size_t(i)][size_t(c)] - b[size_t(i)][size_t(c)]) > tolerance)
                verify(false, reason);
}

void checkDifference()
{
    const float pad = Decibels::decibelsToGain(-12.f);
    for (bool truePeak : {false, true})
    {
        auto normal = devices::makeBeacon();
        auto cue = devices::makeBeacon();
        for (auto *unit : {normal.get(), cue.get()})
        {
            set(*unit, "truePeak", truePeak ? 1.f : 0.f);
            set(*unit, "drive", 8.f);
            prepare(*unit, 48000.);
            verify(unit->getParameters().size() == 11 && unit->getNumPrograms() == 1,
                   "Difference was exposed as a saved parameter or program");
        }
        verify(devices::setBeaconDifference(*cue, true), "Difference is unavailable on Beacon");
        const auto input = sineFixture(48000.);
        const auto limited = run(*normal, input);
        const auto removed = run(*cue, input);
        const auto drive = Decibels::decibelsToGain(get(*cue, "drive"));
        float strongest = 0.f;
        for (size_t i = 0; i < input.size(); ++i)
            for (size_t ch = 0; ch < 2; ++ch)
            {
                const auto expected = (input[i][ch]*drive-limited[i][ch])*(pad/drive);
                verify(std::abs(removed[i][ch]-expected) < 3.e-7f, "Difference was not aligned to the driven dry");
                strongest = std::max(strongest, std::abs(removed[i][ch]));
            }
        verify(strongest > .11f, "Driven transient did not produce an audible difference");
        devices::BeaconMeters programme, audition;
        devices::readBeaconMeters(*normal, programme);
        devices::readBeaconMeters(*cue, audition);
        verify(audition.auditioningDifference && !programme.auditioningDifference &&
               programme.heldTruePeakDb == audition.heldTruePeakDb,
               "Difference branch altered the limiter's true-peak metering");
        cue->reset();
        same(removed, run(*cue,input,false,false), int(input.size()), 0.f,
             "Difference changed with block partition");

        auto quiet = input;
        for (auto &frame : quiet)
            for (auto &sample : frame) sample *= .008f;
        cue->reset();
        const auto quietDelta = run(*cue, quiet, false, true, 1200, 24.f);
        for (const auto &frame : quietDelta)
            verify(frame[0] == 0.f && frame[1] == 0.f, "Drive automation alone leaked into the audition");

        cue->reset();
        same(input, run(*cue,input,true), int(input.size()), 0.f, "Difference changed host bypass dry");
        set(*cue, "drive", 8.f);
        cue->setNonRealtime(true);
        cue->reset();
        same(limited, run(*cue,input), int(input.size()), 0.f, "Offline render printed the audition signal");
        devices::readBeaconMeters(*cue, audition);
        verify(!audition.auditioningDifference, "Offline peak meters reported live Difference");

        cue->setNonRealtime(false);
        MemoryBlock savedWithCue, savedWithoutCue;
        cue->getStateInformation(savedWithCue);
        devices::setBeaconDifference(*cue,false);
        cue->getStateInformation(savedWithoutCue);
        verify(savedWithCue == savedWithoutCue, "Difference leaked into saved state");
        devices::setBeaconDifference(*cue,true);
        cue->setStateInformation(savedWithCue.getData(),int(savedWithCue.getSize()));
        cue->reset();
        same(limited, run(*cue,input), int(input.size()), 0.f, "State recall kept the monitor armed");
    }

    auto cue = devices::makeBeacon();
    set(*cue,"drive",6.f);
    set(*cue,"ceiling",-3.f);
    prepare(*cue,48000.);
    MidiBuffer midi;
    const auto block = [&](int frames,bool bypass)
    {
        AudioBuffer<float> out(3,frames);
        for (int i = 0; i < frames; ++i)
        {
            out.setSample(0,i,.8f);
            out.setSample(1,i,-.3f);
            out.setSample(2,i,.19f);
        }
        if (bypass) cue->processBlockBypassed(out,midi);
        else cue->processBlock(out,midi);
        for (int i = 0; i < frames; ++i)
            verify(out.getSample(2,i) == .19f, "Difference changed a channel outside Beacon's main output");
        return out;
    };
    const auto normal = block(1200,false);
    devices::setBeaconDifference(*cue,true);
    const auto fading = block(1200,false);
    const auto previous = normal.getSample(0,1199);
    verify(std::abs(fading.getSample(0,0)-previous) < .0002f &&
           fading.getSample(0,1199) < .2f,"Difference engaged with a hard step or never completed");
    for (int i = 1; i < 1200; ++i)
        verify(std::abs(fading.getSample(0,i)-fading.getSample(0,i-1)) < .006f, "Difference fade clicked");
    const auto bypass = block(1200,true);
    verify(std::abs(bypass.getSample(0,0)-fading.getSample(0,1199)) < .0002f &&
           bypass.getSample(0,cue->getLatencySamples()) == .8f &&
           bypass.getSample(1,cue->getLatencySamples()) == -.3f,
           "Host bypass did not exit Difference before the first delayed dry frame");
    block(1200,false);
    cue->setNonRealtime(true);
    verify(block(1200,false).getSample(0,0) == previous,"An active realtime cue leaked into an offline block");

    cue->setNonRealtime(false);
    cue->reset();
    Frames extreme(1800, {6.0f,-2.25f});
    const auto guarded = run(*cue,extreme);
    verify(std::abs(guarded[600][0] - Decibels::decibelsToGain(-9.f)) < 3.e-7f &&
           std::abs(guarded[600][1] + guarded[600][0]*.375f) < 3.e-7f,
           "Monitor safety guard failed or moved the image");

    auto layout = cue->getBusesLayout();
    layout.inputBuses.set(0, AudioChannelSet::mono());
    layout.outputBuses.set(0, AudioChannelSet::mono());
    verify(cue->setBusesLayout(layout), "Beacon Difference rejected a mono insert");
    prepare(*cue,48000.);
    AudioBuffer<float> mono(1,1200);
    for (int i = 0; i < mono.getNumSamples(); ++i) mono.setSample(0,i,.8f);
    cue->processBlock(mono,midi);
    verify(mono.getMagnitude(0, 0, cue->getLatencySamples()) == 0.f &&
           std::abs(mono.getSample(0,1199)-fading.getSample(0,1199)) < 1.e-6f,
           "Mono audition was not aligned to the same processed frames");
}
Frames matchFixture(double rate)
{
    Frames audio(size_t(rate * 3.5));
    for (size_t i = 0; i < audio.size(); ++i)
    {
        const auto beat = std::fmod(i / rate, .5);
        const auto tone = [beat](double hz) { return std::sin(MathConstants<double>::twoPi * hz * beat); };
        const auto kick = .67 * std::exp(-32. * beat) * tone(54.);
        const auto bass = (.12 + .16 * std::exp(-8. * std::abs(beat - .25))) *
                          (.8 * tone(64.) + .27 * tone(128.) + .12 * tone(256.));
        const auto edge = .048 * std::exp(-18. * beat) * tone(1112.);
        audio[i] = {float(kick + bass + edge), float(kick + bass * .86 - edge)};
    }
    return audio;
}

double matchEnergy(const Frames& signal, double rate)
{
    // Independent direct-form-I evaluation of the K-weighting coefficients.
    struct Biquad
    {
        double b0, b1, b2, a1, a2;
        double x1 = 0., x2 = 0., y1 = 0., y2 = 0.;
        double push(double x)
        {
            const auto y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            return y;
        }
    };
    double sum = 0.;
    for (size_t ch = 0; ch < 2; ++ch)
    {
        Biquad shelf{}, highpass{};
        metering::designKWeighting(shelf, highpass, rate);
        for (size_t i = 0; i < signal.size(); ++i)
        {
            const auto x = highpass.push(shelf.push(signal[i][ch]));
            if (i >= size_t(rate * .5) && i < size_t(rate * 3.))
                sum += x * x;
        }
    }
    return sum;
}

void checkMatchedAudition()
{
    using namespace devices;
    struct PlayHead : AudioPlayHead
    {
        bool playing = true;
        Optional<PositionInfo> getPosition() const override
        {
            PositionInfo position;
            position.setIsPlaying(playing);
            return position;
        }
    };
    for (const auto rate : {48000., 96000.})
    {
        auto original = makeBeacon(), cue = makeBeacon();
        for (auto* unit : {original.get(), cue.get()})
        {
            set(*unit, "truePeak", 1.f);
            set(*unit, "drive", 11.f);
            prepare(*unit, rate);
        }
        PlayHead playHead;
        cue->setPlayHead(&playHead);
        const auto audio = matchFixture(rate);
        BeaconMatch match;
        MemoryBlock saved, listening;
        cue->getStateInformation(saved);
        verify(!setBeaconMonitor(*cue, BeaconMonitor::input), "matched Input was available before measuring");
        verify(captureBeaconMatch(*cue), "matched measurement could not be armed");
        const Frames silence(600);
        run(*cue, silence);
        run(*original, silence);
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::waiting,
               "capture counted initial silence");
        const auto normal = run(*original, audio);
        same(normal, run(*cue, audio), int(audio.size()), 0.f, "measurement changed normal limiter output");
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::ready &&
               match.monitor == BeaconMonitor::output && match.inputTrimDb <= 0.f && match.limitedTrimDb < -3.f,
               "capture did not freeze a safe, meaningful level match");

        verify(setBeaconMonitor(*cue, BeaconMonitor::input), "matched Input was unavailable after measuring");
        const auto heardInput = run(*cue, audio);
        run(*original, audio);
        verify(setBeaconMonitor(*cue, BeaconMonitor::limited), "matched Limited was unavailable after measuring");
        const auto heardLimited = run(*cue, audio);
        const auto expectedLimiter = run(*original, audio);
        const auto dryGain = Decibels::decibelsToGain(match.inputTrimDb);
        const auto wetGain = Decibels::decibelsToGain(match.limitedTrimDb);
        double changeEnergy = 0.;
        float peak = 0.f;
        for (size_t i = size_t(rate * .5); i < audio.size(); ++i)
            for (size_t ch = 0; ch < 2; ++ch)
            {
                verify(std::abs(heardInput[i][ch] - audio[i][ch] * dryGain) <= 2.e-7f &&
                       std::abs(heardLimited[i][ch] - expectedLimiter[i][ch] * wetGain) <= 2.e-7f,
                       "matched monitor changed channel balance, timing or limiter envelope");
                const auto delta = heardInput[i][ch] - heardLimited[i][ch];
                changeEnergy += double(delta) * delta;
                peak = std::max({peak, std::abs(heardInput[i][ch]), std::abs(heardLimited[i][ch])});
            }
        const auto differenceDb = 10. * std::log10(matchEnergy(heardLimited, rate) / matchEnergy(heardInput, rate));
        verify(std::abs(differenceDb) < .12 && peak <= .502f && changeEnergy > 10.,
               "the matched passage obscured the processing, missed the level or exceeded monitor headroom (" +
               String(differenceDb, 4) + " dB)");
        cue->getStateInformation(listening);
        verify(listening == saved, "matched audition leaked into saved state");

        cue->setNonRealtime(true);
        original->setNonRealtime(true);
        same(run(*original, audio), run(*cue, audio), int(audio.size()), 0.f,
             "offline render printed matched audition");
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::idle && !captureBeaconMatch(*cue),
               "offline processing retained or armed the monitor");
        cue->setNonRealtime(false);
        verify(captureBeaconMatch(*cue), "could not remeasure after offline processing");
        run(*cue, audio);
        verify(setBeaconMonitor(*cue, BeaconMonitor::input), "could not select Input for bypass check");
        same(audio, run(*cue, audio, true), int(audio.size()), 0.f, "matched monitor entered host bypass");
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::idle,
               "bypass retained the monitor");

        captureBeaconMatch(*cue);
        run(*cue, audio);
        verify(setBeaconMonitor(*cue, BeaconMonitor::limited), "could not remeasure after bypass");
        playHead.playing = false;
        run(*cue, silence);
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::idle,
               "stop retained the matched monitor");
        playHead.playing = true;
        captureBeaconMatch(*cue);
        run(*cue, audio);
        verify(setBeaconMonitor(*cue, BeaconMonitor::limited), "could not remeasure after resuming");

        std::unique_ptr<AudioProcessorEditor> editor(cue->createEditorIfNeeded());
        const auto button = [&](const String& title) -> TextButton&
        {
            for (auto* child : editor->getChildren())
                if (child->getTitle() == title)
                    if (auto* found = dynamic_cast<TextButton*>(child)) return *found;
            throw std::runtime_error("Missing matched audition control " + title.toStdString());
        };
        auto& input = button("Matched input");
        auto& limited = button("Matched limiter");
        auto& output = button("Normal limiter output");
        verify(input.isEnabled() && limited.isEnabled() && limited.getToggleState() && !output.getToggleState(),
               "ready editor did not show the active Limited choice");
        set(*cue, "drive", 8.f);
        run(*cue, silence);
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::changed &&
               match.monitor == BeaconMonitor::output && !setBeaconMonitor(*cue, BeaconMonitor::input),
               "changed limiter settings kept a stale active match");
        output.onClick();
        verify(!input.isEnabled() && !limited.isEnabled() && output.getToggleState(),
               "editor retained stale match choices after settings changed");
        button("Measure matched passage").onClick();
        run(*cue, audio);
        input.onClick();
        verify(readBeaconMatch(*cue, match) && match.monitor == BeaconMonitor::input,
               "editor Input did not engage the matched path");
        cue->setStateInformation(saved.getData(), int(saved.getSize()));
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::idle &&
               match.monitor == BeaconMonitor::output, "state recall kept the monitor armed");
        output.onClick();
        verify(!input.isEnabled() && !limited.isEnabled() && output.getToggleState(),
               "state recall kept matching active in the editor");
        captureBeaconMatch(*cue);
        auto weak = Frames(size_t(rate * 3.2));
        weak[0] = {.001f, -.001f};
        run(*cue, weak);
        verify(readBeaconMatch(*cue, match) && match.status == BeaconMatchStatus::weak,
               "a weak transient falsely produced a usable match");
        cue->setPlayHead(nullptr);
    }
}

void checkMatchedAuditionHeadroom()
{
    using namespace devices;
    constexpr double rate = 48000.;
    auto limiter = makeBeacon();
    set(*limiter, "truePeak", 1.f);
    set(*limiter, "drive", 3.f);
    prepare(*limiter, rate);
    auto capture = matchFixture(rate);
    for (auto& frame : capture)
        for (auto& sample : frame) sample *= .1f;
    verify(captureBeaconMatch(*limiter), "unable to measure the quiet passage");
    run(*limiter, capture);
    Frames following(size_t(.22 * rate));
    for (size_t i = 2048; i < following.size(); ++i)
    {
        const auto wave = float(2.6 * std::sin(MathConstants<double>::twoPi * 61. * double(i) / rate));
        following[i] = {wave, -.64f * wave};
    }
    for (auto mode : {BeaconMonitor::input, BeaconMonitor::limited})
    {
        verify(setBeaconMonitor(*limiter, mode), "quiet capture lost its matched audition");
        const auto monitor = run(*limiter, following);
        float maximum = 0.f;
        for (const auto& frame : monitor) maximum = std::max({maximum, std::abs(frame[0]), std::abs(frame[1])});
        verify(maximum > .08f && maximum <= .501188f, "a louder passage escaped the shared audition headroom");
    }
    verify(setBeaconMonitor(*limiter, BeaconMonitor::output), "could not restore ordinary limiter output");
    const auto normal = run(*limiter, following);
    verify(std::any_of(normal.begin(), normal.end(), [](const auto& frame) { return std::abs(frame[0]) > .7f; }),
           "the audition pad leaked into ordinary limiter playback");
}
void checkReleaseSync()
{
    struct Tempo final : AudioPlayHead
    {
        Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm(bpm);
            info.setIsPlaying(true);
            return info;
        }
        Optional<double> bpm;
    } host;
    constexpr double rate = 48000.;
    constexpr int change = 21463;
    Frames score(int(rate), std::array<float, 2>{});
    for (size_t frame = 0; frame < score.size(); ++frame)
    {
        const auto t = frame / rate;
        const auto pulse = t - .25 * std::floor(t * 4.);
        const auto kick = 1.42 * std::exp(-pulse * 56.) *
                          std::sin(MathConstants<double>::twoPi * (45. * pulse + .8 * (1. - std::exp(-90. * pulse))));
        const auto tone = .16 * std::sin(MathConstants<double>::twoPi * 57. * t);
        const auto sample = float(kick + tone);
        score[frame] = {sample, -.65f * sample};
    }
    auto limiter = devices::makeBeacon();
    auto& control = parameter(*limiter, "releaseSync");
    auto* choice = dynamic_cast<AudioParameterChoice*>(&control);
    verify(choice && limiter->getParameters()[10] == choice && choice->getVersionHint() == 6 &&
               control.isAutomatable() && control.getDefaultValue() == 0.f && choice->getCurrentChoiceName() == "Off" &&
               choice->choices[4] == "1/16", "Release sync changed the host layout or Off default");
    const int frames = int(score.size());
    set(*limiter, "drive", 3.f);
    set(*limiter, "truePeak", 1.f);
    set(*limiter, "hold", 0.f);
    limiter->setPlayHead(&host);
    prepare(*limiter, rate);
    const int latency = limiter->getLatencySamples();
    auto play = [&](float sync, float ms, Optional<double> bpm,
                    bool mixedTempo = false, bool variable = true, bool bypass = false)
    {
        set(*limiter, "releaseSync", sync);
        set(*limiter, "release", ms);
        host.bpm = bpm;
        limiter->reset();
        return run(*limiter, score, bypass, variable, mixedTempo ? change : -1, sync > 0.f ? sync : 100.f,
                   sync > 0.f ? "releaseSync" : "release", [&](int frame) {
            if (mixedTempo && frame >= change) host.bpm = 150.;
        });
    };
    for (float mode : {0.f, 1.f})
    {
        set(*limiter, "releaseMode", mode);
        const auto manual = play(0.f, 120.f, 125.);
        const auto synced = play(4.f, 28.f, 125.);
        same(manual, synced, frames, 0.f, "Tempo 125 did not set a 120 ms sixteenth-note release");
        same(play(0.f, 100.f, 150.), play(4.f, 28.f, 150.), frames, 0.f,
             "Tempo 150 did not set a 100 ms sixteenth-note release");
        const auto tempoChange = play(4.f, 28.f, 125., true);
        same(tempoChange, play(0.f, 120.f, 125., true), frames, 0.f,
             "A host tempo change did not update the synced release");
        same(tempoChange, play(4.f, 28.f, 125., true, false), frames, 0.f,
             "A host tempo change depended on callback partition");
        verify(tempoChange != manual && Decibels::gainToDecibels(referencePeak(tempoChange)) <= -.98f &&
                   limiter->getLatencySamples() == latency, "Release sync failed to alter recovery within the true peak bound");
    }
    verify(play(8.f, 28.f, 40.) != play(0.f, 1200.f, 40.),
           "A slow synced quarter note was capped by the manual release range");
    const auto fallback = play(0.f, 28.f, {});
    for (Optional<double> invalid : {Optional<double>{}, Optional<double>{0.}, Optional<double>{-80.},
                                     Optional<double>{std::numeric_limits<double>::quiet_NaN()}})
        same(fallback, play(4.f, 28.f, invalid), frames, 0.f, "Missing or invalid tempo did not use manual release");
    limiter->setPlayHead(nullptr);
    same(fallback, play(4.f, 28.f, 125.), frames, 0.f, "Missing playhead did not use manual release");
    limiter->setPlayHead(&host);
    same(score, play(4.f, 28.f, 125., false, true, true), frames, 0.f, "Release sync touched compensated bypass");
    const auto synced = play(4.f, 28.f, 125.);
    MemoryBlock saved;
    limiter->getStateInformation(saved);
    auto restored = devices::makeBeacon();
    restored->setPlayHead(&host);
    restored->setStateInformation(saved.getData(), int(saved.getSize()));
    prepare(*restored, rate);
    same(synced, run(*restored, score), frames, 0.f, "Synced release did not recall");
    auto legacy = ValueTree::fromXml(*AudioProcessor::getXmlFromBinary(saved.getData(), int(saved.getSize())));
    legacy.removeChild(legacy.getChildWithProperty("id", "releaseSync"), nullptr);
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), saved);
    restored->setStateInformation(saved.getData(), int(saved.getSize()));
    restored->reset();
    same(fallback, run(*restored, score), frames, 0.f, "An older state inherited Release sync");
    set(*limiter, "truePeak", 0.f);
    same(play(0.f, 28.f, 125.), play(4.f, 28.f, 125.), frames, 0.f, "Release sync touched legacy Sample Peak");
}
} // namespace

void checkBeacon()
{
    for (double rate : {44100., 48000., 96000.})
    {
        auto unit = devices::makeBeacon();
        auto &control = parameter(*unit, "bassRecovery");
        verify(unit->getParameters()[9] == &control && control.getVersionHint() == 5 &&
                   control.isAutomatable() && get(*unit, "bassRecovery") == 0.f,
               "Bass recovery must append with an exact Off default");
        set(*unit, "truePeak", 1.f);
        set(*unit, "releaseMode", 1.f);
        set(*unit, "release", 16.f);
        set(*unit, "hold", 0.f);
        prepare(*unit, rate);
        const auto tone = [rate](double frequency) {
            Frames input(size_t(std::round(.32 * rate)));
            for (size_t i = 0; i < input.size(); ++i)
            {
                const auto t = i / rate;
                const auto edge = std::min({1., t / .007, (.32 - t) / .007});
                const auto x = float(1.45 * edge * std::sin(MathConstants<double>::twoPi * frequency * t));
                input[i] = {x, -.37f * x};
            }
            return input;
        };
        const auto low = tone(40.), high = tone(1700.);
        const auto play = [&](const Frames& input, float setting, bool variable = true, bool bypass = false) {
            set(*unit, "bassRecovery", setting);
            unit->reset();
            return run(*unit, input, bypass, variable);
        };
        const auto harmonics = [rate](const Frames& signal) {
            auto magnitude = [&](double frequency) {
                double real = 0., imaginary = 0.;
                for (int i = int(.09 * rate); i < int(.29 * rate); ++i)
                {
                    const auto angle = MathConstants<double>::twoPi * frequency * i / rate;
                    real += signal[size_t(i)][0] * std::cos(angle);
                    imaginary += signal[size_t(i)][0] * std::sin(angle);
                }
                return std::hypot(real, imaginary);
            };
            return std::hypot(magnitude(120.), magnitude(200.)) / magnitude(40.);
        };
        const auto broadband = play(low, 0.f), bass = play(low, 100.f);
        const auto ordinaryDistortion = harmonics(broadband), guardedDistortion = harmonics(bass);
        verify(guardedDistortion < .75 * ordinaryDistortion,
               "Bass recovery did not smooth the gain within the 40 Hz cycle: " +
                   String(ordinaryDistortion, 6) + " / " + String(guardedDistortion, 6));
        for (const auto& frame : bass)
            verify(std::abs(frame[1] + .37f * frame[0]) < 2.e-6f,
                   "Bass recovery decoupled the linked stereo gain");
        verify(Decibels::gainToDecibels(referencePeak(bass)) <= -.98f,
               "Bass recovery exceeded the reconstructed ceiling");
        same(play(high, 0.f), play(high, 100.f), int(high.size()), 0.f,
             "Bass recovery affected high-only program");
        same(bass, play(low, 100.f, false), int(low.size()), 0.f,
             "Bass recovery changed with callback length");
        same(low, play(low, 100.f, true, true), int(low.size()), 0.f,
             "Bass recovery changed compensated bypass");
        MemoryBlock state;
        unit->getStateInformation(state);
        auto restored = devices::makeBeacon();
        restored->setStateInformation(state.getData(), int(state.getSize()));
        prepare(*restored, rate);
        same(bass, run(*restored, low), int(low.size()), 0.f, "Bass recovery did not recall exactly");
        auto automate = [&](bool variable) {
            set(*unit, "bassRecovery", 0.f);
            unit->reset();
            return run(*unit, low, false, variable, int(rate * .103), 100.f, "bassRecovery");
        };
        const auto automated = automate(true);
        same(automated, automate(false), int(low.size()), 0.f, "Bass recovery automation varied by host buffer");
        verify(Decibels::gainToDecibels(referencePeak(automated)) <= -.98f,
               "Automated Bass recovery changed the reconstructed ceiling");
        set(*unit, "releaseMode", 0.f);
        same(play(low, 0.f), play(low, 100.f), int(low.size()), 0.f, "Bass recovery changed Fixed True Peak");
        set(*unit, "truePeak", 0.f);
        set(*unit, "releaseMode", 1.f);
        same(play(low, 0.f), play(low, 100.f), int(low.size()), 0.f, "Bass recovery changed legacy Sample Peak");
    }
    checkDifference();
    checkMatchedAudition();
    checkMatchedAuditionHeadroom();
    checkReleaseSync();
    for (const double rate : {48000., 96000.})
    {
        auto p = devices::makeBeacon();
        prepare(*p, rate);
        const auto delay = p->getLatencySamples();
        const auto frame = [rate](double seconds) { return int(std::lround(rate * seconds)); };
        const auto energy = [&](const Frames& audio, double start, double end)
        {
            double sum = 0.;
            for (auto i = frame(start); i < frame(end); ++i)
                sum += double(audio[size_t(i)][0]) * audio[size_t(i)][0];
            return sum;
        };
        set(*p, "truePeak", 1.f);
        set(*p, "release", 100.f);
        set(*p, "hold", 0.f);
        verify(p->getParameters()[6] == &parameter(*p, "releaseMode") && get(*p, "releaseMode") == 0.f,
               "Adaptive didn't append with a Fixed default");

        auto fixture = [&](double end, float level) {
            Frames input(size_t(frame(end + .12)));
            for (int i = 0; i < int(input.size()); ++i)
            {
                const auto t = i / rate;
                const auto edge = std::min({1., (t - .017) / .001, (end - t) / .001});
                const auto envelope = .17f + float(std::max(0., edge)) * (level - .17f);
                const auto x = envelope * float(std::sin(MathConstants<double>::twoPi * t * 247.));
                input[size_t(i)] = {x, -.371f * x};
            }
            return input;
        };
        const auto shortPeak = fixture(.022, 1.29f);
        const auto sustain = fixture(.175, 2.2f);
        auto mode = [&](const Frames& input, bool adaptive, bool variable = true, bool bypass = false) {
            set(*p, "releaseMode", adaptive ? 1.f : 0.f);
            p->reset();
            return run(*p, input, bypass, variable);
        };
        const auto shortFixed = mode(shortPeak, false);
        const auto shortAdaptive = mode(shortPeak, true);
        const auto sustainedFixed = mode(sustain, false);
        const auto sustainedAdaptive = mode(sustain, true);
        const auto sparseRatio = energy(shortAdaptive, .044, .075) / energy(shortFixed, .044, .075);
        const auto steadyRatio = energy(sustainedAdaptive, .200, .260) / energy(sustainedFixed, .200, .260);
        verify(sparseRatio > 1.07, "Adaptive did not recover sooner after an isolated peak: " + String(sparseRatio, 6));
        verify(steadyRatio < .88, "Adaptive did not release more slowly after sustained reduction: " + String(steadyRatio, 6));
        for (const auto* audio : {&shortAdaptive, &sustainedAdaptive})
        {
            verify(Decibels::gainToDecibels(referencePeak(*audio)) <= -.98f,
                   "Adaptive release exceeded the reconstructed ceiling");
            for (const auto& x : *audio)
                verify(std::abs(x[1] + .371f * x[0]) < 2.e-6f, "Adaptive changed the stereo image");
        }
        same(sustainedAdaptive, mode(sustain, true, false), int(sustain.size()), 0.f,
             "Adaptive changed with host block size");
        same(sustain, mode(sustain, true, true, true), int(sustain.size()), 0.f,
             "Adaptive changed the compensated dry bypass");
        verify(p->getLatencySamples() == delay, "Adaptive changed the reported latency");

        auto automated = [&](bool variable) {
            set(*p, "releaseMode", 0.f);
            p->reset();
            return run(*p, sustain, false, variable, frame(.158), 1.f, "releaseMode");
        };
        const auto switched = automated(true);
        same(switched, automated(false), int(sustain.size()), 0.f,
             "Release mode automation changed with host block size");
        verify(Decibels::gainToDecibels(referencePeak(switched)) <= -.98f &&
                   energy(switched, .200, .260) < .90 * energy(sustainedFixed, .200, .260),
               "Release mode automation broke the ceiling or failed to engage");
        const auto nearNyquist = burstFixture(rate);
        verify(Decibels::gainToDecibels(referencePeak(mode(nearNyquist, true))) <= -.92f,
               "Adaptive exceeded the ceiling on an asymmetric high-frequency burst");
        MemoryBlock state;
        p->getStateInformation(state);
        auto restored = devices::makeBeacon();
        restored->setStateInformation(state.getData(), int(state.getSize()));
        prepare(*restored, rate);
        verify(get(*restored, "releaseMode") == 1.f, "Adaptive state did not recall");
        same(sustainedAdaptive, run(*restored, sustain), int(sustain.size()), 0.f, "Adaptive recall changed PCM");
        p->setCurrentProgram(0);
        verify(get(*p, "releaseMode") == 0.f, "Factory program unexpectedly retains Adaptive");
        same(mode(shortPeak, false), mode(shortPeak, true), int(shortPeak.size()), 0.f,
             "Adaptive affected the legacy Sample Peak path");

        const auto near = [](float a, float b) { return std::abs(a - b) < 1.e-4f; };
        auto &recovery = parameter(*p, "sustainRecovery");
        verify(p->getParameters()[7] == &recovery && recovery.isAutomatable() &&
                   near(recovery.getNormalisableRange().start, 1.1f) &&
                   near(recovery.getNormalisableRange().end, 4.5f) && near(get(*p, "sustainRecovery"), 2.6f),
               "Sustain recovery wasn't appended with the legacy Adaptive default and physical range");
        set(*p, "truePeak", 1.f);
        set(*p, "release", 100.f);
        set(*p, "hold", 0.f);
        set(*p, "sustainRecovery", 1.1f);
        const auto quick = mode(sustain, true);
        same(shortAdaptive, mode(shortPeak, true), int(shortPeak.size()), 0.f,
             "Short recovery changed the fast part of the Adaptive curve");
        set(*p, "sustainRecovery", 4.5f);
        const auto deep = mode(sustain, true);
        same(shortAdaptive, mode(shortPeak, true), int(shortPeak.size()), 0.f,
             "Long recovery changed the fast part of the Adaptive curve");
        const auto defaultTail = energy(sustainedAdaptive, .200, .260);
        verify(energy(quick, .200, .260) > 1.08 * defaultTail &&
                   energy(deep, .200, .260) < .93 * defaultTail,
               "Sustain recovery did not adjust the attenuation tail in both directions");
        same(sustainedFixed, mode(sustain, false), int(sustain.size()), 0.f,
             "Sustain recovery changed Fixed playback");
        same(sustain, mode(sustain, true, true, true), int(sustain.size()), 0.f,
             "Sustain recovery changed compensated dry bypass");

        auto recoverySweep = [&](bool variable) {
            set(*p, "sustainRecovery", 1.1f);
            p->reset();
            return run(*p, sustain, false, variable, frame(.151), 4.5f, "sustainRecovery");
        };
        const auto swept = recoverySweep(true);
        same(swept, recoverySweep(false), int(sustain.size()), 0.f,
             "Sustain recovery automation changed with host block size");
        verify(energy(swept, .200, .260) < .93 * defaultTail,
               "Sustain recovery automation did not reach sustained reduction");
        for (const auto* audio : {&quick, &deep, &swept})
        {
            verify(Decibels::gainToDecibels(referencePeak(*audio)) <= -.98f,
                   "Sustain recovery exceeded the reconstructed ceiling");
            for (const auto& x : *audio)
                verify(std::abs(x[1] + .371f * x[0]) < 2.e-6f, "Sustain recovery changed stereo balance");
        }
        p->getStateInformation(state);
        restored->setStateInformation(state.getData(), int(state.getSize()));
        restored->reset();
        verify(near(get(*restored, "sustainRecovery"), 4.5f), "Sustain recovery did not persist");
        same(deep, run(*restored, sustain), int(sustain.size()), 0.f, "Sustain recovery recall changed PCM");
        p->setCurrentProgram(0);
        verify(near(get(*p, "sustainRecovery"), 2.6f), "Factory Default retained the edited recovery");

        auto &transient = parameter(*p, "transientRecovery");
        verify(p->getParameters()[8] == &transient && transient.isAutomatable() &&
                   near(transient.getNormalisableRange().start, .15f) &&
                   near(transient.getNormalisableRange().end, .95f) && near(get(*p, "transientRecovery"), .35f),
               "Transient recovery did not append with the original minimum Adaptive release");
        set(*p, "truePeak", 1.f);
        set(*p, "release", 100.f);
        set(*p, "hold", 0.f);
        set(*p, "transientRecovery", .15f);
        const auto openTransient = mode(shortPeak, true);
        const auto sustainedOpen = mode(sustain, true);
        set(*p, "transientRecovery", .95f);
        const auto longTransient = mode(shortPeak, true);
        const auto sustainedLong = mode(sustain, true);
        const auto neutral = energy(shortAdaptive, .044, .075);
        const auto fastRatio = energy(openTransient, .044, .075) / neutral;
        const auto slowRatio = energy(longTransient, .044, .075) / neutral;
        verify(fastRatio > 1.025 && slowRatio < .93,
               "Transient recovery did not adjust isolated attenuation: " + String(fastRatio, 6) + ", " +
                   String(slowRatio, 6));
        for (auto i = frame(.195); i < frame(.265); ++i)
            verify(sustainedOpen[size_t(i)] == sustainedLong[size_t(i)] &&
                       sustainedLong[size_t(i)] == sustainedAdaptive[size_t(i)],
                   "Transient recovery changed release under sustained demand");
        same(shortFixed, mode(shortPeak, false), int(shortPeak.size()), 0.f,
             "Transient recovery changed Fixed playback");
        same(shortPeak, mode(shortPeak, true, true, true), int(shortPeak.size()), 0.f,
             "Transient recovery changed compensated dry bypass");

        auto transientSweep = [&](bool variable) {
            set(*p, "transientRecovery", .15f);
            p->reset();
            return run(*p, shortPeak, false, variable, frame(.025), .95f, "transientRecovery");
        };
        const auto adjusted = transientSweep(true);
        same(adjusted, transientSweep(false), int(shortPeak.size()), 0.f,
             "Transient recovery automation changed with host block size");
        verify(energy(adjusted, .044, .075) < .95 * energy(openTransient, .044, .075),
               "Transient recovery automation did not change the isolated tail");
        for (const auto* audio : {&openTransient, &longTransient, &adjusted})
        {
            for (const auto& x : *audio)
                verify(std::abs(x[1] + .371f * x[0]) < 2.e-6f, "Transient recovery changed stereo balance");
            verify(Decibels::gainToDecibels(referencePeak(*audio)) <= -.98f,
                   "Transient recovery exceeded the reconstructed ceiling");
        }
        verify(p->getLatencySamples() == delay, "Transient recovery changed reported latency");

        p->getStateInformation(state);
        restored->setStateInformation(state.getData(), int(state.getSize()));
        restored->reset();
        verify(near(get(*restored, "transientRecovery"), .95f), "Transient recovery did not persist");
        same(longTransient, run(*restored, shortPeak), int(shortPeak.size()), 0.f, "Transient recovery recall changed PCM");
        set(*p, "truePeak", 0.f);
        same(mode(shortPeak, true), mode(shortPeak, false), int(shortPeak.size()), 0.f,
             "Transient recovery changed the legacy Sample Peak path");
        p->setCurrentProgram(0);
        verify(near(get(*p, "transientRecovery"), .35f), "Factory Default retained the edited transient recovery");
    }
    for (double rate : {44100., 48000., 96000.})
    {
        auto beacon = devices::makeBeacon();
        prepare(*beacon, rate);
        const int delay = beacon->getLatencySamples();
        verify(delay > int(rate * .003) && delay < int(rate * .012),
               "lookahead latency outside the expected range");
        auto sine = sineFixture(rate);
        auto legacy = run(*beacon, sine);
        const auto originalTp = Decibels::gainToDecibels(referencePeak(legacy));
        verify(originalTp > 1.75f, "test tone must pass the sample limiter yet exceed 0 dBTP");
        devices::BeaconMeters meters;
        verify(devices::readBeaconMeters(*beacon, meters), "output meters missing");
        verify(std::abs(meters.heldTruePeakDb[0] - originalTp) < .12f, "legacy output TP meter mismatch");

        set(*beacon, "truePeak", 1);
        beacon->reset();
        const auto protectedTone = run(*beacon, sine);
        const auto newTp = Decibels::gainToDecibels(referencePeak(protectedTone));
        verify(newTp <= -.98f && newTp > -1.55f,
               "intersample ceiling or unexpected excess attenuation: " + String(newTp, 3));
        devices::readBeaconMeters(*beacon, meters);
        verify(std::abs(meters.heldTruePeakDb[0] - newTp) < .12f, "true output meter mismatch");
        verify(beacon->getLatencySamples() == delay, "mode changed reported latency");
        for (const auto &frame : protectedTone)
            verify(std::abs(frame[1] + .371f * frame[0]) < 2.e-6f, "stereo image moved");
        auto burst = burstFixture(rate);
        beacon->reset();
        auto compressed = run(*beacon, burst);
        const auto burstTp = Decibels::gainToDecibels(referencePeak(compressed));
        verify(burstTp <= -.92f, "burst or isolated transient exceeded true peak: " + String(burstTp, 3));
        beacon->reset();
        same(compressed, run(*beacon, burst, false, false), int(burst.size()), 1.e-6f,
             "host block size changed processing");

        auto quiet = sine;
        for (auto &frame : quiet)
            for (auto &x : frame)
                x *= .12f;
        beacon->reset();
        same(quiet, run(*beacon, quiet), int(quiet.size()), 1.e-7f, "quiet program changed");
        set(*beacon, "drive", 18);
        beacon->reset();
        same(burst, run(*beacon, burst, true), int(burst.size()), 0.f,
             "bypass did not pass latency-aligned dry signal");
    }

    // EBU Tech 3341 Table 1, synthesized tone cases 15–19 (the specified
    // upper/lower tolerance is +0.2/-0.4 dB). Measure the dry output tap.
    {
        auto unit = devices::makeBeacon();
        prepare(*unit, 48000.);
        struct Tone
        {
            double fraction, phase, amplitude;
        };
        for (const auto &tone : std::array<Tone, 5>{
                 {{.25, 0, .5}, {.25, 45, .5}, {1. / 6., 60, .5}, {.125, 67.5, .5}, {.25, 45, 1.41}}})
        {
            Frames audio(3600);
            for (size_t i = 0; i < audio.size(); ++i)
            {
                const double fade = std::min(1., std::min(double(i), double(audio.size() - 1 - i)) / 480.);
                audio[i][0] = audio[i][1] =
                    float(fade * tone.amplitude *
                          std::sin(MathConstants<double>::twoPi * (tone.fraction * i + tone.phase / 360.)));
            }
            unit->reset();
            run(*unit, audio, true);
            devices::BeaconMeters m;
            devices::readBeaconMeters(*unit, m);
            const auto difference = m.heldTruePeakDb[0] - Decibels::gainToDecibels(float(tone.amplitude));
            verify(difference >= -.4f && difference <= .2f, "EBU tone meter tolerance");
        }
        set(*unit, "truePeak", 1.f);
        set(*unit, "margin", 0.f);
        Frames nearNyquist(2200);
        for (size_t i = 0; i < nearNyquist.size(); ++i)
        {
            double fade = std::min(1., std::min(double(i), double(nearNyquist.size() - 1 - i)) / 128.);
            nearNyquist[i][0] = nearNyquist[i][1] =
                float(1.26 * fade * std::sin(MathConstants<double>::twoPi * (.475 * i + .138)));
        }
        unit->reset();
        auto output = run(*unit, nearNyquist);
        verify(Decibels::gainToDecibels(referencePeak(output)) <= -.99f, "minimum inter-phase headroom");
    }

    {
        auto unit = devices::makeBeacon();
        set(*unit, "truePeak", 1.f);
        prepare(*unit, 48000.);
        Frames audio(4200);
        for (size_t i = 0; i < audio.size(); ++i)
        {
            const double fade = std::min(1., std::min(i, audio.size() - 1 - i) / 64.);
            audio[i][0] = float(1.38 * fade * std::sin(MathConstants<double>::twoPi * (.492 * i + .138)));
            audio[i][1] = .47f * audio[i][0];
        }
        const auto automated = run(*unit, audio, false, true, 2032, 12.f);
        const auto peak = Decibels::gainToDecibels(referencePeak(automated));
        verify(peak <= -.98f, "drive automation exceeded the true-peak ceiling: " + String(peak, 4));
        set(*unit, "drive", 0.f);
        unit->reset();
        same(automated, run(*unit, audio, false, false, 2032, 12.f), int(audio.size()), 1.e-6f,
             "automated drive changed with host block size");

        // At the edge of the base-rate band, a short reconstruction misses
        // the overshoot around this full-range Drive change.
        for (size_t i = 0; i < audio.size(); ++i)
        {
            const double fade = std::min(1., std::min(i, audio.size() - 1 - i) / 64.);
            audio[i][0] = float(1.38 * fade * std::sin(MathConstants<double>::twoPi * (.496 * i + .272)));
            audio[i][1] = .47f * audio[i][0];
        }
        for (float margin : {.15f, 0.f})
        {
            set(*unit, "margin", margin);
            set(*unit, "drive", -12.f);
            set(*unit, "release", 40.f);
            unit->reset();
            const auto edge = run(*unit, audio, false, true, 2032, 24.f);
            const auto edgePeak = Decibels::gainToDecibels(referencePeak(edge));
            verify(edgePeak <= -.99f, "band-edge drive step exceeded the true-peak ceiling: " + String(edgePeak, 4));
            set(*unit, "drive", -12.f);
            unit->reset();
            same(edge, run(*unit, audio, false, false, 2032, 24.f), int(audio.size()), 0.f,
                 "band-edge protection changed with host block size");
        }

        auto beforePrepare = devices::makeBeacon();
        set(*beforePrepare, "truePeak", 1.f);
        set(*beforePrepare, "drive", 12.f);
        prepare(*beforePrepare, 48000.);
        auto afterPrepare = devices::makeBeacon();
        prepare(*afterPrepare, 48000.);
        set(*afterPrepare, "truePeak", 1.f);
        set(*afterPrepare, "drive", 12.f);
        same(run(*beforePrepare, audio), run(*afterPrepare, audio), int(audio.size()), 0.f,
             "initially loaded drive must not ramp");
    }

    {
        auto unit = devices::makeBeacon();
        prepare(*unit, 48000.);
        set(*unit, "truePeak", 1.f);
        set(*unit, "release", 10.f);
        Frames passage(8400);
        for (size_t i = 0; i < passage.size(); ++i)
        {
            const float level = i < 1200 ? 2.5f : .12f;
            passage[i][0] = passage[i][1] = level;
        }
        set(*unit, "hold", 0);
        unit->reset();
        const auto brief = run(*unit, passage);
        set(*unit, "hold", 120);
        unit->reset();
        const auto held = run(*unit, passage);
        verify(brief[4100][0] > 1.85f * held[4100][0], "hold does not retain linked reduction after transients");
        set(*unit, "margin", 1.f);
        MemoryBlock preset;
        unit->getStateInformation(preset);
        auto restored = devices::makeBeacon();
        restored->setStateInformation(preset.getData(), int(preset.getSize()));
        prepare(*restored, 48000.);
        verify(get(*restored, "truePeak") == 1.f && get(*restored, "hold") == 120.f &&
                   get(*restored, "margin") == 1.f,
               "mastering-mode state not restored");
        const auto tone = sineFixture(48000.);
        auto conservative = run(*restored, tone);
        set(*restored, "margin", 0.f);
        restored->reset();
        const auto tight = run(*restored, tone);
        const auto difference = Decibels::gainToDecibels(referencePeak(conservative) / referencePeak(tight));
        verify(std::abs(difference + 1.f) < .012f, "safety margin does not correspond to its dB control");
    }

    auto p = devices::makeBeacon();
    prepare(*p, 48000.);
    set(*p, "truePeak", 1);
    set(*p, "margin", .8f);
    set(*p, "hold", 80);
    set(*p, "releaseMode", 1);
    set(*p, "sustainRecovery", 4.5f);
    set(*p, "transientRecovery", .95f);
    ValueTree old("BeaconLimiter");
    for (auto item :
         std::array<std::pair<const char *, float>, 3>{{{"drive", 4}, {"ceiling", -1}, {"release", 110}}})
    {
        ValueTree param("PARAM");
        param.setProperty("id", item.first, nullptr);
        param.setProperty("value", item.second, nullptr);
        old.appendChild(param, nullptr);
    }
    MemoryBlock state;
    AudioProcessor::copyXmlToBinary(*old.createXml(), state);
    p->setStateInformation(state.getData(), int(state.getSize()));
    verify(get(*p, "truePeak") == 0 && std::abs(get(*p, "margin") - .15f) < .001f &&
               std::abs(get(*p, "hold") - 12.f) < .001f && get(*p, "releaseMode") == 0.f &&
               std::abs(get(*p, "sustainRecovery") - 2.6f) < .001f &&
               std::abs(get(*p, "transientRecovery") - .35f) < .001f,
           "old state inherited edited mastering controls");
    auto in = burstFixture(48000.);
    auto expected = in;
    float gain = 1.f;
    const float drive = Decibels::decibelsToGain(4.f), ceiling = Decibels::decibelsToGain(-1.f),
                rc = float(std::exp(-1. / (48000 * .110)));
    for (auto &frame : expected)
    {
        auto peak = drive * std::max(std::abs(frame[0]), std::abs(frame[1]));
        auto target = peak > ceiling ? ceiling / peak : 1.f;
        gain = target < gain ? target : target + rc * (gain - target);
        for (auto &x : frame)
            x = jlimit(-ceiling, ceiling, x * (drive * gain));
    }
    p->reset();
    same(expected, run(*p, in), int(in.size()), .000002f, "legacy sample-peak transfer changed");
}
} // namespace studio
