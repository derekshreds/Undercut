#include "ReferenceToneMatch.h"
#include "PresetInterchange.h"
#include "../Model/PublishFile.h"
#include "../../Plugins/ParametricEQ.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace studio::reference
{
namespace
{
using namespace juce;
constexpr auto count = ToneMatch::bandCount;
constexpr std::array<double,count> centers{55.,110.,220.,440.,880.,1760.,3520.,7040.,14080.};
constexpr double halfWidth = MathConstants<double>::sqrt2;
constexpr int maxWindows = 72;
constexpr float curveLimit = 3.f, individualLimit = 2.4f;
using Octaves = std::array<double,count>;

bool current(const Source &source)
{
    return source.file.existsAsFile() && source.file.getSize() == source.bytes &&
           source.file.getLastModificationTime().toMilliseconds() == source.modified;
}

Result measure(const Source &source, const std::optional<Range<int64>>& sourceWindow,
               Section section, double top, int windows, Octaves &powers,
               const Cancel &cancel, const Progress &progress)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    if (!current(source)) return Result::fail("A reference file changed. Load it again.");
    auto reader = std::unique_ptr<AudioFormatReader>(formats.createReaderFor(source.file));
    if (!reader || source.channels < 1 || source.channels > 2 || !std::isfinite(source.sampleRate) ||
        source.sampleRate < 4000 || source.sampleRate > 768000 ||
        reader->sampleRate != source.sampleRate || int(reader->numChannels) != source.channels ||
        reader->lengthInSamples != source.samples)
        return Result::fail("Could not reopen a mono or stereo reference at its measured rate.");

    int order = 0;
    while ((1 << order) < source.sampleRate * .12) ++order;
    dsp::FFT fft(order);
    const auto frames = fft.getSize();
    auto range = sourceWindow.value_or(Range<int64>{0, source.samples});
    if (range.getStart() < 0 || range.getEnd() > source.samples || range.isEmpty())
        return Result::fail("The saved comparison range has changed.");
    const auto first = range.getStart() + jlimit<int64>(0, range.getLength(), std::llround(section.start * source.sampleRate));
    const auto end = range.getStart() + jlimit<int64>(first - range.getStart(), range.getLength(),
                                                       std::llround(section.end * source.sampleRate));
    if (end - first < frames)
        return Result::fail("Choose a longer common audio span for the tonal comparison.");

    AudioBuffer<float> decoded(source.channels, frames);
    std::vector<float> work(size_t(frames) * 2), window(size_t(frames), 0.f);
    for (int i = 0; i < frames; ++i)
        window[size_t(i)] = float(.5 - .5 * std::cos(MathConstants<double>::twoPi * i / frames));
    const auto windowEnergy = std::inner_product(window.begin(), window.end(), window.begin(), 0.);
    const auto spacing = source.sampleRate / frames;
    std::array<std::pair<int,int>,count> bins{};
    for (size_t i = 0; i < count; ++i)
        if (centers[i] * halfWidth <= top)
            bins[i] = {int(std::ceil(centers[i] / (halfWidth * spacing))),
                       int(std::ceil(centers[i] * halfWidth / spacing))};

    for (int n = 0; n < windows; ++n)
    {
        if (cancel && cancel()) return Result::fail("Tone match canceled.");
        // Jitter deterministic positions within equally spaced strata so that a
        // periodic groove cannot drive the entire measurement from one beat.
        const auto fraction = (n + .5 + .38 * std::sin((n+1) * 2.399963229728653)) / windows;
        const auto start = first + std::llround((end - first - frames) * fraction);
        if (!reader->read(&decoded, 0, frames, start, true, source.channels == 2))
            return Result::fail("Could not read the selected reference span.");
        for (int ch = 0; ch < source.channels; ++ch)
        {
            const auto *samples = decoded.getReadPointer(ch);
            for (int i = 0; i < frames; ++i)
                work[size_t(i)] = std::isfinite(samples[i]) ? samples[i] * window[size_t(i)] : 0.f;
            std::fill(work.begin() + frames, work.end(), 0.f);
            fft.performFrequencyOnlyForwardTransform(work.data(), true);
            for (size_t band = 0; band < count; ++band)
                for (auto k = bins[band].first; k < bins[band].second; ++k)
                    powers[band] += double(work[size_t(k)]) * work[size_t(k)];
        }
        if (progress) progress(double(n+1) / windows);
    }
    if (!current(source)) return Result::fail("A reference file changed during the tone match. Load it again.");
    // One-sided windowed band power, normalized for FFT size, channel count and work windows.
    const auto scale = 2. / (frames * windowEnergy * windows * source.channels);
    for (auto &power : powers) power *= scale;
    return Result::ok();
}

double weightedMean(const Octaves &values, const Octaves &weights)
{
    return std::inner_product(values.begin(), values.end(), weights.begin(), 0.) /
           std::accumulate(weights.begin(), weights.end(), 0.);
}

float errorDb(const Octaves &deviation, const Octaves &weights)
{
    const auto offset = weightedMean(deviation, weights);
    Octaves squared{};
    for (size_t i = 0; i < count; ++i)
    {
        const auto centered = deviation[i] - offset;
        squared[i] = centered * centered;
    }
    return float(std::sqrt(weightedMean(squared, weights)));
}

float response(const ToneMatch &match, double frequency, double rate)
{
    float result = 0;
    for (const auto &band : match.bands)
        if (band.gainDb != 0.f)
            result += spectral::responseDb({true, spectral::Shape::bell, band.frequencyHz,
                                           band.gainDb, ToneMatch::widthQ}, frequency, rate);
    return result;
}

void limitCurve(ToneMatch &match, double rate)
{
    for (int pass = 0; pass < 3; ++pass)
    {
        float peak = 0;
        const auto highest = std::min(20000., rate * .48);
        for (int i = 0; i <= 180; ++i)
        {
            const auto hz = 20. * std::pow(highest/20., double(i)/180.);
            peak = std::max(peak, std::abs(response(match, hz, rate) + match.outputTrimDb));
        }
        // Allow for the plug-in's .01 dB parameter quantization.
        if (peak <= curveLimit-.05f) break;
        const auto ratio = (curveLimit-.05f)/peak;
        for (auto &band : match.bands) band.gainDb *= ratio;
        match.outputTrimDb *= ratio;
    }
    for (auto &band : match.bands) band.gainDb = std::round(band.gainDb * 100.f) * .01f;
    match.outputTrimDb = std::round(match.outputTrimDb * 100.f) * .01f;
}

ToneMatch fit(const Octaves &source, const Octaves &target, double rate)
{
    ToneMatch result;
    Octaves weights{}, mismatch{}, desired{}, simulated{};
    const auto maxSource = *std::max_element(source.begin(), source.end());
    const auto maxTarget = *std::max_element(target.begin(), target.end());
    if (maxSource < 1.e-9 || maxTarget < 1.e-9) return result;
    for (size_t i = 0; i < count; ++i)
    {
        result.bands[i].frequencyHz = float(centers[i]);
        if (source[i] <= 0. || target[i] <= 0.) continue;
        const auto shared = std::min(source[i]/maxSource, target[i]/maxTarget);
        weights[i] = jlimit(0., 1., (10.*std::log10(shared)+46.)/20.);
        if (weights[i] <= .05)
        {
            weights[i] = 0.;
            continue;
        }
        mismatch[i] = 10. * std::log10(target[i]/source[i]);
        ++result.measuredBands;
    }
    if (result.measuredBands < 4) return result;
    result.beforeDb = errorDb(mismatch, weights);
    const auto gainDifference = weightedMean(mismatch, weights);
    for (size_t i = 0; i < count; ++i)
    {
        if (weights[i] == 0.) continue;
        double neighborhood = mismatch[i] * weights[i], support = weights[i];
        for (size_t neighbor : {i == 0 ? i : i-1, std::min(i+1,count-1)})
        {
            if (neighbor == i) continue;
            neighborhood += .27 * mismatch[neighbor] * weights[neighbor];
            support += .27 * weights[neighbor];
        }
        desired[i] = jlimit(-double(curveLimit), double(curveLimit), .78 * (neighborhood/support-gainDifference));
    }

    std::array<Octaves,count> filters{};
    for (size_t i = 0; i < count; ++i)
        for (size_t j = 0; j < count; ++j)
            if (weights[i] > 0. && weights[j] > 0.)
                filters[i][j] = spectral::responseDb({true, spectral::Shape::bell, float(centers[i]),
                                                      1.f, ToneMatch::widthQ}, centers[j], rate);
    for (int pass = 0; pass < 10; ++pass)
        for (size_t i = 0; i < count; ++i)
        {
            if (weights[i] == 0.) continue;
            auto &band = result.bands[i];
            const double shrinkage = .11/weights[i];
            double gradient = -shrinkage*band.gainDb, norm = shrinkage;
            for (size_t j = 0; j < count; ++j)
            {
                const auto unit = filters[i][j];
                gradient += weights[j]*unit*(desired[j]-simulated[j]);
                norm += weights[j]*unit*unit;
            }
            const auto gain = jlimit(-individualLimit, individualLimit, band.gainDb+float(gradient/norm));
            for (size_t j = 0; j < count; ++j) simulated[j] += filters[i][j]*(gain-band.gainDb);
            band.gainDb = gain;
        }

    double beforePower = 0., afterPower = 0.;
    for (size_t i = 0; i < count; ++i)
    {
        beforePower += source[i];
        afterPower += source[i]*std::pow(10., .1*response(result, centers[i], rate));
    }
    result.outputTrimDb = jlimit(-2.f, 1.f, float(10.*std::log10(beforePower/afterPower)));
    limitCurve(result, rate);
    Octaves remaining{};
    for (size_t i = 0; i < count; ++i)
        remaining[i] = mismatch[i]-response(result, centers[i], rate);
    result.estimatedAfterDb = errorDb(remaining, weights);
    if (result.estimatedAfterDb >= result.beforeDb-.025f)
    {
        for (auto &band : result.bands) band.gainDb = 0.f;
        result.outputTrimDb = 0.f;
        result.estimatedAfterDb = result.beforeDb;
    }
    return result;
}
} // namespace

bool ToneMatch::hasCorrection() const noexcept
{
    return std::any_of(bands.begin(), bands.end(), [](const auto &band) { return std::abs(band.gainDb) >= .01f; });
}

juce::Result measureToneMatch(const Pair &pair, Section section, ToneMatch &destination,
                             const Cancel &cancel, const Progress &progress)
{
    using namespace juce;
    if (!std::isfinite(section.start) || !std::isfinite(section.end) || !std::isfinite(pair.seconds) ||
        section.start < 0. || section.end > pair.seconds ||
        section.end - section.start < ToneMatch::minimumSeconds)
        return Result::fail("Select at least one second within the common audio span.");
    if (pair.windows[0] || pair.windows[1])
    {
        for (size_t i = 0; i < pair.sources.size(); ++i)
        {
            const auto& source = pair.sources[i];
            if (!std::isfinite(source.sampleRate) || source.sampleRate <= 0.)
                return Result::fail("The saved comparison rate is unavailable.");
            const auto length = pair.windows[i] ? pair.windows[i]->getLength() : source.samples;
            section.end = std::min(section.end, double(length) / source.sampleRate);
        }
        if (section.end - section.start < ToneMatch::minimumSeconds)
            return Result::fail("Select at least one second within the common audible span.");
    }
    if (cancel && cancel()) return Result::fail("Tone match canceled.");

    const auto top = std::min(20000., .46 * std::min(pair.sources[0].sampleRate, pair.sources[1].sampleRate));
    const auto windows = int(std::min(double(maxWindows), std::ceil((section.end-section.start)*12.)));
    std::array<Octaves,2> powers{};
    for (int i = 0; i < 2; ++i)
    {
        auto outcome = measure(pair.sources[size_t(i)], pair.windows[size_t(i)], section, top, windows, powers[size_t(i)], cancel,
                               [&](double ready) { if (progress) progress(.5 * (i+ready)); });
        if (outcome.failed()) return outcome;
    }
    if (cancel && cancel()) return Result::fail("Tone match canceled.");
    if (!current(pair.sources[0]) || !current(pair.sources[1]))
        return Result::fail("A reference file changed during the tone match. Load it again.");
    auto result = fit(powers[0], powers[1], pair.sources[0].sampleRate);
    if (result.measuredBands < 4)
        return Result::fail("The selected span needs usable sound in at least four shared octave bands.");
    destination = result;
    return Result::ok();
}

juce::Result captureToneMatchPreset(const ToneMatch &match, juce::MemoryBlock &bytes)
{
    using namespace juce;
    if (!match.hasCorrection() || !std::isfinite(match.outputTrimDb) || std::abs(match.outputTrimDb) > 2.f)
        return Result::fail("There is no usable correction to save.");
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(match.bands[i].gainDb) || std::abs(match.bands[i].gainDb) > individualLimit+.001f ||
            match.bands[i].frequencyHz != float(centers[i]))
            return Result::fail("The tone match contains an invalid band.");
    spectral::Processor unit;
    const auto set = [&](const String &id, float value)
    {
        auto *parameter = unit.parameters.getParameter(id);
        parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    };
    for (int i = 0; i < spectral::bandCount; ++i)
    {
        const auto id = [&](const char *field) { return spectral::parameterID(i, field); };
        const auto active = size_t(i) < match.bands.size() && std::abs(match.bands[size_t(i)].gainDb) >= .01f;
        set(id("enabled"), active ? 1.f : 0.f);
        if (!active) continue;
        const auto &band = match.bands[size_t(i)];
        set(id("shape"), float(spectral::Shape::bell));
        set(id("hz"), band.frequencyHz);
        set(id("gain"), band.gainDb);
        set(id("q"), ToneMatch::widthQ);
    }
    set("output", match.outputTrimDb);
    return presets::capture(unit, "spectral-eq", bytes);
}

juce::Result saveToneMatchPreset(const juce::File &file, const ToneMatch &match)
{
    using namespace juce;
    if (file == File() || file.exists() || !file.hasFileExtension("vstpreset"))
        return Result::fail("Choose a new .vstpreset filename.");
    MemoryBlock bytes;
    if (const auto captured = captureToneMatchPreset(match, bytes); captured.failed()) return captured;
    TemporaryFile temp(file);
    if (!temp.getFile().replaceWithData(bytes.getData(), bytes.getSize()) || !publishNewFile(temp.getFile(), file))
        return Result::fail("Could not publish the new Spectral EQ preset.");
    return Result::ok();
}
} // namespace studio::reference
