#include "../Model/AutomationCurve.h"
#include "../Model/Automation.h"
#include "Render.h"
#include "AudioInputBlock.h"
#include "Meridian.h"
#include "../Model/SamplerStateFiles.h"
#include "ProjectDevices.h"
#include "ElasticAudio.h"
#include "ClipGainStage.h"
#include "FreezeRender.h"
#include "ResamplingKernel.h"
#include "../Model/Comp.h"
#include "../Model/Freeze.h"
#include "../Model/MidiExpression.h"
#include "../Model/Timeline.h"
#include "../Model/Conductor.h"
#include "../Model/WaveExtent.h"
#include "VectorSynth.h"
#include "Builtins.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <climits>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>

namespace studio {
namespace {
using Audio = juce::AudioBuffer<float>;
using Frame = std::int64_t;

struct SourceAudio {
    double rate = 0;
    Frame frames = 0;
    int channels = 0;
    std::shared_ptr<juce::MemoryMappedAudioFormatReader> mapped,elasticCanonical,elasticDevice;
    Audio decoded;

    juce::Result load(const juce::File& file, juce::AudioFormatManager& formats, const juce::String& relativePath) {
        if (waveExtent::isWavePath(file))
            if (auto checked = waveExtent::verify(file); checked.failed()) return checked;
        const auto unreadable = juce::Result::fail("Cannot read audio source: " + relativePath);
        if (auto* format = formats.findFormatForFileExtension(file.getFileExtension()))
            mapped.reset(format->createMemoryMappedReader(file));
        if (mapped && mapped->mapEntireFile()) {
            rate = mapped->sampleRate;
            frames = mapped->lengthInSamples;
            channels = (int) mapped->numChannels;
            return frames > 0 && channels > 0 && rate > 0 ? juce::Result::ok() : unreadable;
        }
        mapped.reset();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (!reader || reader->lengthInSamples <= 0 || reader->lengthInSamples >= INT_MAX
            || reader->numChannels == 0 || reader->sampleRate <= 0) return unreadable;
        rate = reader->sampleRate;
        frames = reader->lengthInSamples;
        channels = (int) reader->numChannels;
        decoded.setSize(std::min(2, channels), (int) frames);
        return reader->read(&decoded, 0, (int) frames, 0, true, channels > 1) ? juce::Result::ok() : unreadable;
    }

    bool fractionalOffset=false;
    std::shared_ptr<const ResamplingKernel> kernel;

    void prepare(double deviceRate,std::map<double,std::shared_ptr<const ResamplingKernel>>& cache) {
        if(elasticCanonical)
        {
            mapped=elasticDevice && elasticDevice->sampleRate==deviceRate?elasticDevice:elasticCanonical;
            rate=mapped->sampleRate;frames=mapped->lengthInSamples;channels=int(mapped->numChannels);
        }
        if(rate==deviceRate && !fractionalOffset){kernel.reset();return;}
        auto& entry=cache[rate];
        if(!entry)entry=std::make_shared<ResamplingKernel>(rate,deviceRate);
        kernel=entry;
    }

    void add(Audio& dest, Audio& scratch, int start, int count, double position, double step,
             Frame sourceFirst, Frame sourceEnd) const {
        const bool direct = !kernel || (step == 1. && std::abs(position-std::round(position))<1.e-7);
        const int taps=direct?0:kernel->length();
        if (direct) position = std::round(position);
        if (direct && position < sourceFirst) {
            const int skip = (int) std::min<double>(count, std::ceil((sourceFirst - position) / step));
            start += skip; count -= skip; position += skip * step;
        }
        while (count > 0 && position < (double) sourceEnd) {
            const auto available = std::min<double>(INT_MAX, std::ceil((sourceEnd - position) / step));
            const auto capacity = (scratch.getNumSamples() - taps - 2) / step;
            const int n = std::min({count, std::max(1, (int) available), std::max(1, (int) std::min<double>(INT_MAX, capacity))});
            const Frame left = (Frame) std::floor(position) - (direct ? 0 : taps / 2 - 1);
            const Frame right = (Frame) std::floor(position + (n - 1) * step) + (direct ? 0 : taps / 2);
            const auto first = std::max(sourceFirst, left);
            const auto last = std::min(sourceEnd - 1, right);
            if (last < first) return;
            if (mapped && !mapped->read(&scratch, 0, (int) (last - first + 1), first, true, channels > 1)) return;
            for (int ch = 0; ch < 2; ++ch) {
                const int src = std::min(ch, channels - 1);
                auto* result = dest.getWritePointer(ch, start);
                const auto* samples = mapped ? scratch.getReadPointer(src) : decoded.getReadPointer(src, (int) first);
                if (direct) {
                    juce::FloatVectorOperations::add(result, samples, n);
                    continue;
                }
                for (int i = 0; i < n; ++i) {
                    const double point = position + i * step;
                    const auto centre = (Frame) std::floor(point);
                    const int offset=(int)(centre-(taps/2-1)-first);
                    result[i]+=kernel->read(samples,(int)(last-first+1),offset,point-centre);
                }
            }
            position += n * step;
            start += n;
            count -= n;
        }
    }
};

std::shared_ptr<SourceAudio> fromPrint(const std::shared_ptr<juce::MemoryMappedAudioFormatReader>& mapped)
{
    auto result=std::make_shared<SourceAudio>();
    result->mapped=mapped;result->rate=mapped->sampleRate;result->frames=mapped->lengthInSamples;result->channels=2;
    return result;
}

// Keep the original constant-tempo arithmetic for existing projects. In a mapped
// session MIDI is compiled to seconds, while automation remains explicitly beat-based.
struct ScoreClock
{
    const ConductorMap &map;
    double rate, spb;
    bool constant, legacyMeter;
    Frame frame(double beat) const
    {
        return constant ? Frame(std::llround(beat * spb)) : map.beatToFrame(beat, rate);
    }
    double beat(Frame at) const
    {
        return constant ? at / spb : map.frameToBeat(at, rate);
    }
    double midiScale() const
    {
        return constant ? spb : rate;
    }
    double fraction(const Point &left, const Point &right, Frame f, Frame a, Frame b) const
    {
        if (constant)
            return double(f - a) / double(b - a);
        if (f <= a)
            return 0.;
        return juce::jlimit(0., 1., (beat(f) - left.beat) / (right.beat - left.beat));
    }
    // Queries use the right-hand state on the sample to which a fractional conductor event rounds.
    double edgeBeat(Frame f) const
    {
        return constant ? (f + .5) / spb : map.secondsToBeat((f + .5) / rate);
    }
    double ppq(Frame f) const
    {
        auto q = beat(f);
        if (f < 0 || (legacyMeter && constant))
            return q;
        const double edge = edgeBeat(f), next = map.nextTempoBeat(beat(f - 1));
        if (std::isfinite(next) && frame(next) == f)
            q = next;
        const double downbeat = map.barStart(map.barAt(edge));
        return frame(downbeat) == f ? downbeat : q;
    }
    void position(juce::AudioPlayHead::PositionInfo &pos, Frame f) const
    {
        const auto q = ppq(f);
        const auto bar = legacyMeter ? int(std::floor(q / 4.)) : map.barAt(edgeBeat(f));
        const auto meter = map.meterAt(legacyMeter ? q : edgeBeat(f));
        pos.setBpm(map.tempoAt(q));
        pos.setTimeSignature(juce::AudioPlayHead::TimeSignature{meter.numerator, meter.denominator});
        pos.setTimeInSamples(f);
        pos.setTimeInSeconds(f / rate);
        pos.setPpqPosition(q);
        pos.setBarCount(bar);
        pos.setPpqPositionOfLastBarStart(legacyMeter ? bar * 4. : map.barStart(bar));
    }
    int slice(Frame f, int available) const
    {
        if (constant && legacyMeter)
            return available;
        const auto edge = edgeBeat(f);
        auto restrict = [&](double b)
        {
            if (!std::isfinite(b))
                return;
            const auto boundary = frame(b);
            if (boundary > f)
                available = (int)std::min<Frame>(available, boundary - f);
        };
        restrict(map.nextTempoBeat(edge));
        restrict(map.nextMeterBeat(edge));
        restrict(map.barStart(map.barAt(edge) + 1));
        if (map.isRampingAt(edge))
            available = std::min(available, 32 - int((f % 32 + 32) % 32));
        return available;
    }
};

struct ScoreSpec
{
    explicit ScoreSpec(const Session &s)
        : map(s), bpm(s.bpm), numerator(s.initialNumerator), denominator(s.initialDenominator),
          tempos(s.tempos), meters(s.meters)
    {
    }
    bool matches(const Session &s) const
    {
        return bpm == s.bpm && numerator == s.initialNumerator && denominator == s.initialDenominator &&
               tempos.size() == s.tempos.size() && meters.size() == s.meters.size() &&
               std::equal(tempos.begin(), tempos.end(), s.tempos.begin(), [](const auto &a, const auto &b)
                          { return a.beat == b.beat && a.bpm == b.bpm && a.rampToNext == b.rampToNext && a.incomingBpm==b.incomingBpm; }) &&
               std::equal(meters.begin(), meters.end(), s.meters.begin(),
                          [](const auto &a, const auto &b)
                          {
                              return a.bar == b.bar && a.numerator == b.numerator &&
                                     a.denominator == b.denominator &&
                                     a.precedingBarBeats == b.precedingBarBeats;
                          });
    }
    ScoreClock clock(double rate) const
    {
        return {map, rate, rate * 60. / bpm, map.isConstantTempo(),
                numerator == 4 && denominator == 4 && meters.empty()};
    }
    ConductorMap map;
    double bpm;
    int numerator, denominator;
    std::vector<TempoEvent> tempos;
    std::vector<MeterEvent> meters;
};

struct Region
{
    double beat, end, offset;
    std::shared_ptr<SourceAudio> audio;
    std::optional<comp::AudioSlice> slice;
    double clipOffset = 0, anchor = 0;
    Frame sourceFirst = 0, sourceEnd = 0;
    Frame begin = 0, finish = 0, anchorFrame = 0, latestFinish = 0;
    juce::Range<Frame> fadeIn, fadeOut;
    double step = 1;
    std::optional<double> elasticOriginSeconds;
    bool anchoredPlain=false;
    std::shared_ptr<gainRender::Stage> gainStage;

    void prepare(const ScoreClock& clock)
    {
        const auto rate=clock.rate;
        begin=clock.frame(beat);
        finish=clock.frame(end);
        anchorFrame = elasticOriginSeconds ? std::llround(*elasticOriginSeconds * rate) : begin;
        step = audio->rate / rate;
        if (!slice)
        {
            if(anchoredPlain)
                anchorFrame=std::llround((clock.constant?beat*clock.spb:clock.map.beatToSeconds(beat)*rate)-(clipOffset-anchor)*rate);
            sourceEnd = audio->frames;
            return;
        }
        const auto anchorSample=(clock.constant?beat*clock.spb:clock.map.beatToSeconds(beat)*rate)-(clipOffset-anchor)*rate;
        anchorFrame=std::llround(anchorSample);
        auto frame=[&](double time) -> Frame
        {
            const auto samples = (time - anchor) * rate + (clock.constant ? 0. : anchorSample);
            const auto half = std::floor(samples) + .5;
            // A saved splice coordinate can straddle an exact half-frame tie by roundoff.
            const auto tolerance = std::max(1.e-7, 4. * std::numeric_limits<double>::epsilon() * std::abs(samples));
            const auto rounded = std::llround(std::abs(samples - half) <= tolerance ? half : samples);
            return clock.constant ? anchorFrame + rounded : rounded;
        };
        begin = std::max(begin, frame(slice->start));
        finish = std::min(finish, frame(slice->end));
        fadeIn = {frame(slice->fadeIn.getStart()), frame(slice->fadeIn.getEnd())};
        fadeOut = {frame(slice->fadeOut.getStart()), frame(slice->fadeOut.getEnd())};
    }

    void add(Audio& dest, Audio& scratch, Audio& fadeBuffer, Frame blockStart) const
    {
        const auto first = std::max(blockStart, begin);
        const auto last = std::min(blockStart + dest.getNumSamples(), finish);
        if (first >= last)
            return;
        const int start = (int)(first - blockStart), n = (int)(last - first);
        const double position = offset * audio->rate + (first - anchorFrame) * step;
        const juce::Range<Frame> part(first, last);
        if (!part.intersects(fadeIn) && !part.intersects(fadeOut))
        {
            audio->add(dest, scratch, start, n, position, step, sourceFirst, sourceEnd);
            return;
        }
        fadeBuffer.clear(0, n);
        audio->add(fadeBuffer, scratch, 0, n, position, step, sourceFirst, sourceEnd);
        const auto gainAt = [](Frame at, juce::Range<Frame> fade, bool rising)
        {
            if (!fade.contains(at)) return 1.f;
            const double angle = juce::MathConstants<double>::halfPi * (at - fade.getStart()) / fade.getLength();
            return (float)(rising ? std::sin(angle) : std::cos(angle));
        };
        for (int i = 0; i < n; ++i)
        {
            const float gain = gainAt(first + i, fadeIn, true) * gainAt(first + i, fadeOut, false);
            for (int ch = 0; ch < 2; ++ch)
                dest.addSample(ch, start + i, fadeBuffer.getSample(ch, i) * gain);
        }
    }
};
template <class Source, class Fractional>
void compileRegions(const Session& session,const ConductorMap& conductor,double renderRate,const Track &track, std::vector<Region> &regions, Source loadSource,
                    Fractional fractional, juce::StringArray &issues,const elasticAudio::Cancel& cancel={},const elasticAudio::Snapshot* staged=nullptr,elasticAudio::Snapshot* loaded=nullptr,elasticAudio::SourceHashes* hashes=nullptr)
{
    for (const auto &clip : track.clips)
    {
        if (clip.file.isEmpty())
            continue;
        if (auto valid=clipGain::validate(clip);valid.failed())
        {
            issues.addIfNotAlreadyThere(valid.getErrorMessage());
            continue;
        }
        if (auto valid = comp::validate(clip); valid.failed())
        {
            issues.addIfNotAlreadyThere(valid.getErrorMessage());
            continue;
        }
        auto gainStage=std::make_shared<gainRender::Stage>(clip);
        auto region = [&](const std::shared_ptr<SourceAudio> &src, double offset) -> Region &
        {
            const double first = offset * src->rate;
            if (std::abs(first - std::round(first)) >= 1.e-7)
                fractional(src);
            regions.push_back({clip.beat, clip.beat + clip.length, offset, src});
            regions.back().gainStage=gainStage;
            return regions.back();
        };
        if(elasticAudio::needsPreparation(clip,conductor))
        {
            elasticAudio::Asset prepared;
            const auto* ready=staged?staged->find(session,clip):nullptr;
            if(ready)prepared=*ready;
            else if(auto r=elasticAudio::prepare(session,conductor,clip,prepared,cancel,hashes);r.failed())
            {
                issues.addIfNotAlreadyThere(r.getErrorMessage());
                continue;
            }
            if(auto issue=elasticAudio::prepareRate(prepared,renderRate,cancel);issue.failed())
            {
                issues.addIfNotAlreadyThere(issue.getErrorMessage());
                continue;
            }
            if(loaded)loaded->remember(session,clip,prepared);
            auto audio=std::make_shared<SourceAudio>();
            audio->elasticCanonical=std::move(prepared.source);
            audio->elasticDevice=prepared.audio;
            audio->mapped=std::move(prepared.audio);
            if(!audio->mapped)
            {
                issues.addIfNotAlreadyThere("Cannot read prepared elastic clip: "+clip.name);
                continue;
            }
            audio->rate=audio->mapped->sampleRate;audio->frames=audio->mapped->lengthInSamples;
            audio->channels=int(audio->mapped->numChannels);
            auto& r=region(audio,0.);
            r.elasticOriginSeconds=prepared.originSeconds;
            continue;
        }
        if (clip.takes.empty())
        {
            const auto source = loadSource(clip.file);
            if (source && source->frames > 0)
            {
                const bool anchored=clip.gain.sourceAnchor>=0. && !clip.elastic.enabled;
                auto& r=region(source,anchored?clip.gain.sourceAnchor:clip.offset);
                r.anchoredPlain=anchored;r.clipOffset=clip.offset;r.anchor=clip.gain.sourceAnchor;
            }
            continue;
        }
        std::vector<std::shared_ptr<SourceAudio>> media;
        std::vector<double> fileEnds;
        for (const auto &take : clip.takes)
        {
            const auto src = loadSource(take.file);
            media.push_back(src);
            const double available = src && src->frames > 0 ? src->frames / src->rate - take.offset : 0.;
            fileEnds.push_back(take.start + std::max(0., available));
        }
        for (const auto &slice : comp::audioSlices(clip, fileEnds))
        {
            const auto &take = clip.takes[slice.take];
            const auto &src = media[slice.take];
            auto &r = region(src, clip.compOrigin - take.start + take.offset);
            r.slice = slice;
            r.anchor = clip.compOrigin;
            r.clipOffset = clip.offset;
            // Resampler history is also confined to this pass of the immutable source.
            auto sourceFrame = [&](double seconds) -> Frame
            { return std::clamp<Frame>((Frame)std::ceil(seconds * src->rate - 1.e-7), 0, src->frames); };
            r.sourceFirst = sourceFrame(take.offset);
            r.sourceEnd = take.length < 0 ? src->frames : sourceFrame(take.offset + take.length);
        }
    }
}
void placeRegions(std::vector<Region> &regions, const ScoreClock &clock)
{
    for (auto &region : regions)
        region.prepare(clock);
    std::stable_sort(regions.begin(), regions.end(),
                     [](const auto &a, const auto &b) { return a.begin < b.begin; });
    Frame latest = 0;
    for (auto &region : regions)
        region.gainStage->members.clear();
    for (size_t i = 0; i < regions.size(); ++i)
    {
        auto &region = regions[i];
        auto &stage = *region.gainStage;
        region.latestFinish = latest = std::max(latest, region.finish);
        if (stage.members.empty())
            stage.prepare(clock.map, clock.rate, clock.frame(stage.beat), clock.frame(stage.beat + stage.length));
        const auto end =
            stage.members.empty() ? region.finish : std::max(region.finish, stage.members.back().latestEnd);
        stage.members.push_back({i, end});
    }
}
struct BoundParameter {
    juce::AudioProcessorParameter* parameter = nullptr;
    int index = -1, steps = 0;
    float initial = 0, lastTarget = -1, lastObserved = -1;
    bool holdInitial=false;
    std::vector<Point> points;
};
// A routed key is the track's source (after its instrument, before effects and fader).
// Taking it here also permits mutual source keys without an audio feedback cycle.
struct SourceTap {
    Audio samples;
    int latency = 0;
    bool needed = false;
};
struct DelayLine
{
    Audio data;
    int cursor = 0;
    void clear()
    {
        data.clear();
        cursor = 0;
    }
    void addTo(Audio &dest, const Audio &src, juce::SmoothedValue<float> &gain, bool active, const float *envelope,
               float balance, const float *balanceEnvelope)
    {
        const int n = src.getNumSamples(), length = data.getNumSamples();
        const bool balanceActive = balanceEnvelope || balance != 0.f;
        if (!length && !gain.isSmoothing() && (!active || (!envelope && !balanceEnvelope)))
        {
            const float g = active ? gain.getCurrentValue() : 0.f;
            if (g != 0.f)
                for (int c = 0; c < 2; ++c)
                    dest.addFrom(c, 0, src, c, 0, n, g * (1.f - std::max(0.f, c == 0 ? balance : -balance)));
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            const float level = gain.getNextValue() * (envelope ? envelope[i] : 1.f);
            const float pan = balanceEnvelope ? automation::panFromUnit(balanceEnvelope[i]) : balance;
            for (int c = 0; c < 2; ++c)
            {
                float sample = src.getSample(c, i);
                if (length)
                    std::swap(data.getWritePointer(c)[cursor], sample);
                if (active)
                {
                    sample *= level;
                    if (balanceActive)
                        sample *= 1.f - std::max(0.f, c == 0 ? pan : -pan);
                    dest.addSample(c, i, sample);
                }
            }
            if (length && ++cursor == length)
                cursor = 0;
        }
    }
    void process(Audio &audio)
    {
        const int length = data.getNumSamples();
        if (length == 0)
            return;
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                std::swap(audio.getWritePointer(ch)[i], data.getWritePointer(ch)[cursor]);
            if (++cursor == length)
                cursor = 0;
        }
    }
};
struct Slot {
    ProjectDevice status;
    juce::String id, instanceId;
    bool bypass = false;
    bool acceptsOrderedMidiFlush = false;
    mutable std::uint64_t samplerRevision=0;
    mutable std::vector<float> samplerControls;
    mutable juce::String cachedSamplerState;
    std::unique_ptr<juce::AudioProcessor> instance;
    std::vector<BoundParameter> lanes;
    std::vector<unsigned char> controlled;
    int upstreamLatency = 0, gestureCount = 0, reportedLatency = 0;
    const std::atomic<bool>* gestures = nullptr;
    int keyIndex = -1;
    SourceTap* tap = nullptr;
    Audio keyWork;
    // One process buffer for all physical instrument outputs. The borrowed view
    // keeps its channel-pointer table across tempo and automation subdivisions.
    Audio outputWork, processView;
    DelayLine mainAlignment, keyAlignment;
};
thread_local bool writingAutomation = false;

bool automatable(const juce::AudioProcessorParameter& p) {
    return p.isAutomatable() && (static_cast<unsigned>(p.getCategory()) >> 16) != 2;
}
juce::String stableId(const juce::AudioProcessorParameter& p) {
    if (auto* hosted = dynamic_cast<const juce::HostedAudioProcessorParameter*>(&p)) {
        auto id = hosted->getParameterID();
        if (id.isNotEmpty()) return id;
    }
    return "legacy-index:" + juce::String(p.getParameterIndex()) + ":" + p.getName(256);
}
void describeGroup(const juce::AudioProcessorParameterGroup& group, const juce::String& path,
                   std::vector<ParameterInfo>& result) {
    for (const auto* child : group) {
        if (auto* subgroup = child->getGroup()) {
            const auto name = subgroup->getName();
            describeGroup(*subgroup, name.isEmpty() ? path : path.isEmpty() ? name : path + " / " + name, result);
        } else if (auto* p = child->getParameter(); p && automatable(*p)) {
            result.push_back({stableId(*p), p->getName(256), p->getLabel(), p->getParameterIndex(), p->getValue(), path, p->isBoolean() || p->isDiscrete()});
        }
    }
}
struct BusEffects {
    std::vector<Slot> inserts, post;

    template<typename F> void visit(F&& f) {
        for (auto& slot : inserts) if (slot.instance) f(*slot.instance);
        for (auto& slot : post) if (slot.instance) f(*slot.instance);
    }

    Slot* at(int slot) {
        auto& chain = isPostSlot(slot) ? post : inserts;
        const int i = isPostSlot(slot) ? postSlotIndex(slot) : slot;
        return juce::isPositiveAndBelow(i, (int) chain.size()) ? &chain[(size_t) i] : nullptr;
    }
};

struct RouteSend
{
    juce::String targetId;
    int target = -1;
    float gain = .5f, balance = 0.f;
    bool pre = false, enabled = true, permitted = true;
    std::vector<Point> automation, balanceAutomation;
    std::vector<float> envelope, balanceEnvelope;
    bool hasAutomatedLevel = false, balanceMoves = false;
    bool feeds() const { return enabled && (gain > 0 || hasAutomatedLevel); }
    static std::vector<Point> curve(std::vector<Point> points, float maximum)
    {
        points.erase(std::remove_if(points.begin(), points.end(), [](const auto &p) {
                         return p.beat < 0 || !std::isfinite(p.beat) || !std::isfinite(p.value);
                     }), points.end());
        for (auto &p : points)
            p.value = juce::jlimit(0.f, maximum, p.value);
        std::stable_sort(points.begin(), points.end(),
                         [](const auto &a, const auto &b) { return a.beat < b.beat; });
        return points;
    }
    static bool positive(const std::vector<Point>& points)
    {
        return std::any_of(points.begin(), points.end(), [](const auto &p) { return p.value > 0; });
    }
    void read(const Send &config)
    {
        pre = config.preFader;
        enabled = config.enabled;
        gain = juce::jlimit(0.f, 2.f, config.gain);
        balance = juce::jlimit(-1.f, 1.f, config.balance);
        automation = curve(config.automation, 2.f);
        balanceAutomation = curve(config.balanceAutomation, 1.f);
        hasAutomatedLevel = positive(automation);
    }
    DelayLine preDelay, postDelay;
    juce::SmoothedValue<float> preGain, postGain, balanceControl;
    const float* movingBalance() const
    {
        return balanceMoves ? balanceEnvelope.data() : nullptr;
    }
    void levels(bool snap)
    {
        const float base = automation.empty() ? gain : 1.f;
        const auto a = enabled && pre ? base : 0.f, b = enabled && !pre ? base : 0.f;
        if (snap)
        {
            preGain.setCurrentAndTargetValue(a);
            postGain.setCurrentAndTargetValue(b);
            balanceControl.setCurrentAndTargetValue(automation::panToUnit(balance));
        }
        else
        {
            preGain.setTargetValue(a);
            postGain.setTargetValue(b);
            balanceControl.setTargetValue(automation::panToUnit(balance));
        }
    }
};

// State belongs to one instrument. Preview messages never enter the shared live input buffer.
struct PianoPreview
{
    std::array<std::array<unsigned short, 128>, 16> held{};
    std::array<unsigned char, 16> pedals{};
    std::uint64_t requested = 0, sounding = 0;
    int pitch = 60, channel = 1, soundingPitch = 60, soundingChannel = 1;
    float velocity = .8f;
    bool mpe = false;
    double tailSeconds = 0;
    Frame releasedAt = -1, tailEnd = -1;
    bool pending() const noexcept
    {
        return requested || sounding;
    }
    bool pedalHeld() const
    {
        return pedals[(size_t)channel - 1] != 0 || (mpe && (pedals.front() != 0 || pedals.back() != 0));
    }
    void release(juce::MidiBuffer &midi, int offset)
    {
        if (sounding)
            midi.addEvent(juce::MidiMessage::noteOff(soundingChannel, soundingPitch), offset);
        sounding = 0;
    }
    void reconcile(juce::MidiBuffer &midi, int offset)
    {
        if (sounding && sounding != requested)
            release(midi, offset);
        if (requested && !sounding && !pedalHeld() && !held[(size_t)channel - 1][(size_t)pitch])
        {
            sounding = requested;
            soundingChannel = channel;
            soundingPitch = pitch;
            midi.addEvent(juce::MidiMessage::noteOn(channel, pitch, velocity), offset);
        }
    }
    void input(juce::MidiBuffer &midi, const juce::MidiMessageMetadata &event)
    {
        const auto *data = event.data;
        if (event.numBytes == 3 && data[0] >= 0x80 && data[0] < 0xf0)
        {
            const int ch = (data[0] & 15) + 1, status = data[0] & 0xf0, num = data[1], value = data[2];
            if (num < 128 && (status == 0x80 || status == 0x90))
            {
                auto &count = held[(size_t)ch - 1][(size_t)num];
                if (status == 0x90 && value > 0)
                {
                    // Transfer a matching note to the hardware performer before its note-on.
                    // The later mouse-up must never release the hardware attack.
                    if (sounding && soundingChannel == ch && soundingPitch == num)
                        release(midi, event.samplePosition);
                    if (count < USHRT_MAX)
                        ++count;
                }
                else if (count > 0)
                    --count;
            }
            else if (status == 0xb0)
            {
                auto &pedal = pedals[(size_t)ch - 1];
                const int mask = (num == 64 ? 1 : num == 66 ? 2 : num == 69 ? 4 : 0);
                if (mask)
                {
                    if (value >= 64)
                        pedal |= (unsigned char)mask;
                    else
                        pedal &= (unsigned char)~mask;
                    // Stop only our own voice before a real sustain/sostenuto latch can catch it.
                    if (sounding && pedalHeld())
                        release(midi, event.samplePosition);
                }
                if (num == 120 || num == 123)
                {
                    held[(size_t)ch - 1].fill(0);
                    if (ch == channel || (mpe && (ch == 1 || ch == 16)))
                    {
                        release(midi, event.samplePosition);
                        requested = 0;
                    }
                }
                if (num == 121)
                    pedal = 0;
            }
        }
        midi.addEvent(event.data, event.numBytes, event.samplePosition);
        if (requested)
            reconcile(midi, event.samplePosition);
    }
};
struct Channel
{
    struct Outlet
    {
        int bus=0, strip=-1, offset=0, width=0;
        std::shared_ptr<SourceAudio> print, lead;
    };
    std::vector<Outlet> outlets;
    std::vector<InstrumentBusInfo> buses;
    int instrumentOwner=-1;
    juce::String id;
    std::vector<Region> regions;
    std::uint64_t gainToken=0,gainEpoch=1;
    elasticAudio::Snapshot loadedElastic;
    MidiTimeline performance,previousPerformance;
    juce::MidiBuffer cycleRelease,cycleChase;
    std::array<std::bitset<258>,16> cycleControllers{};
    bool cycleInput=false,cycleEdge=false;
    MidiTimeline::Cursor lastDelivered;
    juce::MidiBuffer editMessages;
    bool midiChannel=false,audioChannel=false,editPending=false,frozen=false;
    juce::SmoothedValue<float> inputBlend;
    AudioInputRoute inputRoute, retiringInputRoute;
    juce::SmoothedValue<float> inputRouteBlend{1.f};
    std::shared_ptr<SourceAudio> frozenMain,frozenKey,mainLead,keyLead;
    bool keepPrintClock=false;
    std::shared_ptr<const freezeRender::Playback> print;
    int printDelay=0,keyDelay=0;
    double frozenStart=0.;
    Frame freezeCutoff=std::numeric_limits<Frame>::max();
    std::unique_ptr<PianoPreview> piano;
    std::vector<Point> automation, panAutomation;
    bool shapedVolume=false;
    BusEffects effects;
    std::vector<RouteSend> sends;
    // A print can omit unrelated devices, while their authored solo routing
    // still determines the input to a group used as a sidechain.
    std::vector<int> printSoloSends,printSoloKeys;
    int primary = -1;
    bool summingBus = false, process = true, direct = true, soloContributor = false, primaryPermitted = true;
    Slot instrument;
    SourceTap tap;
    DelayLine alignment;
    int preFaderLatency = 0, outputLatency = 0;
    float gain = 1, pan = 0, peak[2]{};
    bool muted = false, solo = false, armed = false, panic = false;
};

struct Head final : juce::AudioPlayHead {
    PositionInfo info;
    juce::Optional<PositionInfo> getPosition() const override { return info; }
};

juce::Result configureInstrumentOutputs(juce::AudioProcessor& p,const std::vector<int>& requested)
{
    using Set=juce::AudioChannelSet;
    auto layout=p.getBusesLayout();
    if(layout.outputBuses.isEmpty())return juce::Result::fail("The instrument has no audio outputs.");
    for(int i:requested)
        if(i<=0 || i>=layout.outputBuses.size())
            return juce::Result::fail(p.getName()+" does not provide output bus "+juce::String(i)+".");
    auto preferred=[&](int i)
    {
        auto set=p.getBus(false,i)->getLastEnabledLayout();
        if(set.isDisabled())set=p.getBus(false,i)->getDefaultLayout();
        return set.size()==1?Set::mono():Set::stereo();
    };
    for(int i=0;i<layout.outputBuses.size();++i)
        layout.outputBuses.set(i,i==0 || std::find(requested.begin(),requested.end(),i)!=requested.end()
                                     ?preferred(i):Set::disabled());
    // A number of instruments advertise only their default speaker arrangement,
    // but accept the same selected bus set in mono or stereo.
    auto apply=[&] {return p.setBusesLayout(layout) && p.getBusesLayout()==layout;};
    if(apply())return juce::Result::ok();
    for(const auto fallback:{Set::stereo(),Set::mono()})
    {
        for(int i=0;i<layout.outputBuses.size();++i)
            if(!layout.outputBuses[i].isDisabled())layout.outputBuses.set(i,fallback);
        if(apply())return juce::Result::ok();
    }
    return juce::Result::fail(p.getName()+" could not activate the requested instrument outputs.");
}

Slot loadSlot(const PluginSlot& settings, juce::AudioPluginFormatManager& formats,
              const juce::Array<juce::PluginDescription>& known, double rate, int block, juce::StringArray& errors,
              const juce::File& project,const std::vector<int>* instrumentBuses=nullptr) {
    Slot slot;
    slot.id=settings.identifier;slot.instanceId=settings.instanceId;slot.bypass=settings.bypass;
    if(slot.id.isEmpty())return slot;
    auto match=projectDevices::resolve(settings,slot.id,known);
    auto fail=[&](DeviceAvailability status,const juce::String& detail){
        slot.status=match.device;slot.status.availability=status;slot.status.detail=detail;
        // A deliberately bypassed processor is not part of the signal being delivered.
        if(!slot.bypass)errors.addIfNotAlreadyThere(projectDevices::diagnostic(slot.status));
        slot.instance.reset();
    };
    if(match.device.availability==DeviceAvailability::native)slot.instance=createBuiltin(slot.id);
    else if(match.candidate)
    {
        const auto& desc=*match.candidate;
        juce::String issue;
        auto instance=formats.createPluginInstance(desc,rate,block,issue);
        if(!instance){fail(DeviceAvailability::failed,issue.isEmpty()?"Could not instantiate the selected VST3.":issue);return slot;}
        if(auto valid=projectDevices::verifyInstance(*instance,settings,match);valid.failed())
        {fail(match.device.availability,valid.getErrorMessage());return slot;}
        slot.acceptsOrderedMidiFlush=desc.manufacturerName=="Undercut" && desc.name=="Vector Poly" &&
                                      uint32_t(desc.uniqueId)==0xbe4f3aa8u;
        slot.instance=std::move(instance);
    }
    if(!slot.instance){fail(match.device.availability,match.device.detail);return slot;}
    slot.status=match.device;
    auto& p = *slot.instance;
    p.disableNonMainBuses();
    auto layout = p.getBusesLayout();
    if (!layout.inputBuses.isEmpty()) layout.inputBuses.set(0, juce::AudioChannelSet::stereo());
    if (!layout.outputBuses.isEmpty()) layout.outputBuses.set(0, juce::AudioChannelSet::stereo());
    p.setBusesLayout(layout);
    if(settings.sidechainTrackId.isNotEmpty()){
        bool routed=false;
        if(p.getBusCount(true)>1){
            for(auto keyLayout:{juce::AudioChannelSet::stereo(),juce::AudioChannelSet::mono()}){
                auto requested=p.getBusesLayout();requested.inputBuses.set(1,keyLayout);
                if(p.setBusesLayout(requested)){routed=true;break;}
            }
        }
        if(!routed){fail(DeviceAvailability::failed,"Cannot enable sidechain on "+p.getName());return slot;}
    }
    const int keyInputs = p.getBusCount(true)>1 ? p.getChannelCountOfBus(true,1) : 0;
    if (p.getMainBusNumInputChannels()>2 || keyInputs>2 ||
        (keyInputs>0 && p.getMainBusNumInputChannels()!=p.getMainBusNumOutputChannels()) ||
        p.getTotalNumInputChannels()!=p.getMainBusNumInputChannels()+keyInputs ||
        (!instrumentBuses && (p.getTotalNumOutputChannels()!=p.getMainBusNumOutputChannels() ||
                              p.getTotalNumOutputChannels()>2 || p.getTotalNumOutputChannels()==0))) {
        fail(DeviceAvailability::failed,"Unsupported bus arrangement for "+p.getName());
        return slot;
    }
    juce::MemoryBlock bytes;
    if (settings.state.isNotEmpty())
    {
        // JUCE's decoder trusts the decimal length header. Verify its relationship to the already-loaded
        // payload before allowing that header to determine the allocation.
        const auto dot=settings.state.indexOfChar('.');
        const auto length=dot>0 && dot<=10?settings.state.substring(0,dot):juce::String{};
        const auto bytesExpected=length.getLargeIntValue();
        const bool encoded=length.isNotEmpty() && length.containsOnly("0123456789") &&
            bytesExpected>=0 && bytesExpected<=std::numeric_limits<int>::max()/8 &&
            settings.state.getNumBytesAsUTF8()==size_t(dot+1+(bytesExpected*8+5)/6) &&
            settings.state.containsOnly(".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+");
        if(!encoded || !bytes.fromBase64Encoding(settings.state))
        {fail(DeviceAvailability::failed,"Invalid saved processor-state encoding.");return slot;}
    }
    else if(settings.samplerState)
    {
        if(auto r=samplerFiles::read(project,*settings.samplerState,bytes);r.failed())
        {fail(DeviceAvailability::failed,r.getErrorMessage());return slot;}
    }
    if(bytes.getSize()!=0)
    {
        if(dynamic_cast<meridian::Processor*>(&p))
            if(auto r=meridian::validateState(bytes.getData(),bytes.getSize());r.failed())
            {fail(DeviceAvailability::failed,r.getErrorMessage());return slot;}
        p.setStateInformation(bytes.getData(),int(bytes.getSize()));
    }
    if(instrumentBuses)
        if(auto result=configureInstrumentOutputs(p,*instrumentBuses);result.failed())
        {fail(DeviceAvailability::failed,result.getErrorMessage());return slot;}
    slot.status.loaded=true;
    return slot;
}

void saveSlot(const Slot& slot, PluginSlot& target, const juce::String& fallback = {}, const PluginSlot* previewState = nullptr) {
    if (!slot.instance || slot.id != (target.identifier.isEmpty() ? fallback : target.identifier)
        || slot.instanceId != target.instanceId) return;
    if(target.classId.isNotEmpty() && !target.classId.equalsIgnoreCase(slot.status.classId))return;
    if(slot.status.availability==DeviceAvailability::available)
    {
        target.classId=slot.status.classId;target.deviceName=slot.status.name;target.manufacturer=slot.status.manufacturer;
    }
    if (previewState && previewState->instanceId == slot.instanceId)
    {
        target.state = previewState->state;
        return;
    }
    auto* sampler=dynamic_cast<meridian::Processor*>(slot.instance.get());
    if(sampler)
    {
        const auto& controls=sampler->getParameters();
        const auto revision=sampler->revision();
        bool same=slot.samplerControls.size()==size_t(controls.size()) && revision==slot.samplerRevision &&
                  slot.cachedSamplerState.isNotEmpty();
        slot.samplerControls.resize(size_t(controls.size()));
        for(int i=0;i<controls.size();++i)
        {
            const float value=controls[i]->getValue();
            same &= slot.samplerControls[size_t(i)]==value;
            slot.samplerControls[size_t(i)]=value;
        }
        if(same){target.state=slot.cachedSamplerState;return;}
        slot.samplerRevision=revision;
    }
    juce::MemoryBlock bytes;
    slot.instance->getStateInformation(bytes);
    target.state = bytes.toBase64Encoding();
    if(sampler)slot.cachedSamplerState=target.state;
}

struct SliceContext {
    Head& head;
    juce::MidiBuffer& partMidi;
    juce::MidiBuffer& collectedMidi;
    Frame first;
    ScoreClock clock;
    bool running, wrapped;
    juce::Range<Frame> loop;
    double* clipBeats;
    RenderGraph::InputBlock input{};
    bool clipBeatsReady=false;

    const double* clipPositions(int frames)
    {
        if(!clipBeatsReady)
        {
            for(int i=0;i<frames;++i)
                clipBeats[i]=clock.map.secondsToBeat(double(first+i)/clock.rate);
            clipBeatsReady=true;
        }
        return clipBeats;
    }

    Frame contentTime(int offset, int latency) const {
        if (!running) return first;
        const auto source = first + offset - latency;
        if (!wrapped || loop.contains(source)) return source;
        const auto length = loop.getLength();
        return loop.getStart() + ((source - loop.getStart()) % length + length) % length;
    }
    int untilWrap(Frame at, int count) const {
        return wrapped ? (int)std::min<Frame>(count, loop.getEnd() - at) : count;
    }
};

// The ring output is on the return's compensated input clock. Evaluate both send taps on that
// clock so the envelope follows the musical sample through different insert/post-FX delays.
void sendEnvelope(const std::vector<Point>& points, float initial, float* output,
                  const SliceContext &ctx, int frames, int arrivalLatency)
{
    if (points.empty())
        return;
    const auto at = [&](const Point &p) { return ctx.clock.frame(p.beat); };
    int offset = 0;
    while (offset < frames)
    {
        const Frame frame = ctx.contentTime(offset, arrivalLatency);
        int n = ctx.untilWrap(frame, frames - offset);
        auto next = std::upper_bound(points.begin(), points.end(), frame,
                                     [&](Frame f, const Point &p) { return f < at(p); });
        const Frame left = next == points.begin() ? 0 : at(*(next - 1));
        const float a = next == points.begin() ? initial : (next - 1)->value;
        auto *out = output + offset;
        if (frame < 0 || next == points.end())
        {
            if (frame < 0 && ctx.running)
                n = (int)std::min<Frame>(n, -frame);
            std::fill_n(out, n, a);
        }
        else
        {
            const Frame right = at(*next);
            const double slope = (automation::arrival(*next) - a) / double(right - left);
            if (ctx.running)
                n = (int)std::min<Frame>(n, right - frame);
            const Point origin=next==points.begin()?Point{0.,a}:*(next-1);
            if(ctx.clock.constant && origin.interpolation==Interpolation::linear)
                for(int j=0;j<n;++j) out[j]=a+float(slope*(frame-left+(ctx.running?j:0)));
            else if(origin.interpolation==Interpolation::hold)
                std::fill_n(out,n,a);
            else
                for(int j=0;j<n;++j) out[j]=automation::value(origin,automation::arrival(*next),ctx.clock.fraction(origin,*next,frame+(ctx.running?j:0),left,right));
        }
        offset += n;
    }
}

Frame evaluateLane(BoundParameter& lane, Frame frame, const ScoreClock& clock, bool exact) {
    constexpr Frame quantum = 32;
    const auto at = [&](const Point& point) { return clock.frame(point.beat); };
    auto right = std::upper_bound(lane.points.begin(), lane.points.end(), frame,
        [&](Frame sample, const Point& point) { return sample < at(point); });
    const Frame leftFrame = right == lane.points.begin() ? 0 : at(*(right - 1));
    const float leftValue = right == lane.points.begin() ? lane.initial : (right - 1)->value;
    float value = leftValue;
    auto boundary = std::numeric_limits<Frame>::max();
    if (frame < 0) boundary = 0;
    else if (right != lane.points.end()) {
        const auto rightFrame = at(*right);
        boundary = rightFrame;
        if (leftValue != automation::arrival(*right) && rightFrame > leftFrame) {
            const Frame grid = frame - frame % quantum;
            const Frame sample = exact ? frame : std::max(leftFrame, grid);
            const Point origin=right==lane.points.begin()?Point{0.,lane.initial,lane.holdInitial?Interpolation::hold:Interpolation::linear}:*(right-1);
            value=automation::value(origin,automation::arrival(*right),clock.fraction(origin,*right,sample,leftFrame,rightFrame));
            if(origin.interpolation!=Interpolation::hold)boundary=std::min(boundary,grid+quantum);
        }
    }
    auto& parameter = *lane.parameter;
    if (lane.steps > 1) value = std::round(value * (lane.steps - 1)) / (lane.steps - 1);
    const float current = parameter.getValue();
    if (value != lane.lastTarget || current != lane.lastObserved) {
        if (std::abs(current - value) > 1.e-7f) {
            juce::ScopedValueSetter<bool> suppress(writingAutomation, true);
            parameter.setValueNotifyingHost(value);
        }
        lane.lastTarget = value;
        lane.lastObserved = parameter.getValue();
    }
    return boundary;
}

Frame applyLanes(Slot& slot, Frame at, const ScoreClock& clock, bool exact) {
    auto next = std::numeric_limits<Frame>::max();
    for (auto& lane : slot.lanes) {
        if(juce::isPositiveAndBelow(lane.index,(int)slot.controlled.size()) && slot.controlled[(size_t)lane.index])continue;
        if (slot.gestures && juce::isPositiveAndBelow(lane.index, slot.gestureCount)
            && slot.gestures[lane.index].load(std::memory_order_acquire)) continue;
        next = std::min(next, evaluateLane(lane, at, clock, exact));
    }
    return next;
}

// VST3 has separate parameter queues for CC/pitch/channel pressure and a separate note event list.
// A generated state transaction can therefore be reordered even when the original MidiBuffer is ordered.
// The same ordering matters for authored SMF transactions. Ordinary CC and note traffic stays in one call.
class OrderedMidiGroups
{
  public:
    OrderedMidiGroups(const juce::MidiBuffer &midi, bool enabled) : iterator(midi.begin()), end(midi.end())
    {
        if (enabled && !midi.isEmpty())
            next();
    }
    int offset() const noexcept
    {
        return position;
    }
    void deliver(juce::AudioProcessor &proc, Audio &zero, juce::MidiBuffer &scratch)
    {
        std::array<std::bitset<130>, 16> parameters{};
        bool notes = false;
        scratch.clear();
        auto flush = [&]
        {
            if (!scratch.isEmpty())
            {
                proc.processBlock(zero, scratch);
                scratch.clear();
            }
            notes = false;
            for (auto &used : parameters)
                used.reset();
        };
        for (auto it = begin; it != iterator; ++it)
        {
            const auto event = *it;
            const auto status = event.data[0] & 0xf0;
            const int cc = status == 0xb0 && event.numBytes == 3 ? int(event.data[1])
                           : status == 0xd0                      ? 128
                           : status == 0xe0                      ? 129
                                                                 : -1;
            if (cc >= 0)
            {
                auto &seen = parameters[size_t(event.data[0] & 15)];
                // The controller queues keep first-seen order, but repeated IDs become one queue.
                // Queue parameters before notes in each packet, and never reuse a parameter ID.
                if (notes || seen.test(size_t(cc)))
                    flush();
                seen.set(size_t(cc));
            }
            else
                notes = true;
            scratch.addEvent(event.data, event.numBytes, 0);
        }
        flush();
        next();
    }

  private:
    void next()
    {
        position = std::numeric_limits<int>::max();
        while (iterator != end)
        {
            begin = iterator;
            const auto at = (*begin).samplePosition;
            ++iterator;
            if (iterator == end || (*iterator).samplePosition != at)
                continue;
            int protocol = 0, pedals = 0, notes = 0;
            bool shortMessages = true;
            iterator = begin;
            do
            {
                const auto e = *iterator;
                shortMessages &= e.numBytes > 0 && e.numBytes <= 3;
                const auto status = e.numBytes > 0 ? (e.data[0] & 0xf0) : 0;
                if (e.numBytes == 3 && status == 0xb0)
                {
                    const auto n = e.data[1];
                    protocol += n == 6 || n == 38 || (n >= 96 && n <= 101);
                    pedals += n == 64 || n == 66;
                }
                notes += status == 0x80 || status == 0x90;
                ++iterator;
            } while (iterator != end && (*iterator).samplePosition == at);
            if (at >= 0 && shortMessages && (protocol + pedals > 1 || (notes > 0 && protocol + pedals > 0)))
            {
                position = at;
                return;
            }
        }
    }
    juce::MidiBufferIterator iterator, end, begin;
    int position = std::numeric_limits<int>::max();
};

void runSlot(Slot& slot, Audio& audio, juce::MidiBuffer& midi, SliceContext& ctx) {
    if (!slot.instance || slot.bypass) return;
    auto& proc = *slot.instance;
    const int channels = std::max(proc.getTotalNumInputChannels(), proc.getTotalNumOutputChannels());
    const int frames = audio.getNumSamples();
    std::array<float*,4> pointers {audio.getWritePointer(0),audio.getWritePointer(1),nullptr,nullptr};
    const bool wide=slot.outputWork.getNumChannels()>0;
    if(wide)slot.outputWork.clear(0,frames);
    if (slot.keyWork.getNumChannels() > 0) {
        const int main = proc.getMainBusNumInputChannels(), keys=proc.getChannelCountOfBus(true,1);
        if (keys>0) {
            slot.mainAlignment.process(audio);
            Audio key(slot.keyWork.getArrayOfWritePointers(),keys,frames);
            if (!slot.tap)key.clear();
            else if(keys==1){
                key.copyFrom(0,0,slot.tap->samples,0,0,frames);
                key.addFrom(0,0,slot.tap->samples,1,0,frames);key.applyGain(.5f);
            }else for(int c=0;c<keys;++c)key.copyFrom(c,0,slot.tap->samples,c,0,frames);
            slot.keyAlignment.process(key);
            for(int c=0;c<keys;++c)
                if(wide)slot.outputWork.copyFrom(main+c,0,key,c,0,frames);
                else pointers[(size_t)(main+c)]=key.getWritePointer(c);
        }
    }
    if(wide)
        for(int c=0;c<proc.getMainBusNumInputChannels();++c)
            slot.outputWork.copyFrom(c,0,audio,c,0,frames);
    auto* const* samples=wide?slot.outputWork.getArrayOfWritePointers():pointers.data();
    auto& bus=slot.processView;
    OrderedMidiGroups ordered(midi,slot.acceptsOrderedMidiFlush);
    bool split = false;
    for (int start = 0; start < frames;) {
        const Frame at = ctx.contentTime(start, slot.upstreamLatency);
        int count = ctx.untilWrap(at, frames - start);
        if (ctx.running && !slot.lanes.empty()) {
            const auto next = applyLanes(slot, at, ctx.clock, false);
            if (next < at + count) count = (int)(next - at);
        }
        if(ctx.running)count=ctx.clock.slice(at,count);
        ctx.clock.position(ctx.head.info,at);
        const bool flushed=ordered.offset()==start;
        if(flushed)
        {
            bus.setDataToReferTo(samples,channels,start,0);
            ordered.deliver(proc,bus,ctx.partMidi);
        }
        count=std::min(count,ordered.offset()-start);
        bus.setDataToReferTo(samples,channels,start,count);
        if (count == frames && !flushed) {
            proc.processBlock(bus, midi);
        } else {
            if (!split) { ctx.collectedMidi.clear(); split = true; }
            ctx.partMidi.clear();
            const int skip=flushed?1:0;
            ctx.partMidi.addEvents(midi,start+skip,count-skip,-start);
            proc.processBlock(bus, ctx.partMidi);
            ctx.collectedMidi.addEvents(ctx.partMidi, 0, count, start);
        }
        if(!wide && proc.getTotalNumOutputChannels()==1)audio.copyFrom(1,start,audio,0,start,count);
        start += count;
    }
    if(wide)
        for(int c=0;c<2;++c)
            audio.copyFrom(c,0,slot.outputWork,std::min(c,proc.getMainBusNumOutputChannels()-1),0,frames);
    if (split) midi.swapWith(ctx.collectedMidi);
}

int latencyOf(const Slot& slot) { return slot.instance && !slot.bypass ? slot.instance->getLatencySamples() : 0; }

void runChain(std::vector<Slot>& chain, Audio& audio, juce::MidiBuffer& midi, SliceContext& ctx) {
    for (auto& slot : chain) runSlot(slot, audio, midi, ctx);
}

void saveChain(const std::vector<Slot>& chain, std::vector<PluginSlot>& target, const PluginSlot* previewState) {
    for (size_t i = 0; i < std::min(chain.size(), target.size()); ++i) saveSlot(chain[i], target[i], {}, previewState);
}

bool hasCurvature(const std::vector<Point>& points)
{
    return std::any_of(points.begin(),points.end(),[](const Point& p){return p.interpolation!=Interpolation::linear || p.incomingValue>=0.f;});
}

void updateChannel(Channel& ch, const Track& t) {
    ch.gain = t.gain; ch.pan = juce::jlimit(-1.f, 1.f, t.pan);
    ch.panAutomation = t.panAutomation;
    std::stable_sort(ch.panAutomation.begin(), ch.panAutomation.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    ch.muted = t.mute; ch.solo = t.solo;
    ch.panic = ch.panic || (ch.armed && !t.armed);
    ch.armed = t.armed;
    if (ch.automation.size() == t.automation.size() && std::equal(ch.automation.begin(), ch.automation.end(), t.automation.begin(),
            [](const Point& a, const Point& b) { return a == b; })) return;
    ch.automation = t.automation;
    ch.shapedVolume=hasCurvature(ch.automation);
    std::stable_sort(ch.automation.begin(), ch.automation.end(), [](auto a, auto b) { return a.beat < b.beat; });
}

void volumeFader(Channel& ch, Audio& audio,Frame first,const ScoreClock& clock,bool running, float pan) {
    const auto samplesPerBeat=clock.spb;
    const double beatStep=running?1./samplesPerBeat:0.;
    double beat=first/samplesPerBeat;
    const float balance[] { ch.gain * std::min(1.f, 1.f - pan), ch.gain * std::min(1.f, 1.f + pan) };
    if (ch.automation.empty()) {
        for (int c = 0; c < 2; ++c) audio.applyGain(c, 0, audio.getNumSamples(), balance[c]);
        return;
    }
    const auto& points = ch.automation;
    if(ch.shapedVolume || !clock.constant)
    {
        auto at=[&](const Point& p){return clock.frame(p.beat);};
        auto next=std::upper_bound(points.begin(),points.end(),first,[&](Frame f,const Point& p){return f<at(p);});
        auto* l=audio.getWritePointer(0);auto* r=audio.getWritePointer(1);
        for(int offset=0;offset<audio.getNumSamples();)
        {
            const auto f=first+(running?offset:0);
            while(next!=points.end() && at(*next)<=f)++next;
            const int left=audio.getNumSamples()-offset;
            const int n=running && next!=points.end()?int(std::min<Frame>(left,at(*next)-f)):left;
            const Point& p=next==points.begin()?points.front():*(next-1);
            const bool ramp=next!=points.begin() && next!=points.end() && p.interpolation!=Interpolation::hold;
            const auto start=at(p),width=ramp?at(*next)-start:1;
            for(int j=0;j<n;++j)
            {
                const float gain=ramp?automation::value(p,automation::arrival(*next),clock.fraction(p,*next,f+(running?j:0),start,start+width)):p.value;
                l[offset+j]*=balance[0]*gain;r[offset+j]*=balance[1]*gain;
            }
            offset+=n;
        }
        return;
    }
    auto next = std::upper_bound(points.begin(), points.end(), beat, [](double t, const Point& p) { return t < p.beat; });
    auto* left = audio.getWritePointer(0);
    auto* right = audio.getWritePointer(1);
    for (int i = 0; i < audio.getNumSamples(); ++i, beat += beatStep) {
        while (next != points.end() && next->beat <= beat) ++next;
        float gain;
        if (next == points.begin()) gain = next->value;
        else if (next == points.end()) gain = points.back().value;
        else {
            const auto& prev = *(next - 1);
            gain = automation::value(prev,automation::arrival(*next),(beat-prev.beat)/(next->beat-prev.beat));
        }
        left[i] *= balance[0] * gain;
        right[i] *= balance[1] * gain;
    }
}

void fader(Channel& ch, Audio& audio, Frame first, const ScoreClock& clock, bool running)
{
    if (ch.panAutomation.empty())
    {
        volumeFader(ch, audio, first, clock, running, ch.pan);
        return;
    }
    volumeFader(ch, audio, first, clock, running, 0.f);
    const auto& points = ch.panAutomation;
    const Point seed{0., automation::panToUnit(ch.pan)};
    const auto at = [&](const Point& point) { return clock.frame(point.beat); };
    auto right = std::upper_bound(points.begin(), points.end(), first, [&](Frame frame, const Point& point) {
        return frame < at(point);
    });
    auto* leftAudio = audio.getWritePointer(0);
    auto* rightAudio = audio.getWritePointer(1);
    for (int offset = 0; offset < audio.getNumSamples();)
    {
        const Frame frame = first + (running ? offset : 0);
        while (right != points.end() && at(*right) <= frame) ++right;
        const auto& left = right == points.begin() ? seed : *(right - 1);
        const auto start = at(left), edge = right == points.end() ? frame : at(*right);
        int count = audio.getNumSamples() - offset;
        if (running && frame < 0) count = int(std::min<Frame>(count, -frame));
        else if (running && right != points.end()) count = int(std::min<Frame>(count, edge - frame));
        const bool ramp = frame >= 0 && right != points.end() && left.interpolation != Interpolation::hold;
        for (int i = 0; i < count; ++i)
        {
            const auto unit = ramp ? automation::value(left, automation::arrival(*right),
                clock.fraction(left, *right, frame + (running ? i : 0), start, edge)) : left.value;
            const auto pan = automation::panFromUnit(unit);
            leftAudio[offset + i] *= std::min(1.f, 1.f - pan);
            rightAudio[offset + i] *= std::min(1.f, 1.f + pan);
        }
        offset += count;
    }
}

bool needsPrintClock(const Session& s, size_t index)
{
    auto active = [](const PluginSlot& slot) { return !slot.bypass && slot.identifier.isNotEmpty(); };
    if (std::any_of(s.masterInserts.begin(), s.masterInserts.end(), active) ||
        std::any_of(s.masterPostFx.begin(), s.masterPostFx.end(), active))
        return true;
    std::set<juce::String> reachable{s.tracks[index].id};
    for(const auto& track:s.tracks)
        if(track.type=="instrumentOutput" && track.instrumentSourceId==s.tracks[index].id)
            reachable.insert(track.id);
    bool grew = true;
    while (grew)
    {
        grew = false;
        for (const auto& track : s.tracks)
            if (reachable.count(track.id))
            {
                const auto from =
                    track.freeze ? std::min(track.freeze->insertIds.size(), track.inserts.size()) : 0;
                if (std::any_of(track.inserts.begin() + from, track.inserts.end(), active) ||
                    std::any_of(track.postFx.begin(), track.postFx.end(), active))
                    return true;
                if (track.outputId.isNotEmpty())
                    grew |= reachable.insert(track.outputId).second;
                for (const auto& send : track.sends)
                    grew |= reachable.insert(send.targetId).second;
            }
    }
    for (const auto& track : s.tracks)
    {
        const auto keyed = [&](const PluginSlot& slot)
        { return active(slot) && reachable.count(slot.sidechainTrackId); };
        const auto from = track.freeze ? std::min(track.freeze->insertIds.size(), track.inserts.size()) : 0;
        if (std::any_of(track.inserts.begin() + from, track.inserts.end(), keyed) ||
            std::any_of(track.postFx.begin(), track.postFx.end(), keyed))
            return true;
    }
    return false;
}
int printedDelay(const Channel& c, bool key, double rate)
{
    if (!c.keepPrintClock || !c.print)
        return 0;
    const auto& f = c.print->receipt;
    return int(std::llround((key ? f.keyLatencyFrames : f.mainLatencyFrames) * rate / f.sampleRate));
}
juce::Result linkFrozenOutputs(const freezeRender::Playback& print,std::vector<Channel::Outlet>& outlets,
                               std::vector<InstrumentBusInfo>& buses)
{
    buses={{0,"Main",2,true}};
    for(const auto& saved:print.receipt.outputs)
    {
        const auto assigned=std::find_if(outlets.begin(),outlets.end(),[&](const auto& item){return item.bus==saved.bus;});
        buses.push_back({saved.bus,saved.name,saved.channels,assigned!=outlets.end()});
    }
    for(auto& outlet:outlets)
    {
        auto found=print.outputs.find(outlet.bus);
        if(found==print.outputs.end() || !found->second.audio)
            return juce::Result::fail("Output "+juce::String(outlet.bus)+" is absent from the freeze. Thaw the source to activate it.");
        outlet.print=fromPrint(found->second.audio);
        outlet.lead=found->second.lead?fromPrint(found->second.lead):nullptr;
    }
    return juce::Result::ok();
}
void readFrozen(const Channel& ch, const std::shared_ptr<SourceAudio>& source,const std::shared_ptr<SourceAudio>& guard,
                Audio& dest, Audio& scratch, Frame first, const ScoreClock& clock, Frame cutoff)
{
    dest.clear();
    if (!source)
        return;
    const Frame origin = std::llround(ch.frozenStart * clock.rate), start = std::max(first, origin);
    const Frame end = std::min(first + dest.getNumSamples(), cutoff);
    const double step = source->rate / clock.rate;
    if (guard && first < origin)
    {
        const Frame guardStart = origin - std::llround(guard->frames / step);
        const Frame a = std::max(first, guardStart), b = std::min(end, origin);
        if (b > a)
            guard->add(dest, scratch, int(a - first), int(b - a), (a - guardStart) * step, step, 0,
                       guard->frames);
    }
    if (end <= start)
        return;
    source->add(dest, scratch, int(start - first), int(end - start), (start - origin) * step, step, 0,
                source->frames);
}

void readFrozenAtClock(const Channel& ch, bool key, Audio& dest, Audio& scratch, SliceContext& ctx,
                       const Channel::Outlet* outlet=nullptr)
{
    for (int offset = 0; offset < dest.getNumSamples();)
    {
        const auto at = ctx.contentTime(offset, key ? ch.keyDelay : ch.printDelay);
        const int count = ctx.untilWrap(at, dest.getNumSamples() - offset);
        Audio portion(dest.getArrayOfWritePointers(), dest.getNumChannels(), offset, count);
        readFrozen(ch,outlet?outlet->print:(key?ch.frozenKey:ch.frozenMain),
                   outlet?outlet->lead:(key?ch.keyLead:ch.mainLead),portion,scratch,at,ctx.clock,ch.freezeCutoff);
        offset += count;
    }
}

int cycleControllerIndex(const juce::MidiMessageMetadata& m) noexcept
{
    if (m.numBytes < 2)
        return -1;
    const auto status = m.data[0] & 0xf0;
    if (status == 0xb0)
        return m.data[1];
    if (status == 0xe0)
        return 128;
    if (status == 0xd0)
        return 129;
    if (status == 0xa0)
        return 130 + m.data[1];
    return -1;
}
void rememberCycleExpression(Channel& ch, const juce::MidiMessageMetadata& message) noexcept
{
    const auto i = cycleControllerIndex(message);
    if (i < 0 || i >= 258)
        return;
    auto& owned = ch.cycleControllers[message.data[0] & 15];
    owned.set(size_t(i));
    // RPN/NRPN selection and data entry must retain their joint ordering.
    if (i == 6 || i == 38 || (i >= 96 && i <= 101))
        for (int cc : {6, 38, 96, 97, 98, 99, 100, 101})
            owned.set(size_t(cc));
    if (i == 121)
        owned.reset();
}
void addClipOutput(Channel &ch, gainRender::Stage &gain, Audio &output, Audio &readBuffer, Audio &fadeBuffer,
                   Audio &clipBuffer, Frame first, SliceContext& context)
{
    const Frame a = std::max(first, gain.begin), b = std::min(first + output.getNumSamples(), gain.end);
    if (a >= b)
        return;
    const bool moving = gain.transitioning(a, ch.gainEpoch);
    const auto &shape = *gain.shape;
    if (!moving && shape.uniform && shape.scale == 0.f)
    {
        gain.lastGain = 0;
        gain.lastEnd = b;
        gain.lastEpoch = ch.gainEpoch;
        return;
    }
    Audio raw(clipBuffer.getArrayOfWritePointers(), 2, output.getNumSamples());
    raw.clear();
    auto member = std::upper_bound(gain.members.begin(), gain.members.end(), a,
                                   [](Frame f, const auto &item) { return f < item.latestEnd; });
    for (; member != gain.members.end(); ++member)
    {
        auto &r = ch.regions[member->index];
        if (r.begin >= b)
            break;
        r.add(raw, readBuffer, fadeBuffer, first);
    }
    const int start = int(a - first), count = int(b - a);
    if (!moving && shape.uniform)
    {
        for (int c = 0; c < 2; ++c)
            output.addFrom(c, start, raw, c, start, count, shape.scale);
        gain.lastGain = shape.scale;
    }
    else
    {
        const auto* beats=(!shape.uniform && (gain.warp.enabled || shape.needsMaterial))?
                              context.clipPositions(output.getNumSamples())+start:nullptr;
        gainRender::Stage::Cursor cursor;
        auto *l = output.getWritePointer(0, start);
        auto *r = output.getWritePointer(1, start);
        const auto *x = raw.getReadPointer(0, start);
        const auto *y = raw.getReadPointer(1, start);
        for (int i = 0; i < count; ++i)
        {
            const Frame at = a + i;
            float g = gain.value(at, beats?beats[i]:0., context.clock.rate,cursor);
            if (moving && at < gain.slewStart + gain.slewFrames)
            {
                const float t = float(at - gain.slewStart + 1) / gain.slewFrames;
                g = gain.slewFrom + (g - gain.slewFrom) * t;
            }
            l[i] += x[i] * g;
            r[i] += y[i] * g;
            gain.lastGain = g;
        }
    }
    gain.lastEnd = b;
    gain.lastEpoch = ch.gainEpoch;
}

void renderClipRegions(Channel& ch, Audio& buf, Audio& readBuffer, Audio& fadeBuffer, Audio& clipBuffer,
                       SliceContext& context)
{
    const auto first = context.first;
    const auto end = first + buf.getNumSamples();
    // latestFinish includes overlapping clips and keeps the seek independent of edit order.
    auto region = std::upper_bound(ch.regions.begin(), ch.regions.end(), first,
        [](Frame frame, const Region& r) { return frame < r.latestFinish; });
    ++ch.gainToken;
    for (; region != ch.regions.end() && region->begin < end; ++region)
    {
        auto& stage = *region->gainStage;
        if (stage.shape->neutral && !stage.transitioning(first, ch.gainEpoch))
        {
            // Keep the historical sample addition order for every untouched clip.
            region->add(buf, readBuffer, fadeBuffer, first);
        }
        else if (stage.lastToken != ch.gainToken)
        {
            stage.lastToken = ch.gainToken;
            addClipOutput(ch, stage, buf, readBuffer, fadeBuffer, clipBuffer, first, context);
        }
    }
}

void mixMonitoredInput(Channel& ch, Audio& buffer, AudioInputPlanes input, AudioInputPlanes retiring)
{
    if (ch.inputBlend.getTargetValue() == 0.f && !ch.inputBlend.isSmoothing())
        return;
    const auto count = buffer.getNumSamples();
    auto* left = buffer.getWritePointer(0);
    auto* right = buffer.getWritePointer(1);
    if (!retiring.left && !ch.inputBlend.isSmoothing())
    {
        juce::FloatVectorOperations::copy(left, input.left, count);
        juce::FloatVectorOperations::copy(right, input.right, count);
        return;
    }
    const auto blend = [](float from, float to, float mix) { return mix == 1.f ? to : from + mix * (to - from); };
    for (int i = 0; i < count; ++i)
    {
        const auto mix = ch.inputBlend.getNextValue();
        const auto routeMix = ch.inputRouteBlend.getNextValue();
        const auto x = retiring.left ? blend(retiring.left[i], input.left[i], routeMix) : input.left[i];
        const auto y = retiring.right ? blend(retiring.right[i], input.right[i], routeMix) : input.right[i];
        left[i] = blend(left[i], x, mix);
        right[i] = blend(right[i], y, mix);
    }
}

void renderSource(Channel& ch, Audio& buf, Audio& readBuffer, Audio& fadeBuffer, Audio& clipBuffer,juce::MidiBuffer& midi,
                  SliceContext& context, const juce::MidiBuffer* live, bool chase) {
    const auto first=context.first;
    const auto n=buf.getNumSamples();
    const auto beatSamples=context.clock.midiScale();
    const bool running=context.running;
    const bool replaceClips = ch.armed && context.input.monitor;
    const bool wasMonitoring = ch.inputBlend.getCurrentValue() > 0.f;
    AudioInputPlanes input, retiring;
    if (ch.audioChannel && context.input.inputs && (replaceClips || wasMonitoring))
    {
        input = context.input.inputs->select(ch.inputRoute).stereoSlice(context.input.offset);
        ch.inputBlend.setTargetValue(replaceClips && input.left ? 1.f : 0.f);
        if (ch.inputRouteBlend.isSmoothing())
        {
            retiring = context.input.inputs->select(ch.retiringInputRoute).stereoSlice(context.input.offset);
            if (!input.left && retiring.left)
            {
                // When the new route is unavailable, finish the fade back to the timeline on the old source.
                input = retiring;
                retiring = {};
            }
            else if (!retiring.left)
                ch.inputRouteBlend.setCurrentAndTargetValue(1.f);
        }
    }
    if (!input.left && wasMonitoring)
        ch.inputBlend.setCurrentAndTargetValue(0.f);
    buf.clear();midi.clear();
        if (ch.panic && ch.instrument.instance) {
            for (int midiChannel = 1; midiChannel <= 16; ++midiChannel)
            {
                midi.addEvent(juce::MidiMessage::allSoundOff(midiChannel), 0);
                midi.addEvent(juce::MidiMessage::allControllersOff(midiChannel), 0);
            }
            if(ch.piano){ch.piano->held={};ch.piano->pedals={};ch.piano->sounding=0;}
            ch.performance.resetControls(midi);
        }
        const bool atCycleEdge=ch.cycleEdge;
        if(atCycleEdge)
        {
            // Preserve hardware-held voices/controls across the wrap. Only end
            // and chase the sequencer at its two precompiled boundary positions.
            for(const auto* edge:{&ch.cycleRelease,&ch.cycleChase})for(auto item:*edge)
            {
                const auto m=item.getMessage();const int k=m.getChannel()-1;
                if(k>=0 && k<16)
                {
                    const auto lane=cycleControllerIndex(item);
                    if(lane>=0 && ch.cycleControllers[size_t(k)].test(size_t(lane)))continue;
                    if(ch.piano && m.isNoteOnOrOff() && ch.piano->held[size_t(k)][size_t(m.getNoteNumber())])continue;
                    if(ch.piano && m.isController() && (m.getControllerNumber()==64 || m.getControllerNumber()==66) &&
                       ch.piano->pedals[size_t(k)]!=0)continue;
                }
                midi.addEvent(m,0);
            }
            ch.cycleEdge=false;
        }
        const bool chaseNotes = !atCycleEdge && (chase || ch.panic);
        ch.panic = false;
        if(ch.editPending)
        {
            if(running && !chaseNotes)midi.addEvents(ch.editMessages,0,1,0);
            ch.editPending=false;
        }
        if(ch.piano && ch.piano->pending())ch.piano->reconcile(midi,0);
        if (running) {
            if (ch.inputBlend.getCurrentValue() != 1.f || ch.inputBlend.isSmoothing())
                renderClipRegions(ch, buf, readBuffer, fadeBuffer, clipBuffer, context);
            ch.performance.render(midi,first,n,beatSamples,chaseNotes);
        }
        if (input.left)
            mixMonitoredInput(ch, buf, input, retiring);
        if(ch.armed && live)
        {
            if(ch.cycleInput)for(auto event:*live)rememberCycleExpression(ch,event);
            if(ch.piano)for(auto event:*live)ch.piano->input(midi,event);
            else midi.addEvents(*live,0,n,0);
        }
        runSlot(ch.instrument,buf,midi,context);
}

}

namespace {
juce::StringArray midiUpdateTopology(const Session &s, bool includeEffectBypass = true, int omitRack = -2)
{
    juce::StringArray result;
    auto slot = [&](const PluginSlot &fx, bool includeBypass) {
        result.add(fx.instanceId);
        result.add(fx.identifier);
        result.add(fx.sidechainTrackId);
        if (includeBypass) result.add(fx.bypass ? "1" : "0");
    };
    auto chain = [&](const auto &slots) {
        result.add(juce::String(int(slots.size())));
        for (const auto &fx : slots)
            slot(fx, includeEffectBypass);
    };
    for (size_t index = 0; index < s.tracks.size(); ++index)
    {
        const auto& track = s.tracks[index];
        result.add(track.id);
        result.add(track.type);
        result.add(track.instrumentSourceId);
        result.add(juce::String(track.instrumentBus));
        result.add(track.outputId);
        result.add(track.instrument);
        slot(track.instrumentPlugin, true);
        if (int(index) != omitRack)
        {
            chain(track.inserts);
            chain(track.postFx);
        }
        result.add(juce::String(int(track.sends.size())));
        for (const auto &send : track.sends)
            result.add(send.targetId);
    }
    if (omitRack != -1)
    {
        chain(s.masterInserts);
        chain(s.masterPostFx);
    }
    return result;
}
} // namespace
struct RenderGraph::Data {
    juce::StringArray midiTopology, effectTopology;
    juce::File projectFolder;
    std::map<juce::String,std::shared_ptr<SourceAudio>> sources;
    std::shared_ptr<const ScoreSpec> score;
    ScoreClock clock(double hz) const {return score->clock(hz);}
    ScoreClock clock()const{return clock(rate);}
    double rate = 48000;
    int bars = 1, block = 512, stem = -1, totalLatency = 0;
    int pianoTrack=-1;
    bool drainingPiano=false;
    Frame auditionFrame=0, tailBudget=0, lastTailEnd=-1, quietFrames=0;
    bool offline = false, prepared = false, wrapped = false;
    juce::Range<double> songBeats, loopBeats;
    float master = 1, peak[2] {};
    Head head;
    struct DevicePreview
    {
        juce::String trackId, laneId;
        PluginSlot before;
        float value = 0;
    };
    std::optional<automation::CurvePreview::Kind> automationPreviewKind;
    std::optional<DevicePreview> automationDevicePreview;
    std::vector<Channel> tracks;
    std::vector<int> order;
    BusEffects masterEffects;
    LatencySnapshot latencySnapshot;
    std::atomic<size_t> midiCapacity{0};
    bool masterFeed = false;
    int freezeTapTrack=-1;
    std::function<void(const Audio&,const Audio&)> freezeSink;
    std::function<void(int,const Audio&,int)> freezeOutputSink;
    std::vector<int> masterKeys;
    std::function<void(int, const Audio &, bool)> feedSink;
    std::function<void(Frame, const Audio &)> preMasterSink;
    std::vector<double> measurePianoTails(const std::vector<int>& roots, bool all = false) const;
    void installPianoTails(const std::vector<double>&);
    void resetPianoTails() noexcept;
    bool matchesPrintedClocks(const Session& s) const
    {
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            const auto& ch = tracks[i];
            if (ch.frozen && ch.print &&
                (ch.print->receipt.mainLatencyFrames > 0 || ch.print->receipt.keyLatencyFrames > 0) &&
                ch.keepPrintClock != needsPrintClock(s, i))
                return false;
        }
        return true;
    }
    bool isolated() const { return stem >= 0 && !masterFeed; }
    void soloPolicy()
    {
        const bool anySolo =
            !isolated() && std::any_of(tracks.begin(), tracks.end(), [](const auto &ch) { return ch.solo; });
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            auto &ch = tracks[i];
            ch.direct = isolated() ? (int)i == stem : !anySolo || ch.solo;
            ch.soloContributor = anySolo && ch.solo && ch.summingBus;
        }
        if (anySolo)
        {
            auto destinations=[&](const Channel& ch,auto f)
            {
                if(freezeTapTrack>=0){for(int i:ch.printSoloSends)f(i);}
                else for(const auto& s:ch.sends)if(s.feeds())f(s.target);
            };
            for (int i : order)
            {
                auto &ch = tracks[(size_t)i];
                if (ch.direct && !ch.muted)
                {
                    if (ch.primary >= 0)
                        tracks[(size_t)ch.primary].direct = true;
                    destinations(ch,[&](int target){tracks[size_t(target)].direct=true;});
                }
            }
            auto keepKeys = [&](const BusEffects &bus)
            {
                for (const auto *chain : {&bus.inserts, &bus.post})
                    for (const auto &fx : *chain)
                        if (!fx.bypass && fx.keyIndex >= 0 && tracks[(size_t)fx.keyIndex].summingBus)
                            tracks[(size_t)fx.keyIndex].soloContributor = true;
            };
            for (int key : masterKeys)
                tracks[(size_t)key].soloContributor = true;
            for (auto i = order.rbegin(); i != order.rend(); ++i)
            {
                auto &ch = tracks[(size_t)*i];
                if (ch.primary >= 0 && !ch.muted && tracks[(size_t)ch.primary].soloContributor)
                    ch.soloContributor = true;
                if(!ch.muted)destinations(ch,[&](int target){if(tracks[size_t(target)].soloContributor)ch.soloContributor=true;});
                if (ch.direct || ch.soloContributor)
                {
                    if(freezeTapTrack>=0){for(int target:ch.printSoloKeys)tracks[size_t(target)].soloContributor=true;}
                    else keepKeys(ch.effects);
                }
            }
        }
        for (auto &ch : tracks)
        {
            ch.primaryPermitted = !ch.muted && (!anySolo || ch.direct ||
                                                (ch.primary >= 0 && tracks[(size_t)ch.primary].soloContributor));
            for (auto &s : ch.sends)
                s.permitted = !ch.muted && (!anySolo || ch.direct || tracks[(size_t)s.target].soloContributor);
        }
    }
    Audio channelBuffer, readBuffer, fadeBuffer,clipBuffer;
    std::vector<double> clipBeats;
    juce::MidiBuffer midi, effectMidi, partMidi, collectedMidi;

    Slot* slotAt(int track, int slot) {
        if (track < -1 || track >= (int)tracks.size()) return nullptr;
        if (track >= 0 && slot == -1) return &tracks[(size_t)track].instrument;
        auto& bus = track < 0 ? masterEffects : tracks[(size_t)track].effects;
        return bus.at(slot);
    }

    template<typename F> void visitSlots(F f) {
        for (auto& ch : tracks) {
            f(ch.instrument);
            for (auto& slot : ch.effects.inserts) f(slot);
            for (auto& slot : ch.effects.post) f(slot);
        }
        for (auto& slot : masterEffects.inserts) f(slot);
        for (auto& slot : masterEffects.post) f(slot);
    }

    template<typename F> void visit(F f) {
        for (auto& t : tracks) {
            if (t.instrument.instance) f(*t.instrument.instance);
            t.effects.visit(f);
        }
        masterEffects.visit(f);
    }
};

RenderGraph::RenderGraph(const Session& s, juce::AudioFormatManager& formats, juce::AudioPluginFormatManager& plugins,
                         const juce::KnownPluginList& known, double rate, int block, bool offline, int stem,
                         bool masterFeed, const elasticAudio::Snapshot* staged, int freezeTapTrack,
                         const FreezePlaybackMap* previousPrints, const Session* printPolicy, std::optional<double> midiExportCutoff)
    : d(std::make_unique<Data>()) {
    d->bars=std::max(s.bars,1);d->score=std::make_shared<ScoreSpec>(s);
    d->midiTopology=midiUpdateTopology(s);
    d->effectTopology=midiUpdateTopology(s, false);
    d->projectFolder = s.folder;
    d->offline = offline;
    d->stem = stem;
    d->master = s.master;
    d->masterFeed = masterFeed;
    d->freezeTapTrack=freezeTapTrack;
    if (masterFeed && stem != -1 &&
        (!juce::isPositiveAndBelow(stem, (int)s.tracks.size()) || s.tracks[(size_t)stem].outputId.isNotEmpty()))
    {
        errors = "Select a channel that directly feeds the master output.";
        return;
    }
    setRanges(s);
    juce::StringArray issues;
    if (auto valid = channelRenderOrder(s, d->order); valid.failed())
    {
        errors = valid.getErrorMessage();
        return;
    }
    // An ordinary stem excludes its sends. A return stem requires the upstream mixer chains feeding it;
    // a dry instrument key only needs its source, irrespective of mute, solo or track list order.
    std::map<juce::String, int> trackIndices;
    const auto count = s.tracks.size();
    for (size_t i = 0; i < count; ++i)
        trackIndices.emplace(s.tracks[i].id, (int)i);
    const bool fullContext = !d->isolated();
    std::vector<std::vector<int>> incoming(count);
    for (size_t i = 0; i < count; ++i)
    {
        const auto &source = s.tracks[i];
        if (!fullContext && source.mute)
            continue;
        if (source.outputId.isNotEmpty())
            incoming[(size_t)trackIndices.at(source.outputId)].push_back((int)i);
        for (const auto &send : source.sends)
            if (fullContext ||
                (send.enabled && (send.gain > 0 || std::any_of(send.automation.begin(), send.automation.end(),
                                                               [](const auto &p) { return p.value > 0; }))))
                incoming[(size_t)trackIndices.at(send.targetId)].push_back((int)i);
    }
    const bool printing=juce::isPositiveAndBelow(freezeTapTrack,int(count));
    std::vector<bool> tapped(count, false), needed(count, fullContext && !printing);
    if(printing)tapped[size_t(freezeTapTrack)]=needed[size_t(freezeTapTrack)]=true;
    if (juce::isPositiveAndBelow(stem, (int)count))
        needed[(size_t)stem] = true;
    auto markSources = [&](const auto &chain,size_t skip=0)
    {
        for (size_t si=skip;si<chain.size();++si)
        {
            const auto& slot=chain[si];
            if(slot.bypass)continue;
            if (slot.sidechainTrackId.isNotEmpty())
            {
                auto it = trackIndices.find(slot.sidechainTrackId);
                if (it == trackIndices.end())
                {
                    issues.addIfNotAlreadyThere("A sidechain source track is missing.");
                    continue;
                }
                const auto i = (size_t)it->second;
                tapped[i] = true;
                if (s.tracks[i].type == "return" || s.tracks[i].type == "group")
                    needed[i] = true;
            }
        }
    };
    if (fullContext)
    {
        for (const auto *chain : {&s.masterInserts, &s.masterPostFx})
            for (const auto &slot : *chain)
                if (!slot.bypass)
                {
                    auto found = trackIndices.find(slot.sidechainTrackId);
                    if (found != trackIndices.end())
                    {
                        const auto &key = s.tracks[(size_t)found->second];
                        if (key.type == "return" || key.type == "group")
                            d->masterKeys.push_back(found->second);
                    }
                }
    }
    if (stem < 0 && !printing)
    {
        markSources(s.masterInserts);
        markSources(s.masterPostFx);
    }
    for (auto it = d->order.rbegin(); it != d->order.rend(); ++it)
    {
        const auto i = (size_t)*it;
        if (!needed[i])
            continue;
        markSources(s.tracks[i].inserts,s.tracks[i].freeze?s.tracks[i].freeze->insertIds.size():0);
        markSources(s.tracks[i].postFx);
        for (const int source : incoming[i])
            needed[(size_t)source] = true;
    }
    // Physical instrument outputs are raw inputs, independent of either strip's
    // fader, FX and solo state. Activate the same physical layout for isolated
    // stems so that disabling an unused tap cannot fold its notes back into Main.
    std::vector<std::vector<int>> outputStrips(count);
    for(size_t i=0;i<count;++i)if(s.tracks[i].type=="instrumentOutput")
    {
        const auto owner=static_cast<size_t>(trackIndices.at(s.tracks[i].instrumentSourceId));
        outputStrips[owner].push_back(static_cast<int>(i));
        if(needed[i] || tapped[i] || static_cast<int>(owner)==freezeTapTrack)
            tapped[i]=tapped[owner]=true;
    }
    for(size_t i=0;i<count;++i)
        if(!outputStrips[i].empty() && needed[i])tapped[i]=true;
    const auto catalog=known.getTypes();
    auto load = [&](const PluginSlot& p,const std::vector<int>* outputs=nullptr) {
        const auto source=trackIndices.find(p.sidechainTrackId);
        auto settings=p;
        if (source==trackIndices.end()) settings.sidechainTrackId.clear();
        auto slot=loadSlot(settings, plugins, catalog, rate, block, issues,s.folder,outputs);
        if(p.sidechainTrackId.isNotEmpty() && source!=trackIndices.end())slot.keyIndex=source->second;
        return slot;
    };
    auto loadEffects = [&](BusEffects& bus, const std::vector<PluginSlot>& inserts, const std::vector<PluginSlot>& post) {
        for (const auto& slot : inserts) bus.inserts.push_back(load(slot));
        for (const auto& slot : post) bus.post.push_back(load(slot));
    };
    elasticAudio::SourceHashes inputHashes;
    auto loadSource = [&](const juce::String& file)
    {
        auto& source = d->sources[file];
        if (!source)
        {
            source = std::make_shared<SourceAudio>();
            if (auto loaded = source->load(s.folder.getChildFile(file), formats, file); loaded.failed())
            {
                source->frames = 0;
                issues.addIfNotAlreadyThere(loaded.getErrorMessage());
            }
        }
        return source;
    };
    for (size_t index = 0; index < s.tracks.size(); ++index) {
        const auto& track = s.tracks[index];
        auto& ch = d->tracks.emplace_back();
        ch.id = track.id;
        ch.frozen=track.freeze.has_value();
        ch.midiChannel=track.type=="midi";
        ch.audioChannel=track.type=="audio";
        ch.inputRoute=track.audioInput;
        if(track.type=="instrumentOutput")ch.instrumentOwner=trackIndices.at(track.instrumentSourceId);
        for(const int i:outputStrips[index])
            ch.outlets.push_back({s.tracks[size_t(i)].instrumentBus,i,0,0,{},{}});
        updateChannel(ch, track);
        ch.summingBus = track.type == "return" || track.type == "group";
        if (track.outputId.isNotEmpty())
            ch.primary = trackIndices.at(track.outputId);
        if(printing)
        {
            const auto& authored=printPolicy?printPolicy->tracks[index]:track;
            for(const auto& send:authored.sends)
                if(send.enabled && (send.gain>0 || std::any_of(send.automation.begin(),send.automation.end(),[](const auto& p){return p.value>0;})))
                    ch.printSoloSends.push_back(trackIndices.at(send.targetId));
            auto key=[&](const PluginSlot& slot)
            {
                auto found=trackIndices.find(slot.sidechainTrackId);
                if(!slot.bypass && found!=trackIndices.end())
                {
                    const auto& type=s.tracks[size_t(found->second)].type;
                    if(type=="group" || type=="return")ch.printSoloKeys.push_back(found->second);
                }
            };
            const size_t first=int(index)!=freezeTapTrack && authored.freeze?authored.freeze->insertIds.size():0;
            for(size_t j=first;j<authored.inserts.size();++j)key(authored.inserts[j]);
            for(const auto& slot:authored.postFx)key(slot);
        }
        ch.process = needed[index];
        ch.tap.needed = tapped[index] || ch.summingBus;
        if (!ch.process && !tapped[index])
            continue;
        if (ch.process)
            for (const auto &send : track.sends)
            {
                const int target = trackIndices.at(send.targetId);
                if (!needed[(size_t)target])
                    continue;
                auto &route = ch.sends.emplace_back();
                route.target = target;
                route.targetId = send.targetId;
                route.read(send);
            }

        if(ch.frozen)
        {
            const auto& frozen=*track.freeze;
            auto valid=freeze::validate(track);
            if(valid.wasOk() && !freeze::prefixMatches(track))
                valid=juce::Result::fail("Frozen device boundary no longer matches the rack.");
            if(valid.wasOk() && previousPrints)
            {
                auto it=previousPrints->find(track.id);
                if(it!=previousPrints->end() && it->second->matches(s.folder,frozen))ch.print=it->second;
            }
            if(valid.wasOk() && !ch.print)valid=freezeRender::open(s.folder,frozen,false,ch.print);
            if(valid.failed())issues.addIfNotAlreadyThere("Frozen track "+track.name+": "+valid.getErrorMessage());
            else
            {
                ch.frozenStart=double(frozen.startFrame)/frozen.sampleRate;
                ch.keepPrintClock=needsPrintClock(s,index);
                ch.mainLead=ch.print->mainLead?fromPrint(ch.print->mainLead):nullptr;
                ch.keyLead=ch.print->keyLead?(ch.print->keyLead==ch.print->mainLead?ch.mainLead:fromPrint(ch.print->keyLead)):nullptr;
                ch.frozenMain=fromPrint(ch.print->main);
                ch.frozenKey=ch.print->main==ch.print->key?ch.frozenMain:fromPrint(ch.print->key);
                if(ch.midiChannel)
                    if(auto linked=linkFrozenOutputs(*ch.print,ch.outlets,ch.buses);linked.failed())
                        issues.addIfNotAlreadyThere("Frozen track "+track.name+": "+linked.getErrorMessage());
            }
            if(ch.process)
            {
                // Empty placeholders retain the public slot indices and IDs of the live suffix.
                ch.effects.inserts.resize(std::min(track.inserts.size(),frozen.insertIds.size()));
                for(size_t i=ch.effects.inserts.size();i<track.inserts.size();++i)ch.effects.inserts.push_back(load(track.inserts[i]));
                for(const auto& slot:track.postFx)ch.effects.post.push_back(load(slot));
            }
            continue;
        }
        if (track.type == "midi") {
            auto instrument = track.instrumentPlugin;
            if (instrument.identifier.isEmpty()) instrument.identifier = track.instrument;
            std::vector<int> outputs;
            for(const auto& outlet:ch.outlets)outputs.push_back(outlet.bus);
            ch.instrument = load(instrument,&outputs);
            if(auto* proc=ch.instrument.instance.get())
            {
                for(int bus=0;bus<proc->getBusCount(false);++bus)
                {
                    const auto* b=proc->getBus(false,bus);
                    int width=b->getNumberOfChannels();
                    if(width==0)width=b->getLastEnabledLayout().size();
                    if(width==0)width=b->getDefaultLayout().size();
                    ch.buses.push_back({bus,b->getName(),width,b->isEnabled()});
                }
                for(auto& outlet:ch.outlets)
                {
                    outlet.offset=proc->getChannelIndexInProcessBlockBuffer(false,outlet.bus,0);
                    outlet.width=proc->getChannelCountOfBus(false,outlet.bus);
                }
            }
            if(!offline && ch.instrument.instance)
            {
                ch.piano=std::make_unique<PianoPreview>();
                ch.piano->mpe=ch.instrument.instance->supportsMPE();
            }
        }
        if(ch.process) loadEffects(ch.effects, track.inserts, track.postFx);
        if(track.type=="audio")compileRegions(s,d->score->map,rate,track,ch.regions,loadSource,[](const auto& src){src->fractionalOffset=true;},issues,{},staged,&ch.loadedElastic,&inputHashes);
        if (track.type == "midi")
            ch.performance.build(track.clips, &d->score->map, midiExportCutoff);
    }
    if (stem < 0 && !masterFeed && !printing) loadEffects(d->masterEffects, s.masterInserts, s.masterPostFx);
    errors = issues.joinIntoString("\n");
    d->soloPolicy();
    prepare(rate, block);
    prepareParameterLanes(s)();
}

RenderGraph::~RenderGraph() { if (d->prepared) d->visit([](auto& p) { p.releaseResources(); p.setPlayHead(nullptr); }); }

std::vector<double> RenderGraph::Data::measurePianoTails(const std::vector<int>& roots, bool all) const
{
    std::vector<double> tails(tracks.size(), -1.);
    std::vector<unsigned char> reachable(tracks.size(), all);
    if (!all)
    {
        for (const auto track : roots)
            if (juce::isPositiveAndBelow(track, int(tracks.size())) && tracks[size_t(track)].piano)
            {
                reachable[size_t(track)] = true;
                for (const auto& outlet : tracks[size_t(track)].outlets)
                    reachable[size_t(outlet.strip)] = true;
            }
        for (const auto index : order)
        {
            if (!reachable[size_t(index)]) continue;
            const auto& track = tracks[size_t(index)];
            if (track.primary >= 0) reachable[size_t(track.primary)] = true;
            for (const auto& send : track.sends) reachable[size_t(send.target)] = true;
        }
    }
    const auto duration = [](const Slot& slot) {
        if (!slot.instance || slot.bypass) return 0.;
        const auto seconds = slot.instance->getTailLengthSeconds();
        return std::isfinite(seconds) && seconds >= 0. ? std::min(seconds, 120.) : 2.;
    };
    const auto chain = [&](const std::vector<Slot>& stages) {
        double seconds = 0.;
        for (const auto& stage : stages) seconds += duration(stage);
        return seconds;
    };
    const double master = chain(masterEffects.inserts) + chain(masterEffects.post);
    std::vector<double> downstream(tracks.size());
    for (auto it = order.rbegin(); it != order.rend(); ++it)
    {
        const auto index = size_t(*it);
        if (!reachable[index]) continue;
        const auto& track = tracks[index];
        double after = track.primary >= 0 ? downstream[size_t(track.primary)] : master;
        // A send may be raised or switched between pre and post during preview.
        for (const auto& send : track.sends) after = std::max(after, downstream[size_t(send.target)]);
        downstream[index] = chain(track.effects.inserts) + chain(track.effects.post) + after;
    }
    const auto measure = [&](size_t index) {
        const auto& track = tracks[index];
        if (!track.piano) return;
        auto tail = downstream[index];
        for (const auto& outlet : track.outlets) tail = std::max(tail, downstream[size_t(outlet.strip)]);
        tails[index] = std::clamp(duration(track.instrument) + tail, .15, 120.);
    };
    if (all)
        for (size_t index = 0; index < tracks.size(); ++index) measure(index);
    else
        for (const auto track : roots)
            if (juce::isPositiveAndBelow(track, int(tracks.size()))) measure(size_t(track));
    return tails;
}

void RenderGraph::Data::installPianoTails(const std::vector<double>& tails)
{
    const auto frames = [&](double seconds) { return Frame(std::llround(rate * seconds)) + totalLatency; };
    for (size_t index = 0; index < tails.size(); ++index)
    {
        if (tails[index] < 0. || !tracks[index].piano) continue;
        auto& preview = *tracks[index].piano;
        preview.tailSeconds = tails[index];
        if (int(index) == pianoTrack) tailBudget = std::max(tailBudget, frames(tails[index]));
        if (preview.releasedAt >= 0)
        {
            preview.tailEnd = std::max(preview.tailEnd, preview.releasedAt + frames(tails[index]));
            lastTailEnd = std::max(lastTailEnd, preview.tailEnd);
        }
    }
}

void RenderGraph::Data::resetPianoTails() noexcept
{
    drainingPiano = false;
    auditionFrame = quietFrames = 0;
    lastTailEnd = -1;
    for (auto& track : tracks)
        if (track.piano) track.piano->releasedAt = track.piano->tailEnd = -1;
}

void RenderGraph::prepare(double rate, int block) {
    if (d->prepared) d->visit([](auto& p) { p.releaseResources(); });
    d->rate = rate; d->block = block; d->wrapped = false;
    d->channelBuffer.setSize(2, block);
    d->fadeBuffer.setSize(2, block);d->clipBuffer.setSize(2,block);d->clipBeats.resize(size_t(block));
    d->readBuffer.setSize(2, std::max(4096, block * 4 + 2));
    size_t midiBytes=32768;
    for(const auto& channel:d->tracks)
        midiBytes=std::max(midiBytes,channel.performance.reserveBytes(d->clock().midiScale(),block));
    d->midi.ensureSize(midiBytes);d->midiCapacity.store(midiBytes);d->effectMidi.ensureSize(32768);
    d->partMidi.ensureSize(midiBytes);d->collectedMidi.ensureSize(midiBytes);
    d->visit([&](auto& p) {
        p.setPlayHead(&d->head);
        p.setNonRealtime(d->offline);
        p.setRateAndBufferSizeDetails(rate, block);
        p.prepareToPlay(rate, block);
    });
    std::map<double,std::shared_ptr<const ResamplingKernel>> kernels;
    for (auto& ch : d->tracks)
    {
        ch.inputBlend.reset(rate, .005);
        ch.inputBlend.setCurrentAndTargetValue(0.f);
        ch.inputRouteBlend.reset(rate, .005);
        ch.inputRouteBlend.setCurrentAndTargetValue(1.f);
        ch.printDelay=printedDelay(ch,false,rate);ch.keyDelay=printedDelay(ch,true,rate);
        if(ch.mainLead)ch.mainLead->prepare(rate,kernels);
        if(ch.keyLead && ch.keyLead!=ch.mainLead)ch.keyLead->prepare(rate,kernels);
        if(ch.frozenMain)ch.frozenMain->prepare(rate,kernels);
        if(ch.frozenKey && ch.frozenKey!=ch.frozenMain)ch.frozenKey->prepare(rate,kernels);
        for(const auto& output:ch.outlets)
        {
            if(output.print)output.print->prepare(rate,kernels);
            if(output.lead)output.lead->prepare(rate,kernels);
        }
        if(ch.instrument.instance && !ch.outlets.empty())
        {
            auto& p=*ch.instrument.instance;
            const auto width=std::max(p.getTotalNumInputChannels(),p.getTotalNumOutputChannels());
            ch.instrument.outputWork.setSize(width,block);
            ch.instrument.processView.setDataToReferTo(ch.instrument.outputWork.getArrayOfWritePointers(),width,block);
        }
        for(auto& region:ch.regions)region.audio->prepare(rate,kernels);
        placeRegions(ch.regions,d->clock());
    }
    for (auto &ch : d->tracks)
    {
        if (ch.tap.needed)
            ch.tap.samples.setSize(2, block);
        for (auto &send : ch.sends)
        {
            send.preGain.reset(rate, .006);
            send.postGain.reset(rate, .006);
            send.balanceControl.reset(rate, .006);
            send.levels(true);
            send.envelope.resize((size_t)block);
            send.balanceEnvelope.resize((size_t)block);
        }
    }
    d->visitSlots(
        [&](Slot &slot)
        {
            if(!d->offline && slot.instance)slot.controlled.assign((size_t)slot.instance->getParameters().size(),0);
            const int keys = slot.instance && slot.instance->getBusCount(true) > 1
                                 ? slot.instance->getChannelCountOfBus(true, 1)
                                 : 0;
            if (keys > 0)
                slot.keyWork.setSize(keys, block);
        });
    if (!d->offline) d->installPianoTails(d->measurePianoTails({}, true));
    prepareLatencyRefresh(true)();
    d->prepared = true;
}

bool RenderGraph::latencyNeedsRefresh() const
{
    bool changed = false;
    d->visitSlots([&](const Slot &slot) { changed |= slot.reportedLatency != latencyOf(slot); });
    return changed;
}

std::function<void()> RenderGraph::prepareLatencyRefresh(bool reset,bool removePrintedDelay)
{
    struct ChannelTime
    {
        int tap = 0, pre = 0, post = 0;
    };
    struct SlotTime
    {
        Slot *fx;
        int latency, upstream;
        SourceTap *key;
    };
    struct BufferUpdate
    {
        DelayLine *line;
        Audio replacement;
    };
    auto report = std::make_shared<LatencyReport>();
    report->rate=d->rate;report->block=d->block;report->channels.resize(d->tracks.size()+1);
    std::vector<ChannelTime> times(d->tracks.size());
    std::vector<SlotTime> slots;
    std::vector<BufferUpdate> delays;
    // Never allocate a delay line in processBlock. Retain unchanged lines and their buffered history
    // when a plug-in changes its latency, retiring any replaced storage outside the device lock.
    auto resize = [&](DelayLine &line, int latency)
    {
        auto &edit = delays.emplace_back();
        edit.line = &line;
        edit.replacement.setSize(2, latency);
        edit.replacement.clear();
    };
    for (size_t i = 0; i < d->tracks.size(); ++i)
    {
        auto &ch = d->tracks[i];
        const auto& physical=ch.instrumentOwner>=0?d->tracks[size_t(ch.instrumentOwner)]:ch;
        int latency = physical.frozen ? (removePrintedDelay?printedDelay(physical,true,d->rate):physical.keyDelay) : latencyOf(physical.instrument);
        times[i].tap = ch.summingBus ? 0 : latency;
        slots.push_back({&ch.instrument, latencyOf(ch.instrument), 0, nullptr});
        auto& entry=report->channels[i];
        entry.id=ch.id;
        if (ch.primary>=0) entry.outputId=d->tracks[size_t(ch.primary)].id;
        if (ch.instrument.instance) entry.devices.push_back({ch.instrument.instanceId,ch.instrument.instance->getName(),{},-1,0,latency,0,0,ch.instrument.bypass});
    }
    const auto assign = [&](std::vector<Slot> &chain, int at, ChannelDelay& record, bool post)
    {
        int index=0;
        for (auto &slot : chain)
        {
            if(!slot.instance && slot.id.isEmpty()){++index;continue;}
            SourceTap *key = nullptr;
            const bool keyed = slot.instance && slot.instance->getBusCount(true) > 1 &&
                               slot.instance->getChannelCountOfBus(true, 1) > 0 && slot.keyIndex >= 0 &&
                               !slot.bypass;
            const int keyTime = keyed ? times[(size_t)slot.keyIndex].tap : at;
            const int aligned = std::max(at, keyTime);
            if (keyed)
                key = &d->tracks[(size_t)slot.keyIndex].tap;
            resize(slot.mainAlignment, aligned - at);
            resize(slot.keyAlignment, aligned - keyTime);
            const int declared = latencyOf(slot);
            slots.push_back({&slot, declared, aligned, key});
            const auto keyId = keyed ? d->tracks[size_t(slot.keyIndex)].id : juce::String{};
            record.devices.push_back({slot.instanceId,slot.instance ? slot.instance->getName() : slot.id,keyId,
                                      post?postSlot(index):index,aligned,declared,aligned-at,aligned-keyTime,slot.bypass});
            ++index;
            at = aligned + declared;
        }
        return at;
    };
    int maximum = 0;
    for (int index : d->order)
    {
        auto &ch = d->tracks[(size_t)index];
        if (!ch.process)
            continue;
        auto &t = times[(size_t)index];
        auto& record=report->channels[size_t(index)];
        t.pre = assign(ch.effects.inserts, ch.frozen?(removePrintedDelay?printedDelay(ch,false,d->rate):ch.printDelay):t.tap,record,false);
        t.post = assign(ch.effects.post, t.pre,record,true);
        record.input=t.tap;record.preFader=t.pre;record.output=t.post;
        if ((!d->isolated() && ch.primary < 0) || (d->isolated() && d->stem == index))
            maximum = std::max(maximum, t.post);
        if (ch.primary >= 0 && d->tracks[(size_t)ch.primary].process)
        {
            auto &bus = times[(size_t)ch.primary];
            bus.tap = std::max(bus.tap, t.post);
        }
        // The return uses a constant input clock for live pre/post changes.
        for (const auto &send : ch.sends)
        {
            auto &target = times[(size_t)send.target];
            target.tap = std::max(target.tap, t.post);
        }
    }
    for (size_t i = 0; i < d->tracks.size(); ++i)
    {
        auto &ch = d->tracks[i];
        auto t = times[i];
        int primaryDelay = 0;
        if (ch.process)
        {
            if (ch.primary >= 0 && d->tracks[(size_t)ch.primary].process)
                primaryDelay = times[(size_t)ch.primary].tap - t.post;
            else if (ch.primary < 0 && !d->isolated())
                primaryDelay = maximum - t.post;
        }
        resize(ch.alignment, primaryDelay);
        auto& record=report->channels[i];record.outputWait=primaryDelay;
        for (auto &send : ch.sends)
        {
            const int target = times[(size_t)send.target].tap;
            resize(send.preDelay, target - t.pre);
            resize(send.postDelay, target - t.post);
            record.sends.push_back({d->tracks[size_t(send.target)].id,target-t.pre,target-t.post});
        }
    }
    auto& master=report->channels.back();
    master.input=maximum;
    master.preFader=assign(d->masterEffects.inserts,maximum,master,false);
    const int total=assign(d->masterEffects.post,master.preFader,master,true);
    master.output=report->total=total;
    return [this, reset, removePrintedDelay, total, times = std::move(times), slots = std::move(slots),
            delays = std::move(delays), snapshot = LatencySnapshot(std::move(report))]() mutable
    {
        // A device restart or another processor notification can arrive while constructing this plan.
        if (!reset &&
            std::any_of(slots.begin(), slots.end(), [](const auto &s) { return s.latency != latencyOf(*s.fx); }))
            return;
        for (size_t i = 0; i < times.size(); ++i)
        {
            auto &ch = d->tracks[i];
            const auto &t = times[i];
            if(removePrintedDelay){ch.keyDelay=printedDelay(ch,true,d->rate);ch.printDelay=printedDelay(ch,false,d->rate);}
            ch.tap.latency = t.tap;
            ch.preFaderLatency = t.pre;
            ch.outputLatency = t.post;
        }
        for (const auto &s : slots)
        {
            s.fx->reportedLatency = s.latency;
            s.fx->upstreamLatency = s.upstream;
            s.fx->tap = s.key;
        }
        for (auto &edit : delays)
            if (reset || edit.line->data.getNumSamples() != edit.replacement.getNumSamples())
            {
                std::swap(edit.line->data, edit.replacement);
                edit.line->cursor = 0;
            }
        d->totalLatency = total;
        snapshot.swap(d->latencySnapshot);
    };
}

std::function<void()> RenderGraph::prepareMixSettings(const Session &s, const automation::CurvePreview* preview)
{
    // Normalize curves on the message thread. The commit only exchanges storage and applies scalar
    // controls; retired curves are destroyed after the audio callback lock is released.
    using Curve = std::vector<Point>;
    struct ChannelUpdate
    {
        Channel *channel;
        float gain, pan;
        bool mute, solo, armed;
        AudioInputRoute inputRoute;
        std::optional<Curve> points, panPoints;
        bool shaped=false;
    };
    struct SendUpdate
    {
        RouteSend *send;
        float gain, balance;
        bool pre, enabled, positive;
        std::optional<Curve> points, balancePoints;
    };
    auto changed = [](const Curve &existing, const Curve &requested)
    {
        return existing.size() != requested.size() ||
               !std::equal(existing.begin(), existing.end(), requested.begin(),
                           [](const Point &a, const Point &b) { return a == b; });
    };
    std::vector<ChannelUpdate> channels;
    std::vector<SendUpdate> sends;
    channels.reserve(d->tracks.size());
    for (size_t i = 0; i < std::min(d->tracks.size(), s.tracks.size()); ++i)
    {
        auto &ch = d->tracks[i];
        const auto &t = s.tracks[i];
        if (ch.id != t.id)
            continue;
        auto &channel = channels.emplace_back(
            ChannelUpdate{&ch, t.gain, juce::jlimit(-1.f, 1.f, t.pan), t.mute, t.solo, t.armed, t.audioInput, {}, {}});
        using Kind = automation::CurvePreview::Kind;
        const auto forTrack = preview && preview->trackId == t.id ? preview : nullptr;
        const auto& gainPoints = forTrack && forTrack->kind == Kind::level ? forTrack->points : t.automation;
        const auto& panPoints = forTrack && forTrack->kind == Kind::pan ? forTrack->points : t.panAutomation;
        if (changed(ch.automation, gainPoints))
        {
            channel.points = gainPoints;
            channel.shaped=hasCurvature(gainPoints);
            std::stable_sort(channel.points->begin(), channel.points->end(),
                             [](const auto &a, const auto &b) { return a.beat < b.beat; });
        }
        if (changed(ch.panAutomation, panPoints))
        {
            channel.panPoints = panPoints;
            std::stable_sort(channel.panPoints->begin(), channel.panPoints->end(),
                             [](const auto& a, const auto& b) { return a.beat < b.beat; });
        }
        for (auto &send : ch.sends)
        {
            auto found = std::find_if(t.sends.begin(), t.sends.end(),
                                      [&](const auto &item) { return item.targetId == send.targetId; });
            if (found == t.sends.end())
                continue;
            auto &update = sends.emplace_back(SendUpdate{&send,
                                                         juce::jlimit(0.f, 2.f, found->gain),
                                                         juce::jlimit(-1.f, 1.f, found->balance),
                                                         found->preFader,
                                                         found->enabled,
                                                         send.hasAutomatedLevel,
                                                         {}, {}});
            const auto forSend = forTrack && forTrack->targetId == send.targetId ? forTrack : nullptr;
            const auto& levelPoints = forSend && forSend->kind == Kind::sendLevel ? forSend->points : found->automation;
            const auto& balancePoints = forSend && forSend->kind == Kind::sendBalance ? forSend->points : found->balanceAutomation;
            if (changed(send.automation, levelPoints))
            {
                update.points = RouteSend::curve(levelPoints, 2.f);
                update.positive = RouteSend::positive(*update.points);
            }
            if (changed(send.balanceAutomation, balancePoints))
                update.balancePoints = RouteSend::curve(balancePoints, 1.f);
        }
    }
    return [this, master = s.master, channels = std::move(channels), sends = std::move(sends)]() mutable
    {
        d->master = master;
        for (auto &update : channels)
        {
            auto &ch = *update.channel;
            ch.gain = update.gain;
            ch.pan = update.pan;
            ch.muted = update.mute;
            ch.solo = update.solo;
            ch.panic = ch.panic || (ch.armed && !update.armed);
            ch.armed = update.armed;
            if (ch.inputRoute != update.inputRoute)
            {
                ch.retiringInputRoute = ch.inputRoute;
                ch.inputRoute = update.inputRoute;
                ch.inputRouteBlend.setCurrentAndTargetValue(ch.inputBlend.getCurrentValue() > 0.f ? 0.f : 1.f);
                ch.inputRouteBlend.setTargetValue(1.f);
            }
            if(update.points){ch.shapedVolume=update.shaped;ch.automation.swap(*update.points);}
            if (update.panPoints) ch.panAutomation.swap(*update.panPoints);
        }
        for (auto &update : sends)
        {
            auto &send = *update.send;
            bool changedMode = update.points && (update.points->empty() != send.automation.empty());
            send.gain = update.gain;
            send.balance = update.balance;
            send.pre = update.pre;
            send.enabled = update.enabled;
            send.hasAutomatedLevel = update.positive;
            if (update.points)
                send.automation.swap(*update.points);
            if (update.balancePoints)
                send.balanceAutomation.swap(*update.balancePoints);
            send.levels(changedMode);
        }
        d->soloPolicy();
    };
}

void RenderGraph::mixSettings(const Session &s)
{
    prepareMixSettings(s)();
}

void RenderGraph::previewMixerControls(const std::vector<MixerControlPreview>& controls, bool pan)
{
    using juce::isPositiveAndBelow;
    if (!std::all_of(controls.begin(), controls.end(), [&](const auto& control) {
        if (!std::isfinite(control.value) || (pan ? std::abs(control.value) > 1.f : control.value < 0.f)) return false;
        if (control.channel == -1) return !pan && control.trackId.isEmpty();
        return isPositiveAndBelow(control.channel, int(d->tracks.size())) &&
               d->tracks[size_t(control.channel)].id == control.trackId;
    })) return;

    for (const auto& control : controls)
    {
        if (control.channel == -1) d->master = control.value;
        else if (pan) d->tracks[size_t(control.channel)].pan = control.value;
        else d->tracks[size_t(control.channel)].gain = control.value;
    }
}

void RenderGraph::previewSendControls(const juce::String& source, const juce::String& target, float gain, float balance)
{
    if (!std::isfinite(gain) || gain < 0.f || gain > 2.f || !std::isfinite(balance) || std::abs(balance) > 1.f)
        return;
    const auto track = std::find_if(d->tracks.begin(), d->tracks.end(), [&](const auto& item) { return item.id == source; });
    if (track == d->tracks.end()) return;
    const auto send = std::find_if(track->sends.begin(), track->sends.end(), [&](const auto& item) { return item.targetId == target; });
    if (send == track->sends.end()) return;
    const auto feeding = send->feeds();
    send->gain = gain;
    send->balance = balance;
    send->levels(false);
    if (feeding != send->feeds()) d->soloPolicy();
}

void RenderGraph::captureState(Session& s) {
    // Save the device state from before the gesture while its preview is still audible.
    const auto* before = d->automationDevicePreview ? &d->automationDevicePreview->before : nullptr;
    for (const auto& ch : d->tracks) {
        auto t = std::find_if(s.tracks.begin(), s.tracks.end(), [&](const auto& item) { return item.id == ch.id; });
        if (t == s.tracks.end()) continue;
        saveSlot(ch.instrument, t->instrumentPlugin, t->instrument, before);
        saveChain(ch.effects.inserts, t->inserts, before);
        saveChain(ch.effects.post, t->postFx, before);
    }
    saveChain(d->masterEffects.inserts, s.masterInserts, before);
    saveChain(d->masterEffects.post, s.masterPostFx, before);
}

const ProjectDevice* RenderGraph::deviceStatus(const juce::String& trackId,int slot,const juce::String& instanceId) const
{
    int track=-1;
    if(trackId.isNotEmpty())
    {
        const auto found=std::find_if(d->tracks.begin(),d->tracks.end(),[&](const auto& t){return t.id==trackId;});
        if(found==d->tracks.end())return nullptr;
        track=int(found-d->tracks.begin());
    }
    auto* s=d->slotAt(track,slot);
    return s && s->instanceId==instanceId ? &s->status : nullptr;
}

std::vector<ParameterInfo> describeParameters(juce::AudioProcessor& proc) {
    std::vector<ParameterInfo> result;
    describeGroup(proc.getParameterTree(), {}, result);
    return result;
}

juce::AudioProcessorParameter* findParameter(juce::AudioProcessor& proc, const juce::String& id,
                                             int legacyIndex, const juce::String& legacyName) {
    const auto& parameters = proc.getParameters();
    if (id.isNotEmpty()) {
        for (auto* p : parameters) if (p && automatable(*p) && stableId(*p) == id) return p;
        if (!id.startsWith("legacy-index:")) return nullptr;
    }
    if (!juce::isPositiveAndBelow(legacyIndex, parameters.size()) || legacyName.isEmpty()) return nullptr;
    auto* p = parameters[legacyIndex];
    return p && automatable(*p) && p->getName(256) == legacyName ? p : nullptr;
}

namespace
{
std::vector<BoundParameter> bindParameterLanes(const Slot& slot, const std::vector<ParameterLane>& lanes,
                                                const juce::String& trackId, const automation::CurvePreview* preview = nullptr)
{
    std::vector<BoundParameter> bound;
    for (const auto& source : lanes) {
        const auto& points = preview && preview->trackId == trackId && preview->targetId == source.id ? preview->points : source.points;
        if (!source.enabled || points.empty() || source.instanceId.isEmpty() || source.instanceId != slot.instanceId) continue;
        auto* p = findParameter(*slot.instance, source.parameterId, source.parameterIndex, source.parameterName);
        if (!p || std::any_of(bound.begin(), bound.end(), [p](const auto& lane) { return lane.parameter == p; })) continue;
        BoundParameter lane;lane.holdInitial=source.discrete;
        lane.parameter = p; lane.index = p->getParameterIndex();
        const int steps = p->getNumSteps();
        if (p->isDiscrete() && steps > 1 && steps < juce::AudioProcessor::getDefaultNumParameterSteps()) lane.steps = steps;
        lane.initial = std::isfinite(source.initialValue) ? juce::jlimit(0.f, 1.f, source.initialValue) : p->getValue();
        for (auto point : points) if (point.beat >= 0 && std::isfinite(point.beat) && std::isfinite(point.value)) {
            point.value = juce::jlimit(0.f, 1.f, point.value);
            lane.points.push_back(point);
        }
        if (lane.points.empty()) continue;
        std::stable_sort(lane.points.begin(), lane.points.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
        bound.push_back(std::move(lane));
    }
    return bound;
}
}

std::function<void()> RenderGraph::prepareParameterLanes(const Session& session, const automation::CurvePreview* preview) {
    using Update = std::pair<Slot*, std::vector<BoundParameter>>;
    std::vector<Update> changes;
    const auto bind = [&](Slot& slot, const std::vector<ParameterLane>& lanes, const juce::String& trackId) {
        if (!slot.instance) return;
        auto bound = bindParameterLanes(slot, lanes, trackId, preview);
        if (!bound.empty() || !slot.lanes.empty()) changes.emplace_back(&slot, std::move(bound));
    };
    for (auto& ch : d->tracks) {
        auto track = std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto& t) { return t.id == ch.id; });
        if (track == session.tracks.end()) continue;
        bind(ch.instrument, track->parameterLanes, ch.id);
        for (auto& slot : ch.effects.inserts) bind(slot, track->parameterLanes, ch.id);
        for (auto& slot : ch.effects.post) bind(slot, track->parameterLanes, ch.id);
    }
    for (auto& slot : d->masterEffects.inserts) bind(slot, session.masterParameterLanes, {});
    for (auto& slot : d->masterEffects.post) bind(slot, session.masterParameterLanes, {});
    return [changes = std::move(changes)]() mutable {
        for (auto& update : changes) update.first->lanes.swap(update.second);
    };
}

std::function<void(std::int64_t, bool)> RenderGraph::prepareAutomationPreview(
    const Session& session, const automation::CurvePreview* preview)
{
    using Kind = automation::CurvePreview::Kind;
    const auto wanted = preview ? std::optional{preview->kind} : std::nullopt;
    const auto kind = wanted ? wanted : d->automationPreviewKind;
    if (!kind) return {};
    if (*kind != Kind::parameter)
    {
        auto install = prepareMixSettings(session, preview);
        return [this, wanted, install = std::move(install)](std::int64_t, bool) {
            install();
            d->automationPreviewKind = wanted;
        };
    }

    auto install = prepareParameterLanes(session, preview);
    const auto* previous = d->automationDevicePreview ? &*d->automationDevicePreview : nullptr;
    const auto trackId = preview ? preview->trackId : previous ? previous->trackId : juce::String{};
    const auto laneId = preview ? preview->targetId : previous ? previous->laneId : juce::String{};
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                    [&](const auto& item) { return item.id == trackId; });
    const auto* lanes = trackId.isEmpty() ? &session.masterParameterLanes :
                        track == session.tracks.end() ? nullptr : &track->parameterLanes;
    Slot* live = nullptr;
    juce::AudioProcessorParameter* parameter = nullptr;
    std::optional<Data::DevicePreview> remember;
    bool hasCommittedPoints = false;
    if (lanes)
    {
        const auto lane = std::find_if(lanes->begin(), lanes->end(), [&](const auto& item) { return item.id == laneId; });
        if (lane != lanes->end())
        {
            hasCommittedPoints = lane->enabled && !lane->points.empty();
            if (const auto address = automation::locate(session, trackId, lane->instanceId))
            {
                live = d->slotAt(address->track, address->slot);
                if (live && live->instance && live->instanceId == lane->instanceId)
                {
                    parameter = findParameter(*live->instance, lane->parameterId, lane->parameterIndex, lane->parameterName);
                    if (preview && !previous && parameter && lane->enabled && !live->bypass)
                        if (const auto* model = automation::device(session, *address))
                            remember = Data::DevicePreview{trackId, laneId, *model};
                }
            }
        }
    }
    return [this, wanted, install = std::move(install), live, parameter, hasCommittedPoints,
            remember = std::move(remember)](std::int64_t frame, bool rolling) mutable {
        if (remember && parameter && live)
        {
            saveSlot(*live, remember->before, live->id);
            remember->value = parameter->getValue();
            d->automationDevicePreview = std::move(remember);
        }
        install();
        if (!wanted && d->automationDevicePreview)
        {
            if (parameter && live && live->instanceId == d->automationDevicePreview->before.instanceId && !hasCommittedPoints)
            {
                juce::ScopedValueSetter<bool> suppress(writingAutomation, true);
                parameter->setValueNotifyingHost(d->automationDevicePreview->value);
            }
            // Release the saved device blob with the prepared closure, outside the audio gate.
            std::swap(d->automationDevicePreview, remember);
        }
        d->automationPreviewKind = wanted;
        if ((!rolling || !wanted) && live && !live->bypass) applyLanes(*live, frame, d->clock(), true);
    };
}

void RenderGraph::chaseParameters(std::int64_t frame) {
    d->visitSlots([&](Slot& slot) { if (!slot.bypass && !slot.lanes.empty()) applyLanes(slot, frame, d->clock(), true); });
}

void RenderGraph::setGestureFlags(int track, int slot, const std::atomic<bool>* flags, int count) {
    if (auto* device = d->slotAt(track, slot)) { device->gestures = flags; device->gestureCount = count; }
}

bool RenderGraph::ownsInstance(int track,int slot,const juce::String& id) const
{
    auto* device=d->slotAt(track,slot);
    return device && id.isNotEmpty() && device->instanceId==id;
}
void RenderGraph::holdController(int track, int slot, int parameter, bool held)
{
    if (auto *device = d->slotAt(track, slot);
        device && juce::isPositiveAndBelow(parameter, (int)device->controlled.size()))
        device->controlled[(size_t)parameter] = held ? 1 : 0;
}
double RenderGraph::parameterBeat(int track, int slot, Frame frame, bool playing, bool loop) const
{
    if (auto *device = d->slotAt(track, slot); playing && device)
    {
        frame -= device->upstreamLatency;
        if (loop && d->wrapped)
        {
            const auto bounds = sampleRange(true);
            const auto n = bounds.getLength();
            frame = bounds.getStart() + ((frame - bounds.getStart()) % n + n) % n;
        }
    }
    return std::max(0., frameToBeat(frame));
}

bool RenderGraph::applyingAutomation() noexcept { return writingAutomation; }

juce::AudioProcessor* RenderGraph::processor(int track, int slot) const {
    auto* device = d->slotAt(track, slot);
    return device ? device->instance.get() : nullptr;
}

bool canPrintVectorArpeggio(const Track& track)
{
    const auto& slot = track.instrumentPlugin;
    const auto& identifier = slot.identifier.isEmpty() ? track.instrument : slot.identifier;
    return track.type == "midi" && !track.freeze && !slot.bypass &&
           (identifier == "vector" || identifier == "builtin:vector");
}

juce::Result printVectorArpeggio(const Session& session, const juce::String& trackId,
                                const juce::String& clipId, Track& printed)
{
    using namespace juce;
    const auto source = std::find_if(session.tracks.begin(), session.tracks.end(),
                                    [&](const auto& track) { return track.id == trackId; });
    if (source == session.tracks.end() || !canPrintVectorArpeggio(*source))
        return Result::fail("Select an unfrozen MIDI clip on a native Vector Poly track.");
    const auto clip = std::find_if(source->clips.begin(), source->clips.end(),
                                 [&](const auto& candidate) { return candidate.id == clipId; });
    if (clip == source->clips.end() || !std::isfinite(clip->beat + clip->length) ||
        clip->beat < 0. || clip->length <= 0.)
        return Result::fail("Select a MIDI clip to print.");
    if (auto valid = validateConductor(session); valid.failed())
        return valid;
    if (session.renderRate != 44100 && session.renderRate != 48000 &&
        session.renderRate != 88200 && session.renderRate != 96000)
        return Result::fail("Choose a supported project render sample rate.");

    auto isolated = session;
    isolated.tracks = {*source};
    isolated.masterInserts.clear();
    isolated.masterPostFx.clear();
    isolated.masterParameterLanes.clear();
    auto& track = isolated.tracks.front();
    track.mute = track.solo = track.armed = false;
    track.inserts.clear();
    track.postFx.clear();
    track.sends.clear();
    track.outputId = {};
    // Reuse the arrangement playback path for compiled MIDI, chased notes, automation and tempo.
    constexpr int block = 512;
    AudioFormatManager formats;
    AudioPluginFormatManager plugins;
    KnownPluginList known;
    RenderGraph graph(isolated, formats, plugins, known, session.renderRate, block, true);
    if (graph.errors.isNotEmpty()) return Result::fail(graph.errors);
    auto* synth = dynamic_cast<VectorSynth*>(graph.processor(0, -1));
    if (!synth) return Result::fail("Could not open the native Vector Poly instrument.");
    const Range<Frame> frames{graph.beatToFrame(clip->beat), graph.beatToFrame(clip->beat + clip->length)};
    if (frames.isEmpty()) return Result::fail("The selected MIDI clip is too short to print.");

    Track result = makeTrack("midi", source->name + " - Arp print", 0);
    result.colour = source->colour;
    result.gain = source->gain;
    result.pan = source->pan;
    result.panAutomation = source->panAutomation;
    result.outputId = source->outputId;
    result.mute = true;
    result.instrument = result.instrumentPlugin.identifier = "vector";
    MemoryBlock state;
    synth->getStateInformation(state);
    VectorSynth plain;
    plain.setStateInformation(state.getData(), int(state.getSize()));
    plain.state.getParameter("arpMode")->setValueNotifyingHost(0.f);
    plain.getStateInformation(state);
    result.instrumentPlugin.state = state.toBase64Encoding();
    for (auto lane : source->parameterLanes)
    {
        if (lane.instanceId != source->instrumentPlugin.instanceId) continue;
        auto* parameter = findParameter(plain, lane.parameterId, lane.parameterIndex, lane.parameterName);
        if (!parameter || stableId(*parameter).startsWith("arp")) continue;
        lane.id = Uuid().toString();
        lane.instanceId = result.instrumentPlugin.instanceId;
        result.parameterLanes.push_back(std::move(lane));
    }
    auto& recorded = result.clips.emplace_back();
    recorded.name = (clip->name.isNotEmpty() ? clip->name : source->name) + " - Arp print";
    recorded.beat = clip->beat;
    recorded.length = clip->length;
    struct Collector final : VectorSynth::ArpTrace
    {
        Collector(RenderGraph& source, Clip& clip, Range<Frame> span) : graph(source), output(clip), bounds(span) {}
        RenderGraph& graph;
        Clip& output;
        Range<Frame> bounds;
        std::optional<VectorSynth::ArpEvent> active;
        void close(Frame frame, float release)
        {
            if (!active) return;
            const auto start = std::max(bounds.getStart(), active->frame);
            const auto end = std::min(bounds.getEnd(), frame);
            if (end > start)
            {
                const auto relativeBeat = [&](Frame at)
                {
                    if (at == bounds.getStart()) return 0.;
                    if (at == bounds.getEnd()) return output.length;
                    return jlimit(0., output.length, graph.frameToBeat(at) - output.beat);
                };
                const auto beat = relativeBeat(start), duration = relativeBeat(end) - beat;
                if (duration > 0.)
                    output.notes.push_back({active->pitch, beat, duration, active->velocity, active->channel, release});
            }
            active.reset();
        }
        void arpEvent(const VectorSynth::ArpEvent& event) override
        {
            if (event.on)
            {
                close(event.frame, 0.f);
                active = event;
            }
            else
                close(event.frame, event.velocity);
        }
    } collector(graph, recorded, frames);
    synth->setArpTrace(&collector);
    ScopeGuard disconnect{[&] { synth->setArpTrace(nullptr); }};
    AudioBuffer<float> audio(2, block);
    const auto renderEnd = std::max(graph.length(), frames.getEnd());
    for (Frame first = 0; first < frames.getEnd();)
    {
        const int count = int(std::min<Frame>(block, renderEnd - first));
        AudioBuffer<float> view(audio.getArrayOfWritePointers(), 2, count);
        graph.render(view, first, count, true, nullptr, first == 0);
        first += count;
    }
    collector.close(frames.getEnd(), 0.f);
    if (recorded.notes.empty())
        return Result::fail("Vector Poly did not play any arpeggiated notes in this clip. Check Note order and the step pattern.");
    printed = std::move(result);
    return Result::ok();
}

void RenderGraph::noteAuditionRoutes(std::vector<int>& roots) const
{
    roots.clear();
    if (d->pianoTrack < 0 && !d->drainingPiano) return;
    const auto grace = Frame(std::llround(d->rate * .15));
    for (size_t index = 0; index < d->tracks.size(); ++index)
        if (const auto& preview = d->tracks[index].piano;
            preview && (int(index) == d->pianoTrack ||
                        (preview->tailEnd >= 0 && preview->tailEnd + grace >= d->auditionFrame)))
            roots.push_back(int(index));
}

int RenderGraph::noteAuditionRoute(const juce::String& id) const
{
    auto target = std::find_if(d->tracks.begin(), d->tracks.end(), [&](const auto &t) { return t.id == id; });
    return target != d->tracks.end() && target->piano && !target->instrument.bypass ? int(target - d->tracks.begin()) : -1;
}

std::function<void()> RenderGraph::prepareNoteAuditionTailRefresh(const std::vector<int>& roots)
{
    // Query hosted devices on the control thread outside the audio callback gate.
    auto tails = d->measurePianoTails(roots);
    return [data = d.get(), tails = std::move(tails)] { data->installPianoTails(tails); };
}

bool RenderGraph::beginNoteAudition(const juce::String &id, int pitch, int channel, float velocity,
                                    std::uint64_t token)
{
    const auto route = noteAuditionRoute(id);
    if (route < 0 || !token) return false;
    endNoteAudition();
    auto &preview = *d->tracks[size_t(route)].piano;
    preview.pitch = pitch;
    preview.channel = channel;
    preview.velocity = velocity;
    preview.requested = token;
    d->pianoTrack = route;
    d->tailBudget = Frame(std::llround(d->rate * preview.tailSeconds)) + d->totalLatency;
    d->drainingPiano = false;
    return true;
}
void RenderGraph::endNoteAudition()
{
    if (d->pianoTrack < 0)
        return;
    auto &preview = *d->tracks[(size_t)d->pianoTrack].piano;
    preview.requested = 0;
    preview.releasedAt = d->auditionFrame;
    preview.tailEnd = std::max(preview.tailEnd, d->auditionFrame + d->tailBudget);
    d->lastTailEnd = std::max(d->lastTailEnd, preview.tailEnd);
    d->pianoTrack = -1;
    d->quietFrames = 0;
    d->drainingPiano = true;
}

void RenderGraph::reset() {
    for (auto& channel : d->tracks)
    {
        ++channel.gainEpoch;
        channel.inputBlend.setCurrentAndTargetValue(0.f);
        channel.inputRouteBlend.setCurrentAndTargetValue(1.f);
    }
    endNoteAudition();
    d->resetPianoTails();
    for(auto& ch:d->tracks)if(ch.piano){ch.piano->sounding=0;ch.piano->held={};ch.piano->pedals={};}
    d->wrapped = false;
    d->visit([](auto& p) { p.reset(); });
    d->visitSlots([](Slot& slot){slot.mainAlignment.clear();slot.keyAlignment.clear();});
    for (auto& ch : d->tracks) { ch.alignment.clear(); ch.panic = true; ch.peak[0] = ch.peak[1] = 0;
        for(auto& send:ch.sends){send.preDelay.clear();send.postDelay.clear();send.levels(true);}}

    d->peak[0] = d->peak[1] = 0;
}

void RenderGraph::setMidiCycleMonitor(const juce::String& id)
{
    const auto loop = sampleRange(true);
    const auto clock = d->clock();
    for (auto& channel : d->tracks)
    {
        channel.cycleEdge = false;
        channel.cycleInput = id.isNotEmpty() && (channel.id == id || channel.armed) && channel.midiChannel;
        channel.cycleRelease.clear();
        channel.cycleChase.clear();
        for (auto& owned : channel.cycleControllers)
            owned.reset();
        if (channel.cycleInput)
        {
            channel.performance.finish(channel.cycleRelease, loop.getEnd(), clock.midiScale());
            channel.performance.chase(channel.cycleChase, loop.getStart(), clock.midiScale());
            d->midi.ensureSize(d->midiCapacity.load() +
                               size_t(channel.cycleRelease.getNumEvents() + channel.cycleChase.getNumEvents()) *
                                   16);
        }
    }
}

void RenderGraph::restartLoop()
{
    for(auto& channel:d->tracks)++channel.gainEpoch;
    // Release notes from the previous pass, while keeping delay lines and effect tails continuous.
    d->wrapped = true;
    for (auto& channel : d->tracks)
    {
        if (channel.cycleInput)
            channel.cycleEdge = true;
        else
            channel.panic = true;
    }
}

namespace
{
struct PreparedPerformance
{
    MidiTimeline next, retired;
    juce::MidiBuffer messages;
    MidiTimeline::ClockReconcile reconcile;
    size_t prepare(const Channel &channel, const Track &track, const ScoreClock &oldClock,
                   const ScoreClock &newClock, int block)
    {
        next.build(track.clips, &newClock.map);
        reconcile = next.prepareClockReconciliation(channel.performance, channel.previousPerformance);
        const auto current = channel.performance.reserveBytes(oldClock.midiScale(), block);
        const auto prior = channel.previousPerformance.reserveBytes(channel.lastDelivered.scale, block);
        const auto bytes = std::max(current, prior) + 2 * next.reserveBytes(newClock.midiScale(), block);
        messages.ensureSize(bytes);
        return bytes;
    }
    void commit(Channel &ch, MidiTimeline::Cursor oldTime, MidiTimeline::Cursor newTime, bool rolling)
    {
        // Multiple MIDI or conductor commits before the next callback all compare
        // with the last schedule actually heard, in that original clock domain.
        if (rolling && !ch.panic)
            reconcile(ch.editPending ? ch.previousPerformance : ch.performance, messages,
                      ch.editPending ? ch.lastDelivered : oldTime, newTime);
        if (!ch.editPending)
        {
            std::swap(ch.previousPerformance, retired);
            std::swap(ch.previousPerformance, ch.performance);
            ch.lastDelivered = oldTime;
        }
        std::swap(ch.performance, next);
        ch.editMessages.swapWith(messages);
        ch.editPending = rolling && !ch.panic;
    }
};
} // namespace
RenderGraph::MidiCommit RenderGraph::prepareMidiTrack(const Session &session, const juce::String &id, double rate,
                                                      int block)
{
    if (session.tracks.size() != d->tracks.size() || !d->score->matches(session) ||
        midiUpdateTopology(session) != d->midiTopology)
        return {};
    const auto it =
        std::find_if(session.tracks.begin(), session.tracks.end(), [&](const Track &t) { return t.id == id; });
    if (it == session.tracks.end() || it->type != "midi")
        return {};
    auto &ch = d->tracks[size_t(it - session.tracks.begin())];
    if (ch.frozen || !ch.midiChannel || ch.id != id ||
        ch.instrument.id !=
            (it->instrumentPlugin.identifier.isEmpty() ? it->instrument : it->instrumentPlugin.identifier) ||
        ch.instrument.instanceId != it->instrumentPlugin.instanceId)
        return {};
    struct Edit
    {
        PreparedPerformance performance;
        juce::MidiBuffer midi, part, collected;
        size_t bytes = 0;
    };
    auto edit = std::make_shared<Edit>();
    const auto clock = d->clock(rate);
    const auto scale = clock.midiScale();
    const auto needed = edit->performance.prepare(ch, *it, clock, clock, block);
    if (needed > d->midiCapacity.load())
    {
        edit->bytes = needed;
        edit->midi.ensureSize(needed);
        edit->part.ensureSize(needed);
        edit->collected.ensureSize(needed);
    }
    return [this, edit, &ch, scale](Frame cursor, bool rolling) {
        edit->performance.commit(ch, {cursor, scale}, {cursor, scale}, rolling);
        if (edit->bytes > d->midiCapacity.load())
        {
            d->midi.swapWith(edit->midi);
            d->partMidi.swapWith(edit->part);
            d->collectedMidi.swapWith(edit->collected);
            d->midiCapacity.store(edit->bytes);
        }
    };
}
std::shared_ptr<const elasticAudio::Snapshot> RenderGraph::loadedElastic() const
{
    // These snapshots change only on the message thread when a complete audio
    // edit is installed. The audio callback only dereferences its mapped samples.
    auto result = std::make_shared<elasticAudio::Snapshot>();
    for (const auto& track : d->tracks)
        result->entries.insert(track.loadedElastic.entries.begin(), track.loadedElastic.entries.end());
    return result;
}

RenderGraph::GainCommit
RenderGraph::prepareClipGains(const Session &session, const juce::String &trackId,
                              const std::vector<juce::String> &ids, juce::String &error,
                              const std::vector<std::pair<juce::String, ClipGain>> *changes)
{
    if (ids.empty() || !d->score->matches(session))
    {
        error = "The clip selection or conductor is no longer current.";
        return {};
    }
    auto track =
        std::find_if(session.tracks.begin(), session.tracks.end(), [&](const auto &t) { return t.id == trackId; });
    auto channel =
        std::find_if(d->tracks.begin(), d->tracks.end(), [&](const auto &c) { return c.id == trackId; });
    if (track == session.tracks.end() || channel == d->tracks.end() || track->type != "audio" || track->freeze ||
        channel->frozen)
    {
        error = "Select an unfrozen audio track.";
        return {};
    }
    struct Edit
    {
        std::shared_ptr<gainRender::Stage> stage;
        std::shared_ptr<const gainRender::Shape> next;
    };
    std::vector<Edit> edits;
    std::set<juce::String> pending(ids.begin(), ids.end());
    if (pending.size() != ids.size())
    {
        error = "A clip occurs more than once in the edit.";
        return {};
    }
    std::map<juce::String, const ClipGain *> overrideValues;
    if (changes)
    {
        for (const auto &change : *changes)
            if (!pending.count(change.first) || !overrideValues.emplace(change.first, &change.second).second)
            {
                error = "The preview and clip selection differ.";
                return {};
            }
        if (overrideValues.size() != pending.size())
        {
            error = "The preview is missing a clip.";
            return {};
        }
    }
    std::map<juce::String, const Clip *> requested;
    for (const auto &c : track->clips)
        if (pending.count(c.id))
            requested[c.id] = &c;
    for (const auto &region : channel->regions)
    {
        const auto &stage = region.gainStage;
        if (!pending.count(stage->id))
            continue;
        const auto found = requested.find(stage->id);
        if (found == requested.end() || !stage->geometryMatches(*found->second))
        {
            error = "Clip source or placement changed during gain editing.";
            return {};
        }
        const auto &clip = *found->second;
        const auto &gain = changes ? *overrideValues.at(stage->id) : clip.gain;
        if (auto r = clipGain::validate(gain); r.failed())
        {
            error = r.getErrorMessage();
            return {};
        }
        if ((gain.sourceAnchor >= 0 ? gain.sourceAnchor : clip.offset) !=
            (stage->sourceAnchor >= 0 ? stage->sourceAnchor : stage->offset))
        {
            error = "Clip source anchor changed during gain editing.";
            return {};
        }
        if (stage->shape->gain != gain)
            edits.push_back({stage, std::make_shared<gainRender::Shape>(gain)});
        pending.erase(stage->id);
    }
    if (!pending.empty())
    {
        error = "An edited audio clip is no longer available.";
        return {};
    }
    return [ch = &*channel, edits = std::move(edits)](Frame at, bool rolling) mutable
    {
        for (auto &edit : edits)
            edit.stage->exchange(edit.next, at, ch->gainEpoch, rolling);
    };
}

RenderGraph::AudioCommit RenderGraph::buildAudioTrack(const Session& session, const juce::String& trackId,
                                                      double rate, const std::function<bool()>& cancelled,
                                                      juce::String& error)
{
    const auto track = std::find_if(session.tracks.begin(), session.tracks.end(),
                                    [&](const auto& t) { return t.id == trackId && t.type == "audio"; });
    if (track == session.tracks.end())
    {
        error = "Audio track was removed.";
        return {};
    }
    auto regions = std::make_shared<std::vector<Region>>();
    auto loaded = std::make_shared<elasticAudio::Snapshot>();
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::map<juce::String, std::shared_ptr<SourceAudio>> sources;
    juce::StringArray issues;
    auto lookup = [&](const juce::String& name)
    {
        auto& src = sources[name];
        if (!src)
        {
            src = std::make_shared<SourceAudio>();
            if (auto loaded = src->load(session.folder.getChildFile(name), formats, name); loaded.failed())
                issues.addIfNotAlreadyThere(loaded.getErrorMessage());
        }
        return src;
    };
    ScoreSpec spec(session);
    elasticAudio::SourceHashes inputHashes;
    compileRegions(
        session, spec.map, rate, *track, *regions, lookup, [](const auto& src)
        { src->fractionalOffset = true; }, issues, cancelled, nullptr, loaded.get(), &inputHashes);
    if (!issues.isEmpty())
    {
        error = issues.joinIntoString("\n");
        return {};
    }
    std::map<double, std::shared_ptr<const ResamplingKernel>> kernels;
    for (auto& r : *regions)
        r.audio->prepare(rate, kernels);
    placeRegions(*regions, spec.clock(rate));
    return [trackId, regions, loaded](RenderGraph& graph)
    {
        for (auto& ch : graph.d->tracks)
            if (ch.id == trackId)
            {
                ch.regions.swap(*regions);
                ch.loadedElastic.entries.swap(loaded->entries);
                return;
            }
    };
}

bool RenderGraph::matchesTopology(const Session& session) const
{
    return session.tracks.size() == d->tracks.size() && midiUpdateTopology(session) == d->midiTopology;
}

std::function<bool()> RenderGraph::prepareEffectBypass(const Session& session)
{
    if (d->offline || !d->latencySnapshot || session.tracks.size() != d->tracks.size() ||
        midiUpdateTopology(session, false) != d->effectTopology || !d->matchesPrintedClocks(session))
        return {};

    struct Change { Slot* slot; bool bypass; size_t channel; };
    std::vector<Change> changes;
    const auto collect = [&](std::vector<Slot>& live, const std::vector<PluginSlot>& requested, size_t channel,
                             size_t printed = 0) {
        if (live.size() != requested.size() || printed > live.size()) return false;
        for (size_t i = printed; i < live.size(); ++i)
        {
            auto& slot = live[i];
            const auto& model = requested[i];
            if (slot.bypass == model.bypass) continue;
            // A changed alignment or sidechain requires the graph's normal routing setup.
            if (!slot.instance || slot.reportedLatency != 0 || slot.instance->getLatencySamples() != 0 ||
                model.sidechainTrackId.isNotEmpty())
                return false;
            changes.push_back({&slot, model.bypass, channel});
        }
        return true;
    };
    for (size_t i = 0; i < d->tracks.size(); ++i)
    {
        auto& channel = d->tracks[i];
        const auto& track = session.tracks[i];
        if (channel.frozen != track.freeze.has_value()) return {};
        const auto printed = track.freeze ? track.freeze->insertIds.size() : size_t(0);
        if (!collect(channel.effects.inserts, track.inserts, i, printed) ||
            !collect(channel.effects.post, track.postFx, i))
            return {};
    }
    const auto master = d->tracks.size();
    if (!collect(d->masterEffects.inserts, session.masterInserts, master) ||
        !collect(d->masterEffects.post, session.masterPostFx, master))
        return {};

    auto report = std::make_shared<LatencyReport>(*d->latencySnapshot);
    for (const auto& change : changes)
    {
        auto& devices = report->channels[change.channel].devices;
        const auto row = std::find_if(devices.begin(), devices.end(), [&](const auto& device) {
            return device.instanceId == change.slot->instanceId;
        });
        if (row == devices.end()) return {};
        row->bypass = change.bypass;
    }
    return [this, changes = std::move(changes), topology = midiUpdateTopology(session),
            snapshot = LatencySnapshot(std::move(report))]() mutable {
        for (const auto& change : changes)
        {
            if (!change.bypass) change.slot->instance->reset();
            if (change.slot->instance->getLatencySamples() != 0) return false;
        }
        for (const auto& change : changes)
        {
            auto& slot = *change.slot;
            slot.bypass = slot.status.bypassed = change.bypass;
            if (!slot.bypass)
                for (auto& lane : slot.lanes) lane.lastTarget = lane.lastObserved = -1.f;
        }
        d->midiTopology.swapWith(topology);
        d->latencySnapshot.swap(snapshot);
        return true;
    };
}

std::function<bool()> RenderGraph::prepareEffectRack(const Session& before, const Session& after,
                                                    juce::AudioPluginFormatManager& plugins, const juce::KnownPluginList& known)
{
    if (d->offline || !d->latencySnapshot || d->automationPreviewKind || before.folder != after.folder ||
        before.tracks.size() != after.tracks.size() || !matchesTopology(before) || !d->matchesPrintedClocks(after))
        return {};

    const auto sameOrder = [](const auto& old, const auto& next) {
        return std::equal(old.begin(), old.end(), next.begin(), next.end(),
                          [](const auto& a, const auto& b) { return a.instanceId == b.instanceId; });
    };
    int channel = -2;
    if (!sameOrder(before.masterInserts, after.masterInserts) || !sameOrder(before.masterPostFx, after.masterPostFx))
        channel = -1;
    for (size_t i = 0; i < before.tracks.size(); ++i)
    {
        const auto& old = before.tracks[i];
        const auto& next = after.tracks[i];
        if (sameOrder(old.inserts, next.inserts) && sameOrder(old.postFx, next.postFx)) continue;
        if (channel != -2) return {};
        channel = int(i);
    }
    if (channel == -2 || midiUpdateTopology(before, true, channel) != midiUpdateTopology(after, true, channel))
        return {};

    const auto master = channel == -1;
    const auto index = master ? d->tracks.size() : size_t(channel);
    auto& rack = master ? d->masterEffects : d->tracks[index].effects;
    const auto* previous = master ? nullptr : &before.tracks[index];
    const auto* requested = master ? nullptr : &after.tracks[index];
    size_t printed = 0;
    if (previous)
    {
        const auto& target = d->tracks[index];
        if (!target.process || target.frozen != bool(previous->freeze) || target.frozen != bool(requested->freeze))
            return {};
        if (target.frozen)
        {
            if (previous->freeze->id != requested->freeze->id || !freeze::prefixMatches(*previous) ||
                !freeze::prefixMatches(*requested) || previous->freeze->insertIds != requested->freeze->insertIds)
                return {};
            printed = previous->freeze->insertIds.size();
        }
    }

    const auto latency = d->latencySnapshot;
    const auto& routing = latency->channels[index];
    const bool frozen = previous && previous->freeze.has_value();
    const auto insertClock = frozen ? d->tracks[index].printDelay : routing.input;
    const auto latencyMatches = [](const Slot& slot) {
        return slot.reportedLatency == latencyOf(slot);
    };
    struct Existing { Slot* slot; const PluginSlot* model; const DeviceDelay* timing; };
    std::map<juce::String, Existing> existing;
    const auto remember = [&](std::vector<Slot>& live, const std::vector<PluginSlot>& models, bool post, size_t first) {
        if (live.size() != models.size()) return false;
        for (size_t i = first; i < live.size(); ++i)
        {
            auto& slot = live[i];
            const auto& model = models[i];
            const auto address = post ? postSlot(int(i)) : int(i);
            const auto timing = std::find_if(routing.devices.begin(), routing.devices.end(), [&](const auto& row) {
                return row.slot == address && row.instanceId == model.instanceId;
            });
            if (model.instanceId.isEmpty() || !latencyMatches(slot) || slot.instanceId != model.instanceId ||
                timing == routing.devices.end() || timing->processing != slot.reportedLatency ||
                !existing.emplace(slot.instanceId, Existing{&slot, &model, &*timing}).second)
                return false;
        }
        return true;
    };
    if (!remember(rack.inserts, previous ? previous->inserts : before.masterInserts, false, printed) ||
        !remember(rack.post, previous ? previous->postFx : before.masterPostFx, true, 0))
        return {};

    struct Edit
    {
        BusEffects effects;
        std::vector<std::pair<Slot*, Slot*>> retained;
        std::vector<Slot*> added;
        ~Edit()
        {
            effects.visit([](auto& processor) {
                processor.setPlayHead(nullptr);
                processor.releaseResources();
            });
        }
    };
    auto edit = std::make_shared<Edit>();
    auto report = std::make_shared<LatencyReport>(*latency);
    auto& rows = report->channels[index].devices;
    rows.erase(std::remove_if(rows.begin(), rows.end(), [](const auto& device) { return device.slot != -1; }), rows.end());
    const auto catalog = known.getTypes();
    const auto& lanes = requested ? requested->parameterLanes : after.masterParameterLanes;
    std::set<juce::String> desiredIds;
    const auto sameMapping = [](const MidiBinding& a, const MidiBinding& b) {
        return std::tie(a.parameterId, a.parameterName, a.parameterIndex, a.channel, a.cc) ==
               std::tie(b.parameterId, b.parameterName, b.parameterIndex, b.channel, b.cc);
    };
    const auto plan = [&](std::vector<Slot>& staged, const std::vector<PluginSlot>& models, bool post,
                          size_t first, int clock, int expectedEnd) {
        staged.resize(models.size());
        for (size_t i = first; i < models.size(); ++i)
        {
            const auto& model = models[i];
            if (model.instanceId.isEmpty() || !desiredIds.insert(model.instanceId).second) return false;
            auto& target = staged[i];
            const auto address = post ? postSlot(int(i)) : int(i);
            if (const auto found = existing.find(model.instanceId); found != existing.end())
            {
                const auto& old = *found->second.model;
                auto timing = *found->second.timing;
                // Retain a running device and its buffers only on the same content clock.
                if (clock != timing.incoming - timing.inputWait || model.identifier != old.identifier ||
                    !model.classId.equalsIgnoreCase(old.classId) || model.bypass != old.bypass ||
                    model.sidechainTrackId != old.sidechainTrackId ||
                    (!model.midiBindings.empty() && address != timing.slot) ||
                    !std::equal(model.midiBindings.begin(), model.midiBindings.end(),
                                old.midiBindings.begin(), old.midiBindings.end(), sameMapping))
                    return false;
                clock = timing.incoming + timing.processing;
                timing.slot = address;
                rows.push_back(std::move(timing));
                edit->retained.emplace_back(&target, found->second.slot);
            }
            else
            {
                // New devices and devices restored by history are prepared before taking the callback lock.
                if (model.sidechainTrackId.isNotEmpty() || !model.midiBindings.empty()) return false;
                juce::StringArray errors;
                auto slot = loadSlot(model, plugins, catalog, d->rate, d->block, errors, after.folder);
                if (!slot.instance || !errors.isEmpty() ||
                    (slot.instance->getBusCount(true) > 1 && slot.instance->getChannelCountOfBus(true, 1) > 0))
                    return false;
                auto& processor = *slot.instance;
                processor.setNonRealtime(false);
                processor.setRateAndBufferSizeDetails(d->rate, d->block);
                processor.prepareToPlay(d->rate, d->block);
                slot.upstreamLatency = clock;
                slot.controlled.assign(size_t(processor.getParameters().size()), 0);
                slot.lanes = bindParameterLanes(slot, lanes, routing.id);
                target = std::move(slot);
                if (!latencyMatches(target)) return false;
                edit->added.push_back(&target);
                rows.push_back({model.instanceId, processor.getName(), {}, address, clock, 0, 0, 0, model.bypass});
            }
        }
        return clock == expectedEnd;
    };
    if (!plan(edit->effects.inserts, requested ? requested->inserts : after.masterInserts, false,
              printed, insertClock, routing.preFader) ||
        !plan(edit->effects.post, requested ? requested->postFx : after.masterPostFx, true,
              0, routing.preFader, routing.output))
        return {};

    std::vector<const Slot*> current;
    current.reserve(existing.size());
    for (const auto& [id, entry] : existing)
    {
        if (desiredIds.count(id) == 0 &&
            (entry.model->sidechainTrackId.isNotEmpty() || !entry.model->midiBindings.empty()))
            return {};
        current.push_back(entry.slot);
    }
    return [this, &rack, edit = std::move(edit), current = std::move(current), latency, latencyMatches,
            topology = midiUpdateTopology(after), effectTopology = midiUpdateTopology(after, false),
            snapshot = LatencySnapshot(std::move(report))]() mutable {
        if (d->latencySnapshot != latency ||
            !std::all_of(current.begin(), current.end(), [&](const auto* slot) { return latencyMatches(*slot); }) ||
            !std::all_of(edit->added.begin(), edit->added.end(), [&](const auto* slot) { return latencyMatches(*slot); }))
            return false;
        for (auto* slot : edit->added) slot->instance->setPlayHead(&d->head);
        for (const auto& [target, source] : edit->retained) *target = std::move(*source);
        rack.inserts.swap(edit->effects.inserts);
        rack.post.swap(edit->effects.post);
        d->midiTopology.swapWith(topology);
        d->effectTopology.swapWith(effectTopology);
        d->latencySnapshot.swap(snapshot);
        return true;
    };
}

RenderGraph::ConductorCommit RenderGraph::prepareConductor(const Session &session, double rate, int block,const elasticAudio::Snapshot* staged)
{
    if (d->offline || d->projectFolder != session.folder || !matchesTopology(session))
        return {};
    struct Change
    {
        std::shared_ptr<const ScoreSpec> score;
        std::map<juce::String, std::shared_ptr<SourceAudio>> sources;
        std::vector<std::vector<Region>> regions;
        std::vector<elasticAudio::Snapshot> loaded;
        std::vector<PreparedPerformance> midi;
        juce::MidiBuffer main, part, collected;
        size_t capacity = 32768;
        std::set<SourceAudio *> fractional;
        std::shared_ptr<const ResamplingKernel> unityKernel;
    };
    auto update = std::make_shared<Change>();
    update->score = std::make_shared<ScoreSpec>(session);
    const auto clock = update->score->clock(rate);
    const auto oldClock = d->clock(rate);
    update->midi.resize(d->tracks.size());
    update->loaded.resize(d->tracks.size());
    elasticAudio::SourceHashes inputHashes;
    juce::AudioFormatManager newFormats;
    std::map<double, std::shared_ptr<const ResamplingKernel>> preparedKernels;
    for (size_t i = 0; i < d->tracks.size(); ++i)
    {
        const auto &channel = d->tracks[i];
        auto &regions = update->regions.emplace_back();
        if (!channel.frozen && session.tracks[i].type == "audio")
        {
            juce::StringArray issues;
            auto lookup = [&](const juce::String &file) -> std::shared_ptr<SourceAudio> {
                if (const auto used = update->sources.find(file); used != update->sources.end())
                    return used->second;
                auto& source = update->sources[file];
                const auto loaded = d->sources.find(file);
                if (loaded != d->sources.end() && loaded->second->frames > 0)
                    return source = loaded->second;
                if (newFormats.getNumKnownFormats() == 0) newFormats.registerBasicFormats();
                auto opened = std::make_shared<SourceAudio>();
                if (auto result = opened->load(session.folder.getChildFile(file), newFormats, file); result.failed())
                {
                    issues.addIfNotAlreadyThere(result.getErrorMessage());
                    return {};
                }
                opened->prepare(rate, preparedKernels);
                return source = std::move(opened);
            };
            compileRegions(
                session,update->score->map,rate,session.tracks[i], regions, lookup,
                [&](const auto &src) { update->fractional.insert(src.get()); }, issues,{},staged,&update->loaded[i],&inputHashes);
            if (!issues.isEmpty())
                return {};
            for(auto& r:regions)if(r.elasticOriginSeconds)r.audio->prepare(rate,preparedKernels);
            placeRegions(regions, clock);
        }
        if (!channel.frozen && channel.midiChannel)
            update->capacity = std::max(
                update->capacity, update->midi[i].prepare(channel, session.tracks[i], oldClock, clock, block));
    }
    for (auto *source : update->fractional)
        if (source->rate == rate)
        {
            update->unityKernel = std::make_shared<ResamplingKernel>(rate, rate);
            break;
        }
    if (update->capacity > d->midiCapacity.load())
    {
        update->main.ensureSize(update->capacity);
        update->part.ensureSize(update->capacity);
        update->collected.ensureSize(update->capacity);
    }
    const auto song = timeline::bounds(session, false, update->score->map),
               loop = timeline::bounds(session, true, update->score->map);
    return [this, update, song, loop, rate, bars = session.bars](Frame oldFrame, bool rolling) {
        const auto prior = d->clock(rate), fresh = update->score->clock(rate);
        const auto newFrame = fresh.frame(prior.beat(oldFrame));
        const MidiTimeline::Cursor from{oldFrame, prior.midiScale()}, to{newFrame, fresh.midiScale()};
        for (auto *source : update->fractional)
        {
            source->fractionalOffset = true;
            if (source->rate == rate && !source->kernel)
                source->kernel = update->unityKernel;
        }
        d->score.swap(update->score);
        d->sources.swap(update->sources);
        d->bars = std::max(1, bars);
        d->songBeats = song;
        if (d->loopBeats != loop)
            d->wrapped = false;
        d->loopBeats = loop;
        for (size_t i = 0; i < d->tracks.size(); ++i)
        {
            auto &ch = d->tracks[i];
            ch.regions.swap(update->regions[i]);
            ch.loadedElastic.entries.swap(update->loaded[i].entries);
            if (!ch.frozen && ch.midiChannel)
                update->midi[i].commit(ch, from, to, rolling);
        }
        if (update->capacity > d->midiCapacity.load())
        {
            d->midi.swapWith(update->main);
            d->partMidi.swapWith(update->part);
            d->collectedMidi.swapWith(update->collected);
            d->midiCapacity.store(update->capacity);
        }
        return newFrame;
    };
}

void RenderGraph::setRanges(const Session& session) {
    d->bars = std::max(1, session.bars);
    setBeatRange(false, timeline::bounds(session, false, conductor()));
    setBeatRange(true, timeline::bounds(session, true, conductor()));
}

void RenderGraph::setBeatRange(bool loop, juce::Range<double> beats)
{
    if (loop)
    {
        if (beats != d->loopBeats) d->wrapped = false;
        d->loopBeats = beats;
    }
    else
        d->songBeats = beats;
}

juce::Range<double> RenderGraph::beatRange(bool loop) const{return loop?d->loopBeats:d->songBeats;}
juce::Range<std::int64_t> RenderGraph::sampleRange(bool loop) const {
    const auto beats = loop ? d->loopBeats : d->songBeats;
    const auto last = length();
    const auto start = juce::jlimit<Frame>(0, last - 1, beatToFrame(beats.getStart()));
    const auto end = juce::jlimit<Frame>(start + 1, last, beatToFrame(beats.getEnd()));
    return {start, end};
}

const ConductorMap& RenderGraph::conductor() const noexcept{return d->score->map;}
Frame RenderGraph::beatToFrame(double beat) const{return d->clock().frame(beat);}
double RenderGraph::frameToBeat(Frame frame) const{return d->clock().beat(frame);}
double RenderGraph::samplesPerBeat() const{return d->clock().spb;}
Frame RenderGraph::length() const{return std::max<Frame>(1,beatToFrame(d->score->map.barStart(d->bars)));}
LatencySnapshot RenderGraph::latencyReport() const {return d->latencySnapshot;}
int RenderGraph::latency() const {return d->totalLatency;}
bool RenderGraph::hasPrintedDelay() const
{
    return std::any_of(d->tracks.begin(), d->tracks.end(),
                       [&](const auto& ch)
                       {
                           return ch.keyDelay != printedDelay(ch, true, d->rate) ||
                                  ch.printDelay != printedDelay(ch, false, d->rate);
                       });
}
FreezePlaybackMap RenderGraph::loadedFreezes() const
{
    FreezePlaybackMap result;
    for (const auto& ch : d->tracks)
        if (ch.print)
            result[ch.id] = ch.print;
    return result;
}

std::function<void()> RenderGraph::prepareFreezeInstall(const Session& s, int i,
                                                        std::shared_ptr<const freezeRender::Playback> print,
                                                        juce::String& error)
{
    if (!juce::isPositiveAndBelow(i, int(d->tracks.size())) || s.tracks.size() != d->tracks.size() ||
        !d->score->matches(s) || midiUpdateTopology(s) != d->midiTopology)
    {
        error = "Mixer topology changed during freeze.";
        return {};
    }
    auto& ch = d->tracks[size_t(i)];
    const auto& track = s.tracks[size_t(i)];
    if (!track.freeze || !freeze::prefixMatches(track) || ch.id != track.id || !print ||
        !print->matches(s.folder, *track.freeze))
    {
        error = "Frozen media or device boundary changed.";
        return {};
    }
    const size_t count = track.freeze->insertIds.size();
    if (count > ch.effects.inserts.size() ||
        (ch.frozen && (!ch.print || count != ch.print->receipt.insertIds.size())))
    {
        error = "A different live freeze boundary requires a graph rebuild.";
        return {};
    }
    auto openEditor = [](const Slot& slot)
    { return slot.instance && slot.instance->getActiveEditor() != nullptr; };
    if (openEditor(ch.instrument) ||
        std::any_of(ch.effects.inserts.begin(), ch.effects.inserts.begin() + count, openEditor))
    {
        error = "Close the source or affected insert editor before installing its print.";
        return {};
    }
    struct Edit
    {
        std::vector<Region> regions;
        elasticAudio::Snapshot assets;
        std::vector<Slot> prefix;
        Slot instrument;
        std::unique_ptr<PianoPreview> piano;
        MidiTimeline midi, previous;
        std::shared_ptr<SourceAudio> main, key, mainLead, keyLead;
        std::vector<Channel::Outlet> outlets;
        std::vector<InstrumentBusInfo> buses;
        std::shared_ptr<const freezeRender::Playback> print;
        ~Edit()
        {
            auto release = [](Slot& slot)
            {
                if (slot.instance)
                {
                    slot.instance->releaseResources();
                    slot.instance->setPlayHead(nullptr);
                }
            };
            release(instrument);
            for (auto& slot : prefix)
                release(slot);
        }
    };
    auto edit = std::make_shared<Edit>();
    edit->prefix.resize(count);
    edit->print = std::move(print);
    edit->main = fromPrint(edit->print->main);
    edit->key = edit->print->main == edit->print->key ? edit->main : fromPrint(edit->print->key);
    std::map<double, std::shared_ptr<const ResamplingKernel>> kernels;
    edit->outlets=ch.outlets;
    if(ch.midiChannel)
    {
        if(auto valid=linkFrozenOutputs(*edit->print,edit->outlets,edit->buses);valid.failed())
        {error=valid.getErrorMessage();return {};}
        for(auto& outlet:edit->outlets)
        {
            outlet.print->prepare(d->rate,kernels);
            if(outlet.lead)outlet.lead->prepare(d->rate,kernels);
        }
    }
    edit->main->prepare(d->rate, kernels);
    if (edit->main != edit->key)
        edit->key->prepare(d->rate, kernels);
    if (edit->print->mainLead)
    {
        edit->mainLead = fromPrint(edit->print->mainLead);
        edit->mainLead->prepare(d->rate, kernels);
    }
    if (edit->print->keyLead)
    {
        edit->keyLead =
            edit->print->keyLead == edit->print->mainLead ? edit->mainLead : fromPrint(edit->print->keyLead);
        if (edit->keyLead != edit->mainLead)
            edit->keyLead->prepare(d->rate, kernels);
    }
    const bool keep = needsPrintClock(s, size_t(i));
    auto report = std::make_shared<LatencyReport>(*d->latencySnapshot);
    auto& devices = report->channels[size_t(i)].devices;
    devices.erase(
        std::remove_if(devices.begin(), devices.end(), [&](const auto& device)
                       { return device.slot == -1 || (device.slot >= 0 && size_t(device.slot) < count); }),
        devices.end());
    return [this, &ch, i, count, edit, report, keep]
    {
        d->latencySnapshot = report;
        if (d->pianoTrack == i)
            endNoteAudition();
        if (!ch.frozen)
        {
            ch.keyDelay = ch.tap.latency;
            ch.printDelay = count ? ch.effects.inserts[count - 1].upstreamLatency +
                                        ch.effects.inserts[count - 1].reportedLatency
                                  : ch.keyDelay;
        }
        ch.keepPrintClock = keep;
        ch.mainLead.swap(edit->mainLead);
        ch.keyLead.swap(edit->keyLead);
        ch.frozen = true;
        ch.outlets.swap(edit->outlets);
        ch.buses.swap(edit->buses);
        ch.armed = false;
        ch.frozenStart = double(edit->print->receipt.startFrame) / edit->print->receipt.sampleRate;
        ch.print.swap(edit->print);
        ch.frozenMain.swap(edit->main);
        ch.frozenKey.swap(edit->key);
        ch.regions.swap(edit->regions);
        ch.loadedElastic.entries.swap(edit->assets.entries);
        std::swap(ch.instrument, edit->instrument);
        ch.piano.swap(edit->piano);
        std::swap(ch.performance, edit->midi);
        std::swap(ch.previousPerformance, edit->previous);
        ch.editPending = false;
        for (size_t n = 0; n < count; ++n)
            std::swap(ch.effects.inserts[n], edit->prefix[n]);
    };
}

void RenderGraph::setFreezeSink(std::function<void(const Audio&, const Audio&)> sink)
{
    d->freezeSink = std::move(sink);
}
void RenderGraph::setFreezeOutputSink(std::function<void(int,const Audio&,int)> sink)
{
    d->freezeOutputSink=std::move(sink);
}
std::vector<InstrumentBusInfo> RenderGraph::instrumentOutputs(int track) const
{
    if(!juce::isPositiveAndBelow(track,int(d->tracks.size())))return {};
    return d->tracks[size_t(track)].buses;
}
std::pair<int, int> RenderGraph::freezeDelays() const
{
    if (!juce::isPositiveAndBelow(d->freezeTapTrack, int(d->tracks.size())))
        return {};
    const auto& ch = d->tracks[size_t(d->freezeTapTrack)];
    return {ch.preFaderLatency, ch.tap.latency};
}
void RenderGraph::cropFrozenSources(const Session& original, double end)
{
    const auto frame = beatToFrame(end);
    for (size_t i = 0; i < d->tracks.size() && i < original.tracks.size(); ++i)
    {
        auto& ch = d->tracks[i];
        const auto& t = original.tracks[i];
        if (!ch.frozen)
            continue;
        // If the selection cuts authored material, stop feeding immutable audio
        // at the cut, while live downstream processors continue through the tail.
        // A naturally finished performance retains its captured release.
        if (std::any_of(t.clips.begin(), t.clips.end(),
                        [&](const auto& clip) { return clip.beat + clip.length > end; }))
            ch.freezeCutoff = frame;
    }
}
void RenderGraph::setMasterFeedSink(std::function<void(int, const Audio &, bool)> sink)
{
    d->feedSink = std::move(sink);
}
void RenderGraph::setPreMasterSink(std::function<void(Frame, const Audio &)> sink)
{
    d->preMasterSink = std::move(sink);
}
float RenderGraph::level(int track, int channel) const {
    if (channel < 0 || channel > 1 || track < -1 || track >= (int) d->tracks.size()) return 0;
    return track < 0 ? d->peak[channel] : d->tracks[(size_t) track].peak[channel];
}

void RenderGraph::render(Audio& out, Frame first, int n, bool running, const juce::MidiBuffer* live, bool chase,
                         bool loop, bool recording, InputBlock input) {
    const auto clock=d->clock();
    auto& pos=d->head.info;
    clock.position(pos,first);
    pos.setIsPlaying(running); pos.setIsLooping(loop); pos.setIsRecording(recording);
    pos.setLoopPoints(juce::AudioPlayHead::LoopPoints{d->loopBeats.getStart(), d->loopBeats.getEnd()});
    out.clear();
    if (d->offline)
        input = {};
    if (!running && d->pianoTrack<0 && !d->drainingPiano && std::none_of(d->tracks.begin(), d->tracks.end(),
                                 [input](const Channel &ch)
                                 {
                                     if (input.inputs && ch.audioChannel && !ch.frozen &&
                                         (ch.inputBlend.getCurrentValue() > 0.f ||
                                          (input.monitor && ch.armed && input.inputs->select(ch.inputRoute).left)))
                                         return true;
                                     auto *synth = dynamic_cast<VectorSynth *>(ch.instrument.instance.get());
                                     auto *sampler = dynamic_cast<meridian::Processor*>(ch.instrument.instance.get());
                                     return (ch.armed && ch.instrument.instance) ||
                                            (synth && synth->wantsAudition()) || (sampler && sampler->wantsAudition());
                                 }))
    {
        if (d->feedSink && d->stem < 0)
            for (int index : d->order)
                if (d->tracks[(size_t)index].primary < 0)
                    d->feedSink(index, out, false);
        return;
    }

    SliceContext context{d->head, d->partMidi, d->collectedMidi, first, clock, running,
                         loop && running && d->wrapped, sampleRange(true), d->clipBeats.data(), input};
    Audio buf(d->channelBuffer.getArrayOfWritePointers(), 2, n);
    for (auto& ch : d->tracks) if(ch.tap.needed && ch.instrumentOwner<0) {
        Audio tapped(ch.tap.samples.getArrayOfWritePointers(),2,n);
        if(ch.frozen)
        {
            if(running)readFrozenAtClock(ch,true,tapped,d->readBuffer,context);
            else tapped.clear();
        }
        else if (ch.summingBus)
            tapped.clear();
        else
            renderSource(ch,tapped,d->readBuffer,d->fadeBuffer,d->clipBuffer,d->midi,context,live,chase);
        for(const auto& outlet:ch.outlets)
        {
            auto& target=d->tracks[size_t(outlet.strip)].tap;
            if(!target.needed)continue;
            Audio dry(target.samples.getArrayOfWritePointers(),2,n);
            if(ch.frozen && running)readFrozenAtClock(ch,true,dry,d->readBuffer,context,&outlet);
            else if(!ch.frozen && ch.instrument.instance && !ch.instrument.bypass && outlet.width>0)
                for(int c=0;c<2;++c)
                    dry.copyFrom(c,0,ch.instrument.outputWork,outlet.offset+std::min(c,outlet.width-1),0,n);
            else dry.clear();
        }
    }
    for (int index : d->order)
    {
        auto &ch = d->tracks[(size_t)index];
        if (!ch.process)
            continue;
        if(ch.frozen && (!ch.tap.needed || ch.frozenKey!=ch.frozenMain || ch.keyDelay!=ch.printDelay))
        {
            if(running)readFrozenAtClock(ch,false,buf,d->readBuffer,context);
            else buf.clear();
        }
        else if (ch.tap.needed)
        {
            for (int c = 0; c < 2; ++c)
                buf.copyFrom(c, 0, ch.tap.samples, c, 0, n);
        }
        else
            renderSource(ch, buf, d->readBuffer, d->fadeBuffer,d->clipBuffer, d->midi, context, live, chase);
        d->effectMidi.clear();
        runChain(ch.effects.inserts, buf, d->effectMidi, context);
        if(index==d->freezeTapTrack)
        {
            if(d->freezeSink)d->freezeSink(buf,ch.tap.samples);
            if(d->freezeOutputSink)
                for(const auto& outlet:ch.outlets)
                    d->freezeOutputSink(outlet.bus,d->tracks[size_t(outlet.strip)].tap.samples,n);
        }
        for (auto &send : ch.sends)
        {
            auto &target = d->tracks[(size_t)send.target].tap;
            sendEnvelope(send.automation, send.gain, send.envelope.data(), context, n, target.latency);
            send.balanceMoves = !send.balanceAutomation.empty() || send.balanceControl.isSmoothing();
            const auto balance = send.movingBalance();
            if (!send.balanceAutomation.empty())
                sendEnvelope(send.balanceAutomation, automation::panToUnit(send.balance),
                             send.balanceEnvelope.data(), context, n, target.latency);
            else if (balance)
                for (int i = 0; i < n; ++i)
                    send.balanceEnvelope[size_t(i)] = send.balanceControl.getNextValue();
            send.preDelay.addTo(target.samples, buf, send.preGain, send.permitted,
                                send.automation.empty() ? nullptr : send.envelope.data(), send.balance, balance);
        }
        // The fader sees samples delayed by the instrument and the pre-fader chain.
        for (int offset = 0; offset < n;) {
            const auto at = context.contentTime(offset, ch.preFaderLatency);
            const int samples = context.untilWrap(at, n - offset);
            Audio portion(buf.getArrayOfWritePointers(), 2, offset, samples);
            fader(ch,portion,at,clock,running);
            offset += samples;
        }
        runChain(ch.effects.post, buf, d->effectMidi, context);
        for (auto &send : ch.sends)
        {
            send.postDelay.addTo(d->tracks[(size_t)send.target].tap.samples, buf, send.postGain, send.permitted,
                                 send.automation.empty() ? nullptr : send.envelope.data(), send.balance,
                                 send.movingBalance());
            if (!send.balanceAutomation.empty())
                send.balanceControl.skip(n);
        }
        ch.alignment.process(buf);
        if (d->feedSink && d->stem < 0 && ch.primary < 0)
            d->feedSink(index, buf, ch.primaryPermitted && ch.direct);
        const bool groupFeed = ch.primary >= 0 && d->tracks[(size_t)ch.primary].process && ch.primaryPermitted;
        const bool print = d->isolated() && d->stem == index;
        const bool masterOut = !d->isolated() && ch.primary < 0 && ch.primaryPermitted && ch.direct &&
                               (!d->masterFeed || d->stem < 0 || index == d->stem);
        for (int c = 0; c < 2; ++c)
        {
            const bool metered = ch.primaryPermitted || print;
            ch.peak[c] = std::max(ch.peak[c] * (float)std::exp(-n / (.15 * d->rate)),
                                  metered ? buf.getMagnitude(c, 0, n) : 0.f);
            if (groupFeed)
                d->tracks[(size_t)ch.primary].tap.samples.addFrom(c, 0, buf, c, 0, n);
            if (print || masterOut)
                out.addFrom(c, 0, buf, c, 0, n);
        }
    }
    if (d->stem < 0 && !d->masterFeed) {
        if (d->preMasterSink)
            d->preMasterSink(first, out);
        d->effectMidi.clear();
        runChain(d->masterEffects.inserts, out, d->effectMidi, context);
        out.applyGain(d->master);
        runChain(d->masterEffects.post, out, d->effectMidi, context);
    }
    if(d->pianoTrack>=0 && !d->tracks[(size_t)d->pianoTrack].piano->pending())endNoteAudition();
    if (d->pianoTrack >= 0 || d->drainingPiano) d->auditionFrame += n;
    if(d->drainingPiano)
    {
        d->quietFrames = out.getMagnitude(0,n) < 1.e-5f && out.getMagnitude(1,n) < 1.e-5f ? d->quietFrames + n : 0;
        if (running || (d->auditionFrame >= d->lastTailEnd && d->quietFrames >= d->rate * .15))
            d->resetPianoTails();
    }
    for (int c = 0; c < 2; ++c)
        d->peak[c] = std::max(d->peak[c] * (float) std::exp(-n / (0.15 * d->rate)), out.getMagnitude(c, 0, n));
}

std::unique_ptr<juce::AudioFormatWriter> openWav(const juce::File& file, double rate, int channels, int bits,
    const std::unordered_map<juce::String,juce::String>& metadata) {
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    if (!stream) return {};
    using Format = juce::AudioFormatWriterOptions::SampleFormat;
    const auto options = juce::AudioFormatWriterOptions().withMetadataValues(metadata).withBitsPerSample(bits).withSampleRate(rate)
        .withNumChannels(channels).withSampleFormat(bits == 32 ? Format::floatingPoint : Format::integral);
    return juce::WavAudioFormat().createWriterFor(stream, options);
}
}
