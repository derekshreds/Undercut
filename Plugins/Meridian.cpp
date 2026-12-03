#include "Meridian.h"
#include "../Source/Engine/ResamplingKernel.h"
#include "DiscreteSwitch.h"
#include "MeridianResampler.h"
#include "MeridianState.h"
#include <algorithm>
#include <mutex>
#include <set>

namespace studio::meridian
{
using namespace juce;
namespace
{
enum Param
{
    gain,
    pan,
    tune,
    attack,
    decay,
    sustain,
    release,
    velocity,
    gate,
    reverse,
    choke,
    output
};
struct Spec
{
    const char *id;
    const char *name;
    const char *unit;
    float min, max, step, centre, initial;
};
constexpr Spec specs[]{{"gain", "Gain", "dB", -60, 12, .01f, 0, 0},
                       {"pan", "Pan", "%", -100, 100, .1f, 0, 0},
                       {"tune", "Tune", "st", -24, 24, .01f, 0, 0},
                       {"attack", "Attack", "ms", 0, 1000, .01f, 45, 0},
                       {"decay", "Decay", "ms", 2, 5000, .1f, 250, 250},
                       {"sustain", "Sustain", "%", 0, 100, .1f, 0, 100},
                       {"release", "Release", "ms", 2, 5000, .1f, 150, 55},
                       {"velocity", "Velocity", "%", 0, 100, .1f, 0, 75},
                       {"gate", "Gate", "", 0, 1, 1, 0, 0},
                       {"reverse", "Reverse", "", 0, 1, 1, 0, 0},
                       {"choke", "Choke group", "", 0, 8, 1, 0, 0},
                       {"output", "Output", "", 0, 3, 1, 0, 0}};
static_assert(std::size(specs) == detail::fields);
AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout out;
    out.add(std::make_unique<AudioParameterFloat>(ParameterID{"masterGain", 1}, "Master gain",
                                                  NormalisableRange<float>{-36, 6, .01f}, -3.f,
                                                  AudioParameterFloatAttributes().withLabel("dB")));
    for (int index = 0; index < padCount; ++index)
    {
        const auto name = "Pad " + String(index + 1);
        auto group =
            std::make_unique<AudioProcessorParameterGroup>("padGroup" + String(index + 1), name, " / ");
        for (int field = 0; field < detail::fields; ++field)
        {
            const auto &spec = specs[field];
            ParameterID id{padID(index, spec.id), 1};
            auto title = name + " " + spec.name;
            if (field == gate || field == reverse)
                group->addChild(std::make_unique<DiscreteSwitch>(id, title, false));
            else if (field == choke)
                group->addChild(std::make_unique<AudioParameterInt>(id, title, 0, 8, 0));
            else if (field == output)
                group->addChild(std::make_unique<AudioParameterChoice>(
                    id, title, StringArray{"Main", "Aux 1", "Aux 2", "Aux 3"}, 0));
            else
            {
                NormalisableRange<float> range{spec.min, spec.max, spec.step};
                if (spec.centre > spec.min && spec.centre < spec.max && spec.centre != 0)
                    range.setSkewForCentre(spec.centre);
                group->addChild(std::make_unique<AudioParameterFloat>(
                    id, title, range, spec.initial, AudioParameterFloatAttributes().withLabel(spec.unit)));
            }
        }
        out.add(std::move(group));
    }
    out.add(std::make_unique<AudioParameterChoice>(ParameterID{"keyboardMode", 1}, "Keyboard mode",
                                                   StringArray{"Pads", "Chromatic"}, 0));
    out.add(std::make_unique<AudioParameterInt>(ParameterID{"sourcePad", 1}, "Chromatic source pad", 0, 15, 0));
    out.add(std::make_unique<AudioParameterInt>(ParameterID{"rootNote", 1}, "Root MIDI note", 0, 127, 60));
    out.add(std::make_unique<AudioParameterChoice>(ParameterID{"chromaticLegato", 2}, "Chromatic play mode",
                                                   StringArray{"Polyphonic", "Mono legato"}, 0));
    NormalisableRange<float> glide{0.f, 600.f, .1f};
    glide.setSkewForCentre(105.f);
    out.add(std::make_unique<AudioParameterFloat>(ParameterID{"chromaticGlideMs", 2}, "Chromatic glide time",
        glide, 0.f, AudioParameterFloatAttributes().withLabel("ms")));
    return out;
}
struct Voice
{
    const Sample *sample = nullptr;
    const ResamplingKernel *fileKernel = nullptr;
    std::optional<SustainLoop> loop;
    int64_t sourceCursor = 0, bufferOrigin = 0, alignedRemaining = 0;
    bool aligned = false;
    int pad = 0, layer = 0, start = 0, end = 0, note = 36, channel = 1, choke = 0, attackLeft = 0,
        decayLeft = 0, releaseLeft = 0;
    bool preview = false, gated = false, keyDown = true, backwards = false;
    bool crossingLoop = false, finishLoopCrossfade = false;
    bool legato = false;
    uint64_t serial = 0;
    float env = 1, attackStep = 0, decayStep = 0, sustainLevel = 1, releaseStep = 0, v = 1, gl = 1, gr = 1,
          lastL = 0, lastR = 0;
    double pos = 0, step = 1, keyRatio = 1;
    double glideTarget = 1., glideFactor = 1.;
    int glideLeft = 0;
};
struct LegatoChannel
{
    struct Held
    {
        int count = 0, velocity = 0;
        uint64_t order = 0;
    };
    std::array<Held, 128> held{};
    int voice = -1, current = -1;
    uint64_t voiceSerial = 0;
    uint64_t order = 0;
};
struct Tail
{
    float l = 0, r = 0;
    int left = 0, bus = 0;
};
struct OutputPointers
{
    float *left = nullptr;
    float *right = nullptr;
};
struct Values
{
    std::array<float, detail::fields> p{};
    float left = 1, right = 1;
    double transposition = 1;
};
struct Preview
{
    int pad;
    float velocity;
    bool down;
    int note = -1;
};
} // namespace
String padID(int pad, const String &field)
{
    return "pad" + String(pad + 1) + field.substring(0, 1).toUpperCase() + field.substring(1);
}
struct Processor::Impl
{
    std::map<double, std::weak_ptr<const ResamplingKernel>> sourceKernels;
    std::array<std::atomic<const Kit *>, maxVoices> kernelKitHold{};
    const detail::SincBank &filters = detail::SincBank::instance();
    std::recursive_mutex model;
    std::shared_ptr<const Kit> current;
    detail::Ids ids;
    MemoryBlock cachedState;
    std::array<float, detail::parameterCount> cachedParams{};
    uint64_t cachedRevision = std::numeric_limits<uint64_t>::max();
    std::atomic<const Kit *> published{nullptr}, reading{nullptr};
    std::atomic<bool> acquiring{false};
    std::vector<std::shared_ptr<const Kit>> oldKits;
    std::map<const Sample *, std::shared_ptr<const Sample>> oldSamples;
    std::array<std::atomic<const Sample *>, maxVoices> voiceHold{};
    std::atomic<uint64_t> revision{0};
    std::atomic<int> program{0}, uiPad{0}, uiLayer{0}, voicesActive{0}, previewsActive{0};
    std::atomic<double> tailSeconds{5.};
    std::array<Voice, maxVoices> voices;
    std::array<Tail, maxVoices> tails{};
    std::array<std::array<std::atomic<float> *, detail::fields>, padCount> raw;
    std::atomic<float> *rawMaster = nullptr;
    std::atomic<float> *modeParam = nullptr;
    std::atomic<float> *sourceParam = nullptr;
    std::atomic<float> *rootParam = nullptr;
    std::atomic<float> *legatoParam = nullptr, *glideParam = nullptr;
    int keyMode = 0, sourcePad = 0, rootNote = 60;
    bool chromaticLegato = false;
    int glideFrames = 0;
    std::array<Values, padCount> controls{};
    std::array<std::array<unsigned, maxLayers>, padCount> rr{};
    std::array<float, 16> bends{};
    std::array<bool, 16> pedal{};
    // The on-screen keyboard has its own held notes on the MIDI channel 1 pitch grid.
    std::array<LegatoChannel, 17> legatoChannels{};
    std::array<Preview, 128> previewQueue{};
    std::atomic<unsigned> write{0}, read{0}, emergencyOff{0};
    std::array<std::atomic<float>, padCount> peaks{};
    std::array<std::atomic<double>, padCount> positions{};
    std::array<std::atomic<int>, padCount> layers{};
    std::array<std::atomic<float>, 2> masterPeaks{};
    std::array<float, padCount> blockPeaks{};
    std::array<uint64_t, padCount> latest{};
    std::array<double, padCount> blockPosition{};
    std::array<int, padCount> blockLayer{};
    std::array<OutputPointers, 4> buses;
    uint64_t serial = 0, lastEpoch = 0;
    double rate = 48000., slew = .004;
    float master = 1, masterTarget = 1;
    bool masterFresh = true;
    explicit Impl(Processor &p)
    {
        rawMaster = p.state.getRawParameterValue("masterGain");
        modeParam = p.state.getRawParameterValue("keyboardMode");
        sourceParam = p.state.getRawParameterValue("sourcePad");
        rootParam = p.state.getRawParameterValue("rootNote");
        legatoParam = p.state.getRawParameterValue("chromaticLegato");
        glideParam = p.state.getRawParameterValue("chromaticGlideMs");
        for (int i = 0; i < padCount; ++i)
        {
            for (int k = 0; k < detail::fields; ++k)
                raw[size_t(i)][size_t(k)] = p.state.getRawParameterValue(padID(i, specs[k].id));
            peaks[size_t(i)] = 0;
            positions[size_t(i)] = -1;
            layers[size_t(i)] = -1;
        }
        for (auto &a : kernelKitHold)
            a.store(nullptr);
        for (auto &a : voiceHold)
            a.store(nullptr);
        for (auto &x : masterPeaks)
            x.store(0);
        bends.fill(1);
    }
    void collect()
    {
        if (acquiring.load())
            return;
        const auto *guard = reading.load();
        std::set<const Kit *> heldKernels;
        for (auto &h : kernelKitHold)
            if (auto *kit = h.load())
                heldKernels.insert(kit);
        std::set<const Sample *> busy;
        for (auto &h : voiceHold)
            if (auto *p = h.load())
                busy.insert(p);
        for (auto it = oldSamples.begin(); it != oldSamples.end();)
            if (!busy.count(it->first))
                it = oldSamples.erase(it);
            else
                ++it;
        for (auto it = oldKits.begin(); it != oldKits.end();)
        {
            if (it->get() == guard || heldKernels.count(it->get()))
            {
                ++it;
                continue;
            }
            for (const auto &pad : (*it)->pads)
                for (const auto &l : pad.layers)
                    if (busy.count(l.sample.get()))
                        oldSamples.emplace(l.sample.get(), l.sample);
            it = oldKits.erase(it);
        }
    }
    void prepareKernels(Kit &k)
    {
        for (auto &pad : k.pads)
            for (auto &layer : pad.layers)
            {
                layer.preparedRateKernel.reset();
                if (!layer.clock)
                    continue;
                if (layer.startFrame != layer.clock->originalStart ||
                    detail::endOf(layer) != layer.clock->originalEnd)
                {
                    layer.clock.reset();
                    continue;
                } // A new trim is a new, independently auditionable sample region.
                const auto sr = layer.sample->sampleRate;
                if (sr == rate)
                    continue;
                auto &cached = sourceKernels[sr];
                auto kernel = cached.lock();
                if (!kernel)
                {
                    kernel = std::make_shared<ResamplingKernel>(sr, rate);
                    cached = kernel;
                }
                layer.preparedRateKernel = std::move(kernel);
            }
    }
    void prepareRate(double next)
    {
        std::lock_guard<std::recursive_mutex> guard(model);
        reset();
        if (rate != next && current)
        {
            rate = next;
            sourceKernels.clear();
            auto k = *current;
            prepareKernels(k);
            oldKits.push_back(current);
            current = std::make_shared<const Kit>(std::move(k));
            published.store(current.get());
            collect();
        }
        rate = next;
        slew = 1. - std::exp(-1. / (.004 * rate));
    }
    Result install(Kit k)
    {
        detail::Ids next;
        if (auto valid = detail::checkKit(k, next, ids); valid.failed())
            return valid;
        double maxTail = 0;
        for (const auto &pad : k.pads)
            for (const auto &l : pad.layers)
            {
                maxTail = std::max(maxTail, 4.5 * (detail::endOf(l) - l.startFrame) / l.sample->sampleRate);
                if (l.loop)
                    maxTail = std::max(maxTail, 5.); // A decoded loop can sustain through the full Gate release.
            }
        prepareKernels(k);
        auto version = std::make_shared<const Kit>(std::move(k));
        if (current)
            oldKits.push_back(current);
        current = std::move(version);
        ids = std::move(next);
        published.store(current.get());
        tailSeconds.store(maxTail);
        ++revision;
        collect();
        return Result::ok();
    }
    const Kit *acquire() noexcept
    {
        // Publication is serialized; a collector defers retirement during this bounded hazard-pointer
        // handoff. The callback neither spins on the writer nor takes ownership of heap storage.
        acquiring.store(true);
        const Kit *p = published.load();
        reading.store(p);
        acquiring.store(false);
        return p;
    }
    void refresh() noexcept
    {
        for (int i = 0; i < padCount; ++i)
        {
            auto &ctl = controls[size_t(i)];
            auto &a = ctl.p;
            auto g = a[gain], p = a[pan], t = a[tune];
            for (int k = 0; k < detail::fields; ++k)
            {
                float value = raw[size_t(i)][size_t(k)]->load(std::memory_order_relaxed);
                // A normalized host round trip can return -0.000001 dB/st instead of exact zero.
                // Restore the physical neutral detent before choosing the identity resampling path.
                if (std::abs(value) < specs[k].step * .49f)
                    value = 0;
                if (std::abs(value - specs[k].max) < specs[k].step * .49f)
                    value = specs[k].max;
                a[size_t(k)] = value;
            }
            if (masterFresh || g != a[gain] || p != a[pan])
            {
                float amp = Decibels::decibelsToGain(a[gain]);
                float balance = a[pan] * .01f;
                ctl.left = amp * std::min(1.f, 1.f - balance);
                ctl.right = amp * std::min(1.f, 1.f + balance);
            }
            if (masterFresh || t != a[tune])
                ctl.transposition = std::exp2(double(a[tune]) / 12.);
        }
        const auto keyboard = int(modeParam->load());
        const auto pad = int(sourceParam->load());
        const auto root = int(rootParam->load());
        const bool legato = keyboard != 0 && legatoParam->load(std::memory_order_relaxed) >= .5f;
        if (chromaticLegato && (!legato || pad != sourcePad || root != rootNote))
            clearLegato();
        keyMode = keyboard;
        sourcePad = pad;
        rootNote = root;
        chromaticLegato = legato;
        const auto milliseconds = glideParam->load(std::memory_order_relaxed);
        glideFrames = legato && std::isfinite(milliseconds)
            ? roundToInt(rate * .001 * jlimit(0.f, 600.f, milliseconds)) : 0;
        const auto rawGain = rawMaster->load(std::memory_order_relaxed);
        masterTarget = std::abs(rawGain) < .0049f ? 1.f : Decibels::decibelsToGain(rawGain);
        if (masterFresh)
        {
            master = masterTarget;
            masterFresh = false;
        }
    }
    void queuePreview(Preview ev) noexcept
    {
        const auto w = write.load(std::memory_order_relaxed);
        if (w - read.load(std::memory_order_acquire) >= previewQueue.size())
        {
            if (!ev.down)
                emergencyOff.store(~0u);
            return;
        }
        previewQueue[w % previewQueue.size()] = ev;
        write.store(w + 1, std::memory_order_release);
    }
    void clear(int i)
    {
        voices[size_t(i)].sample = nullptr;
        voiceHold[size_t(i)].store(nullptr);
        kernelKitHold[size_t(i)].store(nullptr);
    }
    void reset() noexcept
    {
        for (int i = 0; i < maxVoices; ++i)
        {
            clear(i);
            tails[size_t(i)] = {};
        }
        for (auto &p : rr)
            p.fill(0);
        for (int i = 0; i < padCount; ++i)
        {
            peaks[size_t(i)] = 0;
            layers[size_t(i)] = -1;
            positions[size_t(i)] = -1;
        }
        for (auto &p : masterPeaks)
            p = 0;
        voicesActive = 0;
        previewsActive = 0;
        bends.fill(1);
        pedal.fill(false);
        legatoChannels = {};
        chromaticLegato = false;
        read.store(write.load());
        serial = 0;
        masterFresh = true;
    }
    void fade(Voice &v, int frames) noexcept
    {
        frames = std::max(1, frames);
        if (v.releaseLeft > 0 && v.releaseLeft <= frames)
            return;
        if (v.releaseLeft == 0)
            v.finishLoopCrossfade = v.crossingLoop;
        v.releaseLeft = frames;
        v.releaseStep = v.env / float(frames);
    }
    void noteOff(int key, int ch, bool ui) noexcept
    {
        Voice *first = nullptr;
        for (auto &v : voices)
            if (v.sample && v.note == key && v.channel == ch && v.preview == ui && v.keyDown &&
                (!first || v.serial < first->serial))
                first = &v;
        if (first)
        {
            first->keyDown = false;
            if (first->gated && (!pedal[size_t(ch - 1)] || ui))
                fade(*first, int(rate * .001 * controls[size_t(first->pad)].p[release]));
        }
    }
    int trigger(const Kit &kit, int p, int ch, int vel, bool ui, int key, double semitones = 0.) noexcept
    {
        if (p < 0 || p >= padCount || vel < 1)
            return -1;
        const auto &layers = kit.pads[size_t(p)].layers;
        std::array<int, maxLayers> options{};
        int found = 0, first = 0, best = 999, smallest = 999;
        for (int i = 0; i < int(layers.size()); ++i)
        {
            const auto &l = layers[size_t(i)];
            if (vel < l.velocityLow || vel > l.velocityHigh)
                continue;
            const int distance = std::abs(2 * vel - l.velocityLow - l.velocityHigh),
                      width = l.velocityHigh - l.velocityLow;
            if (distance < best || (distance == best && width < smallest))
            {
                best = distance;
                smallest = width;
                first = i;
                found = 0;
                options[size_t(found++)] = i;
            }
            else if (l.velocityLow == layers[size_t(first)].velocityLow &&
                     l.velocityHigh == layers[size_t(first)].velocityHigh)
                options[size_t(found++)] = i;
        }
        if (!found)
            return -1;
        const int layer = options[rr[size_t(p)][size_t(first)]++ % unsigned(found)];
        const auto &l = layers[size_t(layer)];
        const auto &a = controls[size_t(p)];
        const int group = int(a.p[choke]);
        int slot = -1, oldest = 0;
        for (int i = 0; i < maxVoices; ++i)
        {
            auto &v = voices[size_t(i)];
            if (!v.sample)
            {
                if (slot < 0)
                    slot = i;
                continue;
            }
            if (group && v.choke == group)
                fade(v, int(rate * .0025));
            if (v.serial < voices[size_t(oldest)].serial)
                oldest = i;
        }
        if (slot < 0)
        {
            slot = oldest;
            const auto &old = voices[size_t(slot)];
            tails[size_t(slot)] = {old.lastL, old.lastR, 32, int(controls[size_t(old.pad)].p[output])};
        }
        auto &v = voices[size_t(slot)];
        v = Voice{};
        v.sample = l.sample.get();
        kernelKitHold[size_t(slot)].store(nullptr);
        voiceHold[size_t(slot)].store(v.sample);
        v.pad = p;
        v.note = key;
        v.keyRatio = std::exp2(semitones / 12.);
        v.layer = layer;
        v.start = l.startFrame;
        v.end = detail::endOf(l);
        v.channel = ch;
        v.serial = ++serial;
        v.preview = ui;
        v.choke = group;
        v.gated = a.p[gate] >= .5f;
        if (v.gated)
            v.loop = l.loop;
        v.backwards = a.p[reverse] >= .5f;
        v.pos = v.backwards ? v.end - 1 : v.start;
        v.v = 1.f + (float(vel) / 127.f - 1.f) * a.p[velocity] * .01f;
        v.gl = a.left;
        v.gr = a.right;
        v.step = v.sample->sampleRate / rate * a.transposition * v.keyRatio * double(bends[size_t(ch - 1)]);
        if (l.clock && !v.backwards && semitones == 0. && a.p[tune] == 0.f && bends[size_t(ch - 1)] == 1.f)
        {
            const auto &c = *l.clock;
            const auto begin = std::llround(c.noteStartSeconds * rate);
            v.sourceCursor = begin - std::llround(c.sourceStartSeconds * rate);
            v.bufferOrigin = c.bufferFirstFrame;
            v.alignedRemaining = std::llround(c.noteEndSeconds * rate) - begin;
            v.fileKernel = l.preparedRateKernel.get();
            v.aligned = true;
            if (v.fileKernel)
                kernelKitHold[size_t(slot)].store(&kit);
        }
        v.attackLeft = int(std::round(a.p[attack] * rate * .001));
        v.env = v.attackLeft ? 0.f : 1.f;
        v.attackStep = v.attackLeft ? 1.f / v.attackLeft : 0.f;
        v.decayLeft = int(std::max(1., std::round(a.p[decay] * rate * .001)));
        v.sustainLevel = a.p[sustain] * .01f;
        v.decayStep = (1.f - v.sustainLevel) / v.decayLeft;
        return slot;
    }
    Voice *legatoVoice(const LegatoChannel &part) noexcept
    {
        if (part.voice < 0)
            return nullptr;
        auto &v = voices[size_t(part.voice)];
        return v.sample && v.serial == part.voiceSerial && v.legato ? &v : nullptr;
    }
    void clearLegato() noexcept
    {
        const int fadeFrames = int(rate * .0025);
        for (auto &part : legatoChannels)
            if (auto *v = legatoVoice(part))
            {
                v->keyDown = false;
                fade(*v, fadeFrames);
            }
        legatoChannels = {};
    }
    LegatoChannel &legatoChannel(int ch, bool ui) noexcept
    {
        return legatoChannels[ui ? 16u : size_t(ch - 1)];
    }
    void followNote(Voice &v, int note) noexcept
    {
        v.keyDown = true;
        if (v.note == note)
            return;
        v.note = note;
        v.aligned = false;
        const auto target = std::exp2((note - rootNote) / 12.);
        v.glideTarget = target;
        v.glideLeft = target == v.keyRatio ? 0 : glideFrames;
        if (v.glideLeft > 0)
            v.glideFactor = std::exp(std::log(target / v.keyRatio) / v.glideLeft);
        else
        {
            v.step *= target / v.keyRatio;
            v.keyRatio = target;
        }
    }
    void startLegato(const Kit &kit, LegatoChannel &part, int ch, int vel, bool ui, int note) noexcept
    {
        part.voice = trigger(kit, sourcePad, ch, vel, ui, note, note - rootNote);
        if (part.voice >= 0)
        {
            auto &v = voices[size_t(part.voice)];
            v.legato = true;
            part.voiceSerial = v.serial;
        }
    }
    void legatoOn(const Kit &kit, int ch, int note, int vel, bool ui) noexcept
    {
        auto &part = legatoChannel(ch, ui);
        auto &key = part.held[size_t(note)];
        if (key.count < std::numeric_limits<int>::max())
            ++key.count;
        key.velocity = vel;
        key.order = ++part.order;
        auto *v = legatoVoice(part);
        const bool connected = part.current >= 0 && v && v->releaseLeft == 0;
        part.current = note;
        if (connected)
            followNote(*v, note);
        else
        {
            if (v)
                fade(*v, int(rate * .0025));
            startLegato(kit, part, ch, vel, ui, note);
        }
    }
    void legatoOff(const Kit &kit, int ch, int note, bool ui) noexcept
    {
        auto &part = legatoChannel(ch, ui);
        auto &key = part.held[size_t(note)];
        if (key.count == 0)
        {
            noteOff(note, ch, ui);
            return;
        }
        if (--key.count > 0 || part.current != note)
            return;
        part.current = -1;
        uint64_t newest = 0;
        for (int n = 0; n < int(part.held.size()); ++n)
        {
            const auto &held = part.held[size_t(n)];
            if (held.count > 0 && held.order > newest)
            {
                newest = held.order;
                part.current = n;
            }
        }
        auto *v = legatoVoice(part);
        if (part.current >= 0)
        {
            if (v && v->releaseLeft == 0)
                followNote(*v, part.current);
            else
                startLegato(kit, part, ch, part.held[size_t(part.current)].velocity, ui, part.current);
        }
        else if (v)
        {
            v->keyDown = false;
            if (v->gated && (ui || !pedal[size_t(ch - 1)]))
                fade(*v, int(rate * .001 * controls[size_t(v->pad)].p[release]));
        }
    }
    void event(const Kit &k, const MidiMessage &m) noexcept
    {
        const int ch = m.getChannel();
        if (ch < 1 || ch > 16)
            return;
        if (m.isNoteOn())
        {
            const int n = m.getNoteNumber();
            if (chromaticLegato)
                legatoOn(k, ch, n, int(m.getVelocity()), false);
            else
                trigger(k, keyMode ? sourcePad : n - firstNote, ch, int(m.getVelocity()), false, n,
                        keyMode ? n - rootNote : 0);
        }
        else if (m.isNoteOff())
        {
            if (chromaticLegato)
                legatoOff(k, ch, m.getNoteNumber(), false);
            else
                noteOff(m.getNoteNumber(), ch, false);
        }
        else if (m.isPitchWheel())
            bends[size_t(ch - 1)] = float(std::exp2((m.getPitchWheelValue() - 8192) / 8192. * (2. / 12.)));
        else if (m.isController())
        {
            const int cc = m.getControllerNumber();
            const bool held = m.getControllerValue() >= 64;
            if (cc == 64)
            {
                pedal[size_t(ch - 1)] = held;
                if (!held)
                    for (auto &v : voices)
                        if (v.sample && v.channel == ch && v.gated && !v.keyDown)
                            fade(v, int(rate * .001 * controls[size_t(v.pad)].p[release]));
            }
            else if (cc == 120 || cc == 123)
            {
                pedal[size_t(ch - 1)] = false;
                if (chromaticLegato)
                    legatoChannel(ch, false) = {};
                for (auto &v : voices)
                    if (v.sample && v.channel == ch)
                    {
                        v.keyDown = false;
                        fade(v, int(rate * .0025));
                    }
            }
            else if (cc == 121)
            {
                pedal[size_t(ch - 1)] = false;
                bends[size_t(ch - 1)] = 1;
                for (auto &v : voices)
                    if (v.sample && v.channel == ch && v.gated && !v.keyDown)
                        fade(v, int(rate * .001 * controls[size_t(v.pad)].p[release]));
            }
        }
    }
    static void sum(OutputPointers bus, int i, float l, float r) noexcept
    {
        if (bus.right)
        {
            bus.left[i] += l;
            bus.right[i] += r;
        }
        else if (bus.left)
            bus.left[i] += .5f * (l + r);
    }
    void span(int start, int count) noexcept
    {
        if (count <= 0)
            return;
        for (int i = 0; i < maxVoices; ++i)
        {
            auto &tail = tails[size_t(i)];
            if (tail.left > 0)
            {
                for (int j = 0; j < std::min(count, tail.left); ++j)
                {
                    float g = float(tail.left - j) / 32.f;
                    sum(buses[size_t(tail.bus)], start + j, tail.l * g, tail.r * g);
                }
                tail.left = std::max(0, tail.left - count);
            }
            auto &v = voices[size_t(i)];
            if (!v.sample)
                continue;
            const auto *srcL = v.sample->pcm.getReadPointer(0);
            const auto *srcR = v.sample->pcm.getNumChannels() == 2 ? v.sample->pcm.getReadPointer(1) : srcL;
            const auto &ctl = controls[size_t(v.pad)];
            const auto bus = buses[size_t(int(ctl.p[output]))];
            const auto keyTarget = v.glideLeft > 0 ? v.glideTarget : v.keyRatio;
            const double targetStep = v.sample->sampleRate / rate * ctl.transposition * keyTarget *
                                      double(bends[size_t(v.channel - 1)]);
            if (v.aligned && targetStep != v.sample->sampleRate / rate)
                v.aligned = false;
            const auto &coefficients = filters.table(filters.index(std::max(targetStep, v.step)));
            float peak = 0;
            double position = v.pos;
            for (int j = 0; j < count; ++j)
            {
                bool looping = v.loop && (v.releaseLeft == 0 || v.finishLoopCrossfade);
                double loopPeriod = 0.;
                if (looping)
                {
                    const auto& loop = *v.loop;
                    loopPeriod = loop.endFrame - loop.startFrame - loop.crossfadeFrames;
                    const auto past = v.backwards ? loop.startFrame - v.pos : v.pos - loop.endFrame;
                    if (v.backwards ? past > 0. : past >= 0.)
                    {
                        const auto remainder = std::fmod(past, loopPeriod);
                        v.pos = v.backwards ? loop.startFrame + loopPeriod - remainder
                                            : loop.endFrame - loopPeriod + remainder;
                        // If release began inside the overlap, finish the join
                        // once. Continue into the sample tail on this pass.
                        v.finishLoopCrossfade = false;
                        looping = v.releaseLeft == 0;
                    }
                }
                if (v.aligned ? v.alignedRemaining <= 0 : (v.pos < v.start || v.pos >= v.end))
                {
                    clear(i);
                    break;
                }
                if (v.aligned)
                {
                    v.pos = double(v.sourceCursor++) * targetStep - double(v.bufferOrigin);
                    --v.alignedRemaining;
                    if (v.pos >= v.sample->pcm.getNumSamples())
                    {
                        clear(i);
                        break;
                    }
                }
                position = v.pos;
                float l, r;
                const int integer = int(v.pos);
                const auto &voiceCoefficients = v.legato ? filters.table(filters.index(v.step)) : coefficients;
                if (v.aligned && v.fileKernel)
                {
                    const int floor = int(std::floor(v.pos));
                    const int tap = floor - (v.fileKernel->length() / 2 - 1),
                              available = v.sample->pcm.getNumSamples();
                    l = v.fileKernel->read(srcL, available, tap, v.pos - floor);
                    r = srcR == srcL ? l : v.fileKernel->read(srcR, available, tap, v.pos - floor);
                }
                else if (v.step == 1. && v.pos == integer &&
                         isPositiveAndBelow(integer, v.sample->pcm.getNumSamples()))
                {
                    l = srcL[integer];
                    r = srcR[integer];
                }
                else
                {
                    l = detail::SincBank::read(voiceCoefficients, srcL, v.start, v.end, v.pos);
                    r = srcR == srcL ? l : detail::SincBank::read(voiceCoefficients, srcR, v.start, v.end, v.pos);
                }
                v.crossingLoop = false;
                if (looping)
                {
                    const auto& loop = *v.loop;
                    const auto distance = v.backwards ? v.pos - loop.startFrame : loop.endFrame - v.pos;
                    if (distance < loop.crossfadeFrames)
                    {
                        const auto x = float(1. - distance / loop.crossfadeFrames);
                        const auto blend = x * x * (3.f - 2.f * x);
                        const auto other = v.pos + (v.backwards ? loopPeriod : -loopPeriod);
                        const auto read = [&](const float* source) {
                            const auto frame = int(other);
                            if (v.step == 1. && other == frame && isPositiveAndBelow(frame, v.end))
                                return source[frame];
                            return detail::SincBank::read(voiceCoefficients, source, v.start, v.end, other);
                        };
                        const auto nextL = read(srcL), nextR = srcR == srcL ? nextL : read(srcR);
                        l += blend * (nextL - l);
                        r += blend * (nextR - r);
                        v.crossingLoop = true;
                    }
                }
                const float env = v.v * v.env;
                v.lastL = l * v.gl * env;
                v.lastR = r * v.gr * env;
                sum(bus, start + j, v.lastL, v.lastR);
                peak = std::max(peak, std::max(std::abs(v.lastL), std::abs(v.lastR)));
                v.pos += v.backwards ? -v.step : v.step;
                if (v.releaseLeft)
                {
                    v.env = std::max(0.f, v.env - v.releaseStep);
                    if (--v.releaseLeft == 0)
                    {
                        clear(i);
                        break;
                    }
                }
                else if (v.attackLeft)
                {
                    v.env += v.attackStep;
                    if (--v.attackLeft == 0)
                        v.env = 1.f;
                }
                else if (v.decayLeft)
                {
                    v.env -= v.decayStep;
                    if (--v.decayLeft == 0)
                        v.env = v.sustainLevel;
                }
                if (v.gl != ctl.left)
                    v.gl += float(slew) * (ctl.left - v.gl);
                if (v.gr != ctl.right)
                    v.gr += float(slew) * (ctl.right - v.gr);
                if (v.glideLeft > 0)
                {
                    const auto prior = v.keyRatio;
                    v.keyRatio = --v.glideLeft == 0 ? v.glideTarget : v.keyRatio * v.glideFactor;
                    v.step *= v.keyRatio / prior;
                    const auto currentTarget = targetStep * (v.keyRatio / v.glideTarget);
                    if (v.step != currentTarget)
                        v.step += slew * (currentTarget - v.step);
                }
                else if (v.step != targetStep)
                    v.step += slew * (targetStep - v.step);
            }
            blockPeaks[size_t(v.pad)] = std::max(blockPeaks[size_t(v.pad)], peak);
            if (v.serial >= latest[size_t(v.pad)])
            {
                latest[size_t(v.pad)] = v.serial;
                blockPosition[size_t(v.pad)] = position;
                blockLayer[size_t(v.pad)] = v.layer;
            }
        }
    }
};
Processor::Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Main", AudioChannelSet::stereo(), true)
                         .withOutput("Aux 1", AudioChannelSet::stereo(), false)
                         .withOutput("Aux 2", AudioChannelSet::stereo(), false)
                         .withOutput("Aux 3", AudioChannelSet::stereo(), false)),
      state(*this, nullptr, "Meridian", layout()), impl(std::make_unique<Impl>(*this))
{
    setCurrentProgram(0);
}
Processor::~Processor() = default;
AudioProcessorEditor *Processor::createEditor() { return makeEditor(*this).release(); }
int Processor::getNumPrograms() { return int(factoryKits().size()); }
int Processor::getCurrentProgram() { return impl->program.load(); }
const String Processor::getProgramName(int i)
{
    const auto &kits = factoryKits();
    return isPositiveAndBelow(i, int(kits.size())) ? kits[size_t(i)].kit.name : String{};
}
void Processor::setPadSettings(int pad, const PadSettings &s)
{
    if (!isPositiveAndBelow(pad, padCount))
        return;
    const std::array<float, detail::fields> physical{
        s.gain,         s.pan,          s.tune,     s.attack,           s.decay,
        s.sustain,      s.release,      s.velocity, s.gate ? 1.f : 0.f, s.reverse ? 1.f : 0.f,
        float(s.choke), float(s.output)};
    for (int i = 0; i < detail::fields; ++i)
    {
        auto *p = state.getParameter(padID(pad, specs[i].id));
        p->setValueNotifyingHost(p->convertTo0to1(physical[size_t(i)]));
    }
}
void Processor::setCurrentProgram(int index)
{
    const auto &kits = factoryKits();
    if (!isPositiveAndBelow(index, int(kits.size())))
        return;
    const auto &chosen = kits[size_t(index)];
    std::lock_guard<std::recursive_mutex> guard(impl->model);
    if (impl->install(chosen.kit).failed())
        return;
    for (int i = 0; i < padCount; ++i)
        setPadSettings(i, chosen.settings[size_t(i)]);
    auto *master = state.getParameter("masterGain");
    master->setValueNotifyingHost(master->convertTo0to1(chosen.masterGain));
    for (auto id : {"keyboardMode", "sourcePad", "rootNote", "chromaticLegato", "chromaticGlideMs"})
    {
        auto *v = state.getParameter(id);
        v->setValueNotifyingHost(v->getDefaultValue());
    }
    impl->program = index;
    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
}
double Processor::getTailLengthSeconds() const { return impl->tailSeconds.load(); }
bool Processor::isBusesLayoutSupported(const BusesLayout &b) const
{
    if (!b.inputBuses.isEmpty() || b.outputBuses.size() != 4 || b.getMainOutputChannelSet().isDisabled())
        return false;
    for (auto chans : b.outputBuses)
        if (!chans.isDisabled() && chans != AudioChannelSet::mono() && chans != AudioChannelSet::stereo())
            return false;
    return true;
}
void Processor::prepareToPlay(double sampleRate, int)
{
    impl->prepareRate(std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.);
}
void Processor::releaseResources() { impl->reset(); }
void Processor::reset() { impl->reset(); }
std::shared_ptr<const Kit> Processor::snapshot() const
{
    std::lock_guard<std::recursive_mutex> lock(impl->model);
    return impl->current;
}
uint64_t Processor::revision() const noexcept { return impl->revision.load(); }
Result Processor::setKit(Kit k)
{
    Result r = Result::ok();
    {
        std::lock_guard<std::recursive_mutex> lock(impl->model);
        r = impl->install(std::move(k));
    }
    if (r.wasOk())
        updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true));
    return r;
}
Result Processor::replaceLayers(int pad, std::vector<Layer> layers, uint64_t wanted)
{
    std::lock_guard<std::recursive_mutex> lock(impl->model);
    if (!isPositiveAndBelow(pad, padCount) || !impl->current || wanted != revision())
        return Result::fail("The selected kit changed during import.");
    auto next = *impl->current;
    next.pads[size_t(pad)].layers = std::move(layers);
    return setKit(std::move(next));
}
Result Processor::replaceLayer(int pad, int layer, Layer source)
{
    std::lock_guard<std::recursive_mutex> lock(impl->model);
    if (!isPositiveAndBelow(pad, padCount) || !impl->current)
        return Result::fail("Choose a pad.");
    auto next = *impl->current;
    auto &layers = next.pads[size_t(pad)].layers;
    if (layer == -1)
        layers.push_back(std::move(source));
    else if (isPositiveAndBelow(layer, int(layers.size())))
        layers[size_t(layer)] = std::move(source);
    else
        return Result::fail("The selected layer is unavailable.");
    return setKit(std::move(next));
}
Result Processor::removeLayer(int p, int l)
{
    std::lock_guard<std::recursive_mutex> lock(impl->model);
    if (!isPositiveAndBelow(p, padCount) || !impl->current ||
        !isPositiveAndBelow(l, int(impl->current->pads[size_t(p)].layers.size())))
        return Result::fail("The selected layer is unavailable.");
    auto next = *impl->current;
    auto &layers = next.pads[size_t(p)].layers;
    layers.erase(layers.begin() + l);
    return setKit(std::move(next));
}
Result Processor::namePad(int i, String name)
{
    std::lock_guard<std::recursive_mutex> lock(impl->model);
    if (!isPositiveAndBelow(i, padCount) || !impl->current || name.trim().isEmpty())
        return Result::fail("Enter a pad name.");
    auto next = *impl->current;
    next.pads[size_t(i)].name = name.trim();
    return setKit(std::move(next));
}
Result Processor::readSample(const File &file, std::shared_ptr<const Sample> &out)
{
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> r(formats.createReaderFor(file));
    if (!r || r->lengthInSamples <= 0 || r->lengthInSamples > std::numeric_limits<int>::max() ||
        !detail::sizeOK(int(r->numChannels), int(r->lengthInSamples), r->sampleRate))
        return Result::fail(
            "Choose a readable mono or stereo recording within 48 MiB of decoded sample audio.");
    auto sample = std::make_shared<Sample>();
    sample->name = file.getFileNameWithoutExtension().substring(0, 128);
    sample->sampleRate = r->sampleRate;
    sample->pcm.setSize(int(r->numChannels), int(r->lengthInSamples));
    if (!r->read(&sample->pcm, 0, sample->pcm.getNumSamples(), 0, true, true))
        return Result::fail("Could not decode the complete sample.");
    for (int c = 0; c < sample->pcm.getNumChannels(); ++c)
        if (!detail::finitePCM(sample->pcm.getReadPointer(c), sample->pcm.getNumSamples()))
            return Result::fail("The recording contains non-finite samples.");
    out = std::move(sample);
    return Result::ok();
}
Result validateState(const void *data, size_t size) { return detail::decode(data, size, nullptr); }
void Processor::getStateInformation(MemoryBlock &out)
{
    auto &d = *impl;
    std::lock_guard<std::recursive_mutex> lock(d.model);
    if (!d.current)
    {
        out.reset();
        return;
    }
    std::array<float, detail::parameterCount> params{};
    for (int i = 0; i < detail::parameterCount; ++i)
        params[size_t(i)] = getParameters()[i]->getValue();
    const auto revision = d.revision.load();
    if (d.cachedRevision != revision || d.cachedParams != params)
    {
        detail::encode(*d.current, d.ids, params, d.program.load(), d.cachedState);
        d.cachedParams = params;
        d.cachedRevision = revision;
    }
    out = d.cachedState;
    d.collect();
}
void Processor::setStateInformation(const void *bytes, int length)
{
    if (length <= 0)
        return;
    detail::Saved candidate;
    if (detail::decode(bytes, size_t(length), &candidate).failed())
        return;
    auto &d = *impl;
    std::lock_guard<std::recursive_mutex> lock(d.model);
    if (d.install(std::move(candidate.kit)).failed())
        return;
    for (int i = 0; i < detail::parameterCount; ++i)
        getParameters()[i]->setValueNotifyingHost(candidate.controls[size_t(i)]);
    d.program = candidate.program;
    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
}
void Processor::audition(int pad, bool down, float vel) noexcept
{
    if (!isPositiveAndBelow(pad, padCount) || !std::isfinite(vel))
        return;
    impl->queuePreview({pad, jlimit(1.f / 127.f, 1.f, vel), down, -1});
}
void Processor::auditionNote(int note, bool down, float vel) noexcept
{
    if (!isPositiveAndBelow(note, 128) || !std::isfinite(vel))
        return;
    impl->queuePreview({0, jlimit(1.f / 127.f, 1.f, vel), down, note});
}
bool Processor::wantsAudition() const noexcept
{
    return impl->write.load() != impl->read.load() || impl->previewsActive.load() > 0;
}
int Processor::activeVoices() const noexcept { return impl->voicesActive.load(); }
void Processor::setUiSelection(int p, int l) noexcept
{
    impl->uiPad = jlimit(0, 15, p);
    impl->uiLayer = jlimit(-1, 7, l);
}
int Processor::uiPad() const noexcept { return impl->uiPad.load(); }
int Processor::uiLayer() const noexcept { return impl->uiLayer.load(); }
PadMeter Processor::meter(int p) const noexcept
{
    if (!isPositiveAndBelow(p, 16))
        return {};
    return {impl->peaks[size_t(p)].load(), impl->layers[size_t(p)].load(), impl->positions[size_t(p)].load()};
}
float Processor::outputPeak(int i) const noexcept { return impl->masterPeaks[size_t(jlimit(0, 1, i))].load(); }
void Processor::processBlock(AudioBuffer<float> &audio, MidiBuffer &midi)
{
    ScopedNoDenormals noDenormals;
    audio.clear();
    const int frames = audio.getNumSamples();
    auto &d = *impl;
    auto *k = d.acquire();
    if (!k)
    {
        d.reading.store(nullptr);
        midi.clear();
        return;
    }
    const auto epoch = d.revision.load();
    if (epoch != d.lastEpoch)
    {
        for (auto &p : d.rr)
            p.fill(0);
        if (d.chromaticLegato)
            d.clearLegato();
        d.lastEpoch = epoch;
    }
    d.refresh();
    d.blockPeaks.fill(0);
    d.latest.fill(0);
    d.blockLayer.fill(-1);
    d.blockPosition.fill(-1.);
    int offset = 0;
    for (int bus = 0; bus < 4; ++bus)
    {
        const int n = getChannelCountOfBus(false, bus);
        auto &dest = d.buses[size_t(bus)];
        if (!n || offset + n > audio.getNumChannels())
            dest = bus ? d.buses[0] : OutputPointers{};
        else
            dest = {audio.getWritePointer(offset), n >= 2 ? audio.getWritePointer(offset + 1) : nullptr};
        offset += n;
    }
    auto r = d.read.load(std::memory_order_relaxed);
    const auto w = d.write.load(std::memory_order_acquire);
    while (r != w)
    {
        const auto event = d.previewQueue[r++ % d.previewQueue.size()];
        const int key = event.note < 0 ? event.pad + firstNote : event.note;
        const int pad = event.note < 0 ? event.pad : (d.keyMode ? d.sourcePad : key - firstNote);
        if (d.chromaticLegato && event.note >= 0)
        {
            if (event.down)
                d.legatoOn(*k, 1, key, roundToInt(event.velocity * 127.f), true);
            else
                d.legatoOff(*k, 1, key, true);
        }
        else if (event.down)
            d.trigger(*k, pad, 1, roundToInt(event.velocity * 127.f), true, key,
                      event.note >= 0 && d.keyMode ? key - d.rootNote : 0);
        else
            d.noteOff(key, 1, true);
    }
    d.read.store(r, std::memory_order_release);
    if (auto mask = d.emergencyOff.exchange(0))
    {
        if (d.chromaticLegato && (mask & (1u << d.sourcePad)))
            d.legatoChannel(1, true) = {};
        for (auto &v : d.voices)
            if (v.sample && v.preview && (mask & (1u << v.pad)))
                d.fade(v, int(d.rate * .003));
    }
    int at = 0;
    for (auto msg : midi)
    {
        const int t = jlimit(0, frames, msg.samplePosition);
        d.span(at, t - at);
        at = t;
        if (msg.numBytes <= 3 && msg.numBytes > 0 && msg.data[0] < 0xf0)
            d.event(*k, msg.getMessage());
    }
    d.span(at, frames - at);
    midi.clear();
    int active = 0, preview = 0;
    for (const auto &voice : d.voices)
        if (voice.sample)
        {
            ++active;
            if (voice.preview)
                ++preview;
        }
    d.voicesActive = active;
    d.previewsActive = preview;
    std::array<float, 2> peaks{};
    for (int i = 0; i < frames; ++i)
    {
        if (d.master != d.masterTarget)
            d.master += float(d.slew) * (d.masterTarget - d.master);
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        {
            auto *samples = audio.getWritePointer(ch);
            samples[i] *= d.master;
            if (ch < 2)
                peaks[size_t(ch)] = std::max(peaks[size_t(ch)], std::abs(samples[i]));
        }
    }
    const float decayPeak = float(std::exp(-frames / (d.rate * .24)));
    for (int i = 0; i < 2; ++i)
        d.masterPeaks[size_t(i)] =
            std::max(peaks[size_t(i)], decayPeak * d.masterPeaks[size_t(i)].load(std::memory_order_relaxed));
    for (int p = 0; p < padCount; ++p)
    {
        d.peaks[size_t(p)] =
            std::max(d.blockPeaks[size_t(p)], decayPeak * d.peaks[size_t(p)].load(std::memory_order_relaxed));
        d.layers[size_t(p)] = d.blockLayer[size_t(p)];
        d.positions[size_t(p)] = d.blockPosition[size_t(p)];
    }
    d.reading.store(nullptr);
}
} // namespace studio::meridian
