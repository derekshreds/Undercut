#include "PitchMidi.h"
#include "BeatMapping.h"
#include "Comp.h"
#include "Conductor.h"
#include "ProjectMedia.h"
#include "../Engine/ClipLevels.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>

namespace studio::pitchMidi
{
namespace
{
using namespace juce;
constexpr int renderRate = 48000, analysisRate = 8000, decimation = renderRate / analysisRate;
constexpr int envelopeHop = 40, pitchHop = 80, comparisonSamples = 272;
constexpr int firstLag = 3, lastLag = 305;
constexpr double maximumSeconds = 180.;
constexpr size_t maximumNotes = 32768;
using Sample = std::array<float, 2>;

Result fail(const String& message) { return Result::fail(message); }
bool stopped(const Cancel& cancel) { return cancel && cancel(); }
Result cancelled() { return fail("Pitched audio review canceled."); }

Result sourceStamp(const Session& session, const Clip& clip, String& result)
{
    StringArray paths;
    if (clip.file.isNotEmpty()) paths.add(clip.file);
    for (const auto& take : clip.takes) paths.addIfNotAlreadyThere(take.file);
    if (paths.isEmpty()) return fail("Select a clip with collected audio.");
    MemoryOutputStream identity;
    for (const auto& path : paths)
    {
        File file;
        if (auto resolved = projectMedia::resolvePath(session.folder, path, file); resolved.failed()) return resolved;
        if (!file.existsAsFile() || file.getSize() <= 0) return fail("An original source for the pitched review is missing.");
        identity.writeString(path);
        identity.writeInt64(file.getSize());
        identity.writeInt64(file.getLastModificationTime().toMilliseconds());
        identity.writeInt64(int64(file.getFileIdentifier()));
    }
    auto timing = clipLevels::timing(session);
    timing.renderRate = renderRate;
    identity.writeString(clipLevels::recipe(timing, clip));
    identity.writeInt64(int64(beatmap::sourceFingerprint(session, clip)));
    result = SHA256(identity.getData(), identity.getDataSize()).toHexString();
    return Result::ok();
}

Result validateReview(const Session& source, const Review& review)
{
    if (source.folder != review.folder || source.manifestName != review.manifest || review.sourceStamp.isEmpty())
        return fail("Open the original project to create this MIDI phrase.");
    const auto track = std::find_if(source.tracks.begin(), source.tracks.end(), [&](const auto& item) {
        return item.id == review.trackId && item.type == "audio" && !item.freeze;
    });
    if (track == source.tracks.end()) return fail("The reviewed source track is unavailable or frozen.");
    const auto clip = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& item) { return item.id == review.clipId; });
    if (clip == track->clips.end() || Range<double>(clip->beat, clip->beat + clip->length) != review.beats)
        return fail("The source clip changed. Open its pitched review again.");
    String stamp;
    if (auto checked = sourceStamp(source, *clip, stamp); checked.failed()) return checked;
    const auto elapsed = ConductorMap(source).secondsBetween(review.beats.getStart(), review.beats.getEnd());
    if (stamp != review.sourceStamp || !std::isfinite(review.duration) || review.duration <= 0. ||
        std::abs(elapsed - review.duration) > 1.e-10)
        return fail("The original audio, clip settings or conductor changed. Open the pitched review again.");
    return Result::ok();
}

Result readAnalysisSamples(const File& wave, std::vector<Sample>& output, std::vector<beatmap::Candidate>& attacks,
                           const Cancel& cancel)
{
    auto stream = wave.createInputStream();
    std::unique_ptr<AudioFormatReader> reader(stream ? WavAudioFormat().createReaderFor(stream.release(), true) : nullptr);
    if (!reader || reader->sampleRate != renderRate || reader->numChannels != 2 || reader->lengthInSamples <= 0 ||
        reader->lengthInSamples > int64(maximumSeconds * renderRate) + 1)
        return fail("Could not read the isolated audio range.");
    output.reserve(size_t((reader->lengthInSamples + decimation - 1) / decimation));
    AudioBuffer<float> samples(2, 4096);
    std::array<IIRFilter, 2> first, second;
    for (int side = 0; side < 2; ++side)
    {
        first[size_t(side)].setCoefficients(IIRCoefficients::makeLowPass(renderRate, 2900., .5411961));
        second[size_t(side)].setCoefficients(IIRCoefficients::makeLowPass(renderRate, 2900., 1.306563));
    }
    constexpr float dcDecay = .99895335f;
    Sample previous{}, dc{};
    for (int64 at = 0; at < reader->lengthInSamples;)
    {
        if (stopped(cancel)) return cancelled();
        const int count = int(std::min<int64>(samples.getNumSamples(), reader->lengthInSamples - at));
        if (!reader->read(&samples, 0, count, at, true, true)) return fail("Could not read the isolated audio print.");
        for (int frame = 0; frame < count; ++frame)
        {
            Sample filtered{};
            for (size_t side = 0; side < 2; ++side)
            {
                const auto value = samples.getSample(int(side), frame);
                if (!std::isfinite(value)) return fail("The reviewed audio contains invalid samples.");
                const auto sample = std::clamp(value, -64.f, 64.f);
                dc[side] = sample - previous[side] + dcDecay * dc[side];
                previous[side] = sample;
                filtered[side] = second[side].processSingleSampleRaw(first[side].processSingleSampleRaw(dc[side]));
            }
            if ((at + frame) % decimation == 0) output.push_back(filtered);
        }
        at += count;
    }
    return beatmap::analyseSourceAttacks(*reader, {0, reader->lengthInSamples}, attacks, cancel);
}

std::vector<float> measureEnvelope(const std::vector<Sample>& audio)
{
    std::vector<float> rms;
    for (int start = 0; start < int(audio.size()); start += envelopeHop)
    {
        const int first = std::max(0, start - envelopeHop);
        const int end = std::min(int(audio.size()), start + envelopeHop * 2);
        float energy = 0.f;
        for (int frame = first; frame < end; ++frame)
        {
            const auto& x = audio[size_t(frame)];
            energy += x[0] * x[0] + x[1] * x[1];
        }
        rms.push_back(std::sqrt(energy / float(2 * (end - first))));
    }
    return rms;
}

bool harmonicSupport(const std::vector<Sample>& audio, Range<int> region, int centre, double period, int minimumRadius = 150)
{
    const int radius = std::max(minimumRadius, roundToInt(period * 1.5));
    const int start = std::max(region.getStart(), centre - radius);
    const int end = std::min(region.getEnd(), centre + radius);
    const auto count = end - start;
    if (count < std::max(45, roundToInt(period * 2.1))) return false;
    std::vector<Sample> tapered(size_t(count), Sample{});
    double energy = 0., weights = 0.;
    for (int i = 0; i < count; ++i)
    {
        const double weight = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / (count - 1));
        const auto& x = audio[size_t(start + i)];
        tapered[size_t(i)] = {float(weight * x[0]), float(weight * x[1])};
        energy += weight * (double(x[0]) * x[0] + double(x[1]) * x[1]);
        weights += weight;
    }
    if (energy <= 0.) return false;
    double explained = 0.;
    const int maxHarmonics = std::min(16, int(.44 * period));
    for (int h = 1; h <= maxHarmonics; ++h)
    {
        const double angle = MathConstants<double>::twoPi * h / period;
        const double cosStep = std::cos(angle), sinStep = std::sin(angle);
        double cosine = 1., sine = 0.;
        std::array<double, 2> real{}, imaginary{};
        for (const auto& x : tapered)
        {
            for (size_t side = 0; side < 2; ++side)
            {
                real[side] += x[side] * cosine;
                imaginary[side] += x[side] * sine;
            }
            const double next = cosine * cosStep - sine * sinStep;
            sine = sine * cosStep + cosine * sinStep;
            cosine = next;
        }
        const auto fraction = 2. * (real[0] * real[0] + imaginary[0] * imaginary[0] +
                                    real[1] * real[1] + imaginary[1] * imaginary[1]) / (weights * energy);
        if (h == 1 && fraction < .055) return false;
        explained += fraction;
    }
    return explained >= .72;
}

struct PitchFrame { int pitch = -1; float confidence = 0.f; double period = 0.; };

PitchFrame trackPitch(const std::vector<Sample>& audio, Range<int> region, int centre)
{
    // YIN's cumulative-mean-normalized difference, with shared stereo periodicity.
    // The harmonic test excludes common subperiods of mixed tones without cancelling side-panned audio.
    std::array<float, lastLag + 1> mismatch{};
    float running = 0.f;
    for (int lag = 1; lag <= lastLag; ++lag)
    {
        const int left = std::max(region.getStart(), centre - (comparisonSamples + lag) / 2);
        const int right = std::min(region.getEnd() - lag, left + comparisonSamples);
        float difference = 0.f;
        for (int frame = left; frame < right; frame += 2)
        {
            const auto& a = audio[size_t(frame)];
            const auto& b = audio[size_t(frame + lag)];
            const float l = a[0] - b[0], r = a[1] - b[1];
            difference += l * l + r * r;
        }
        if (right - left >= 36) difference /= float(right - left);
        running += difference;
        mismatch[size_t(lag)] = right - left >= 36 && running > 0.f ? difference * lag / running : 1.f;
    }
    const auto minima = [&](int lag) {
        return mismatch[size_t(lag)] < .24f && mismatch[size_t(lag)] < mismatch[size_t(lag - 1)] &&
               mismatch[size_t(lag)] <= mismatch[size_t(lag + 1)];
    };
    const auto pitchAt = [&](int lag) -> PitchFrame {
        const double a = mismatch[size_t(lag - 1)], b = mismatch[size_t(lag)], c = mismatch[size_t(lag + 1)];
        const double divisor = a - 2. * b + c;
        const double period = lag + (divisor > 0. ? std::clamp(.5 * (a - c) / divisor, -.5, .5) : 0.);
        const double pitch = 69. + 12. * std::log2(analysisRate / (period * 440.));
        const int midi = roundToInt(pitch);
        if (midi < 21 || midi > 96 || !harmonicSupport(audio, region, centre, period)) return {};
        return {midi, float(1. - b), period};
    };
    for (int lag = firstLag; lag < lastLag; ++lag)
    {
        if (!minima(lag)) continue;
        const auto candidate = pitchAt(lag);
        if (candidate.pitch < 0) continue;
        // A strong octave can create an earlier approximate minimum. A well-supported, much more
        // periodic double period is the lower fundamental rather than an octave-up note.
        if (mismatch[size_t(lag)] > .055f)
            for (int octave = std::max(lag + 1, 2 * lag - 2); octave < std::min(lastLag, 2 * lag + 3); ++octave)
                if (minima(octave) && mismatch[size_t(octave)] < mismatch[size_t(lag)] * .48f)
                    if (const auto lower = pitchAt(octave); lower.pitch >= 0) return lower;
        return candidate;
    }
    return {};
}

struct Run { int pitch, first, last, count; float confidence; double periodSum; };

void findNotes(const std::vector<Sample>& audio, const std::vector<float>& rms, Range<int> region, float peak,
               double duration, std::vector<ReviewedNote>& output, const Cancel& cancel)
{
    std::vector<Run> runs;
    for (int centre = region.getStart() + pitchHop / 2; centre < region.getEnd(); centre += pitchHop)
    {
        if (stopped(cancel)) return;
        const auto pitch = trackPitch(audio, region, centre);
        if (pitch.pitch < 0) continue;
        if (!runs.empty() && runs.back().pitch == pitch.pitch && centre - runs.back().last <= pitchHop * 3)
        {
            auto& run = runs.back();
            run.last = centre;
            ++run.count;
            run.confidence += pitch.confidence;
            run.periodSum += pitch.period;
        }
        else runs.push_back({pitch.pitch, centre, centre, 1, pitch.confidence, pitch.period});
    }
    std::vector<Run> stable;
    for (const auto& run : runs)
    {
        if (run.count < (run.pitch < 43 ? 3 : 2)) continue;
        if (!stable.empty() && stable.back().pitch == run.pitch && run.first - stable.back().last <= pitchHop * 4)
        {
            stable.back().last = run.last;
            stable.back().count += run.count;
            stable.back().confidence += run.confidence;
            stable.back().periodSum += run.periodSum;
        }
        else stable.push_back(run);
    }
    const auto boundary = [](int a, int b, bool start) {
        return b - a <= pitchHop * 7 ? a + (b - a) / 2 : start ? b - pitchHop / 2 : a + pitchHop / 2;
    };
    constexpr int edgeSupport = analysisRate * 55 / 1000;
    const bool oneRegister = !stable.empty() && std::all_of(stable.begin(), stable.end(), [&](const auto& run) {
        return run.pitch == stable.front().pitch;
    });
    for (size_t i = 0; i < stable.size(); ++i)
    {
        const auto& run = stable[i];
        const auto start = i ? boundary(stable[i - 1].last, run.first, true)
                             : run.first - region.getStart() <= edgeSupport ? region.getStart() : run.first - pitchHop / 2;
        const auto end = i + 1 < stable.size() ? boundary(run.last, stable[i + 1].first, false)
                    : region.getEnd() - run.last <= edgeSupport ? region.getEnd() : run.last + pitchHop / 2;
        const auto stop = std::min(duration, double(end) / analysisRate);
        const auto begin = double(start) / analysisRate;
        if (stop <= begin) continue;
        // Close simultaneous tones can share a short-window period around their beat maxima.
        // A longer harmonic check on apparently single-note regions resolves that ambiguity.
        if (oneRegister && run.pitch < 60 && region.getLength() >= analysisRate * 15 / 100 &&
            !harmonicSupport(audio, region, start + (end - start) / 2, run.periodSum / run.count, analysisRate * 9 / 100))
            continue;
        const auto first = rms.begin() + start / envelopeHop;
        const auto last = rms.begin() + std::min(int(rms.size()), std::max(start / envelopeHop + 1, end / envelopeHop));
        const float strength = *std::max_element(first, last);
        const auto velocity = std::clamp(std::pow(strength / peak, .55f), .06f, 1.f);
        output.push_back({begin, stop, run.pitch, velocity, run.confidence / float(run.count)});
    }
}

void splitReattacks(const std::vector<float>& rms, float peak, const std::vector<beatmap::Candidate>& attacks,
                     std::vector<ReviewedNote>& notes)
{
    const auto envelopeAt = [&](double seconds) {
        return std::clamp(int(std::floor(seconds * analysisRate / envelopeHop)), 0, int(rms.size()) - 1);
    };
    const auto extreme = [&](double first, double last, bool maximum) {
        const auto begin = rms.begin() + envelopeAt(first);
        const auto end = rms.begin() + envelopeAt(last) + 1;
        return maximum ? *std::max_element(begin, end) : *std::min_element(begin, end);
    };
    std::vector<double> energy{0.};
    energy.reserve(rms.size() + 1);
    for (const auto value : rms) energy.push_back(energy.back() + value * double(value));
    std::vector<ReviewedNote> split;
    auto hit = attacks.begin();
    for (auto note : notes)
    {
        const double fundamental = 440. * std::exp2((note.pitch - 69.) / 12.);
        const auto minimum = std::max(.065, 2.5 / fundamental);
        std::vector<double> candidates;
        while (hit != attacks.end() && hit->seconds < note.endSeconds)
        {
            const auto attack = *hit++;
            if (attack.strength >= .25f && attack.seconds >= note.startSeconds + minimum)
                candidates.push_back(attack.seconds);
        }
        // A retrigger of the same oscillator can change level without adding spectral flux.
        // Look for a rising edge using full-period energy so sub-bass phase does not count as an attack.
        const auto window = std::max(3, roundToInt(double(analysisRate) / (envelopeHop * fundamental)));
        const auto mean = [&](int begin, int end) {
            return (energy[size_t(end)] - energy[size_t(begin)]) / (end - begin);
        };
        const int firstBlock = std::max(window, envelopeAt(note.startSeconds + minimum));
        const int lastBlock = std::min(int(rms.size()) - window, envelopeAt(note.endSeconds - minimum));
        for (int block = firstBlock; block <= lastBlock; ++block)
        {
            const auto prior = mean(block - window, block), next = mean(block, block + window);
            if (next > 2.6 * prior && next > .001 * peak * peak)
                candidates.push_back(double(block * envelopeHop) / analysisRate);
        }
        std::sort(candidates.begin(), candidates.end());
        for (const auto attack : candidates)
        {
            if (attack - note.startSeconds < minimum || note.endSeconds - attack < minimum) continue;
            const auto before = extreme(attack - .065, attack - .044, true);
            const auto valley = extreme(attack - .040, attack - .004, false);
            const auto after = extreme(attack + .006, attack + .043, true);
            // Gate tails can keep a pitch continuous. Split only at a fresh attack with a real level dip.
            if (std::min(before, after) < 1.8f * std::max(valley, .006f * peak)) continue;
            auto earlier = note;
            earlier.endSeconds = attack;
            earlier.velocity = std::clamp(std::pow(extreme(earlier.startSeconds, earlier.endSeconds, true) / peak, .55f), .06f, 1.f);
            split.push_back(earlier);
            note.startSeconds = attack;
            note.velocity = std::clamp(std::pow(extreme(note.startSeconds, note.endSeconds, true) / peak, .55f), .06f, 1.f);
        }
        split.push_back(note);
    }
    notes = std::move(split);
}

Result detectNotes(const std::vector<Sample>& audio, const std::vector<beatmap::Candidate>& attacks, double duration,
                   std::vector<ReviewedNote>& output, const Cancel& cancel)
{
    const auto rms = measureEnvelope(audio);
    const float peak = *std::max_element(rms.begin(), rms.end());
    const auto gate = std::max(.0008f, .024f * peak);
    std::vector<Range<int>> regions;
    for (int block = 0; block < int(rms.size()); ++block)
    {
        if (rms[size_t(block)] < gate) continue;
        const int start = block * envelopeHop;
        const int end = std::min(int(audio.size()), start + envelopeHop);
        if (!regions.empty() && start - regions.back().getEnd() <= envelopeHop * 2)
            regions.back().setEnd(end);
        else regions.emplace_back(start, end);
    }
    for (auto region : regions)
    {
        if (stopped(cancel)) return cancelled();
        if (region.getLength() < pitchHop * 2) continue;
        findNotes(audio, rms, region, peak, duration, output, cancel);
        if (output.size() > maximumNotes) return fail("Choose a shorter pitched audio range.");
    }
    if (!output.empty()) splitReattacks(rms, peak, attacks, output);
    if (output.size() > maximumNotes) return fail("Choose a shorter pitched audio range.");
    return stopped(cancel) ? cancelled() : Result::ok();
}

Result insert(Session& session, const Session& source, const Review& review, const Options& options,
              Placement& output, const Cancel& cancel)
{
    if (stopped(cancel)) return cancelled();
    if (auto checked = validateReview(source, review); checked.failed()) return checked;
    auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& item) {
        return item.id == options.trackId && item.type == "midi" && !item.freeze;
    });
    if (track == session.tracks.end()) return fail("Choose an available MIDI instrument track.");
    const auto span = review.beats;
    if (std::any_of(track->clips.begin(), track->clips.end(), [&](const auto& clip) {
            return span.intersects({clip.beat, clip.beat + clip.length});
        })) return fail("This MIDI phrase overlaps a clip on " + track->name + ".");
    if (review.notes.size() > maximumNotes) return fail("Choose a smaller MIDI phrase.");
    Clip clip;
    clip.name = options.name.trim().substring(0, 96);
    if (clip.name.isEmpty()) clip.name = "Pitched audio MIDI";
    clip.beat = span.getStart();
    clip.length = span.getLength();
    const ConductorMap clock(session);
    std::vector<ReviewedNote> enabled;
    for (const auto& note : review.notes)
    {
        if (!note.enabled) continue;
        if (stopped(cancel)) return cancelled();
        if (!std::isfinite(note.startSeconds) || !std::isfinite(note.endSeconds) || note.startSeconds < 0. ||
            note.endSeconds <= note.startSeconds || note.endSeconds > review.duration || !isPositiveAndBelow(note.pitch, 128) ||
            !std::isfinite(note.velocity) || note.velocity <= 0.f || note.velocity > 1.f)
            return fail("Review the pitch, timing and velocity of every enabled note.");
        enabled.push_back(note);
    }
    if (enabled.empty()) return fail("Enable or add at least one pitched note before creating MIDI.");
    std::stable_sort(enabled.begin(), enabled.end(), [](const auto& a, const auto& b) { return a.startSeconds < b.startSeconds; });
    clip.notes.reserve(enabled.size());
    double previousEnd = 0.;
    for (size_t i = 0; i < enabled.size(); ++i)
    {
        const auto& note = enabled[i];
        if (note.startSeconds < previousEnd) return fail("Pitched audio review needs one note at a time. Trim overlapping notes first.");
        const auto start = clock.beatAfterSeconds(clip.beat, note.startSeconds) - clip.beat;
        const auto end = std::min(clip.length, clock.beatAfterSeconds(clip.beat, note.endSeconds) - clip.beat);
        const auto absoluteStart = clip.beat + start, absoluteEnd = clip.beat + end;
        auto length = std::min(end - start, absoluteEnd - absoluteStart);
        if (i + 1 < enabled.size() && note.endSeconds == enabled[i + 1].startSeconds)
        {
            const auto margin = 8. * std::numeric_limits<double>::epsilon() * std::max(1., absoluteEnd);
            length -= std::min(margin, length * .5);
        }
        if (start + length > end || absoluteStart + length > absoluteEnd) length = std::nextafter(length, 0.);
        if (!(length > 0.) || absoluteStart + length <= absoluteStart) return fail("A reviewed note is too short for the project clock.");
        const auto velocity = float(jlimit(1, 127, roundToInt(note.velocity * 127.f))) / 127.f;
        clip.notes.push_back({note.pitch, start, length, velocity});
        previousEnd = note.endSeconds;
    }
    if (stopped(cancel)) return cancelled();
    if (auto checked = validateReview(source, review); checked.failed()) return checked;
    Clip* original = nullptr;
    if (options.muteOriginalClip)
    {
        if (&session != &source) return fail("A saved take has no arrangement clip to mute.");
        for (auto& channel : session.tracks)
            if (channel.id == review.trackId)
                for (auto& item : channel.clips)
                    if (item.id == review.clipId) original = &item;
        if (!original) return fail("The original audio clip is unavailable.");
    }
    const auto channel = int(track - session.tracks.begin()), item = int(track->clips.size());
    track->clips.push_back(std::move(clip));
    if (original)
    {
        original->gain.muted = true;
        original->gain.bypassed = false;
    }
    session.bars = std::max(session.bars, clock.barsForEnd(span.getEnd()));
    output = {channel, item};
    return Result::ok();
}
} // namespace

Result analyse(const Session& session, int track, int item, Review& output, const Cancel& cancel, const File& previewWave)
{
    if (stopped(cancel)) return cancelled();
    if (!isPositiveAndBelow(track, int(session.tracks.size()))) return fail("Select an editable audio clip to review its pitch.");
    const auto& channel = session.tracks[size_t(track)];
    if (channel.type != "audio" || channel.freeze || !isPositiveAndBelow(item, int(channel.clips.size())))
        return fail("Select an editable audio clip to review its pitch.");
    if (auto checked = validateConductor(session); checked.failed()) return checked;
    const auto& clip = channel.clips[size_t(item)];
    if (auto checked = comp::validate(clip); checked.failed()) return checked;
    const auto end = clip.beat + clip.length;
    const ConductorMap clock(session);
    if (!std::isfinite(clip.beat) || !std::isfinite(end) || clip.beat < 0. || end <= clip.beat ||
        end > clock.barStart(maxProjectBars)) return fail("Select a valid audio range.");
    Review review;
    review.trackId = channel.id;
    review.clipId = clip.id;
    review.name = clip.name;
    review.beats = {clip.beat, end};
    review.duration = clock.secondsBetween(clip.beat, end);
    review.folder = session.folder;
    review.manifest = session.manifestName;
    if (!std::isfinite(review.duration) || review.duration <= 0. || review.duration > maximumSeconds)
        return fail("Choose a nonempty pitched audio range no longer than 180 seconds.");
    if (auto observed = sourceStamp(session, clip, review.sourceStamp); observed.failed()) return observed;
    auto wave = previewWave;
    if (wave == File{})
    {
        std::error_code error;
        const auto temp = std::filesystem::temp_directory_path(error);
        if (error) return fail("Could not open a temporary location for the pitched review.");
        wave = File(String::fromUTF8(temp.u8string().c_str())).getNonexistentChildFile("Undercut pitched audio " + Uuid().toString(), ".wav");
    }
    auto print = clipLevels::timing(session);
    print.renderRate = renderRate;
    if (auto rendered = clipLevels::print(print, {clip}, review.beats, wave, cancel, 32); rendered.failed()) return rendered;
    bool retained = false;
    const ScopeGuard discard{[&] { if (!retained) wave.deleteFile(); }};
    std::vector<Sample> samples;
    std::vector<beatmap::Candidate> attacks;
    if (auto read = readAnalysisSamples(wave, samples, attacks, cancel); read.failed()) return read;
    if (auto detected = detectNotes(samples, attacks, review.duration, review.notes, cancel); detected.failed()) return detected;
    if (auto checked = validateReview(session, review); checked.failed()) return checked;
    if (stopped(cancel)) return cancelled();
    retained = previewWave != File{};
    output = std::move(review);
    return Result::ok();
}

Result insertReviewed(Session& session, const Review& review, const Options& options, Placement& output, const Cancel& cancel)
{
    return insert(session, session, review, options, output, cancel);
}

Result insertReviewedTake(Session& session, const Session& reference, const Review& review, const Options& options,
                          Placement& output, const Cancel& cancel)
{
    if (session.folder != reference.folder || session.manifestName != reference.manifestName || session.bpm != reference.bpm ||
        JSON::toString(conductorSettings(session), true, 17) != JSON::toString(conductorSettings(reference), true, 17))
        return fail("The project or conductor changed. Open the saved take review again.");
    if (reference.tracks.size() != 1 || reference.tracks.front().clips.size() != 1)
        return fail("Open a saved take excerpt to create its pitched MIDI.");
    return insert(session, reference, review, options, output, cancel);
}
} // namespace studio::pitchMidi
