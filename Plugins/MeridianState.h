#pragma once
#include "Meridian.h"
#include <juce_cryptography/juce_cryptography.h>
#include <map>
#include <set>

namespace studio::meridian::detail
{
using namespace juce;
inline constexpr int fields = 12, legacyParameterCount = padCount * fields + 4;
inline constexpr int legatoIndex = legacyParameterCount, glideIndex = legatoIndex + 1, parameterCount = glideIndex + 1;
struct Saved
{
    Kit kit;
    std::array<float, parameterCount> controls{};
    int program = 0;
};
struct FactoryRef
{
    int kit, pad, layer;
};
inline const std::map<const Sample *, FactoryRef> &factorySamples()
{
    static const auto map = []
    {
        std::map<const Sample *, FactoryRef> out;
        const auto &all = factoryKits();
        for (int i = 0; i < int(all.size()); ++i)
            for (int p = 0; p < padCount; ++p)
            {
                const auto &layers = all[size_t(i)].kit.pads[size_t(p)].layers;
                for (int l = 0; l < int(layers.size()); ++l)
                    out.emplace(layers[size_t(l)].sample.get(), FactoryRef{i, p, l});
            }
        return out;
    }();
    return map;
}
inline bool labelOK(const String &text)
{
    return text.getNumBytesAsUTF8() <= 512 && !text.containsAnyOf("\r\n");
}
inline int endOf(const Layer &l) { return l.endFrame < 0 ? l.sample->pcm.getNumSamples() : l.endFrame; }
inline bool validLoop(const SustainLoop &loop, int trimStart, int trimEnd) noexcept
{
    return loop.startFrame >= trimStart && loop.endFrame <= trimEnd && loop.endFrame > loop.startFrame &&
           loop.crossfadeFrames > 0 && loop.crossfadeFrames <= (loop.endFrame - loop.startFrame - 1) / 2;
}
inline size_t bytesOf(const Sample &s)
{
    return size_t(s.pcm.getNumChannels()) * size_t(s.pcm.getNumSamples()) * sizeof(float);
}
inline bool sizeOK(int ch, int frames, double rate)
{
    return (ch == 1 || ch == 2) && frames > 0 && uint64_t(ch) * uint64_t(frames) * 4 <= maxPcmBytes &&
           std::isfinite(rate) && rate >= 8000. && rate <= 384000.;
}
inline String identity(const Sample &s)
{
    MemoryOutputStream digest;
    digest.writeInt(s.pcm.getNumChannels());
    digest.writeInt(s.pcm.getNumSamples());
    digest.writeDouble(s.sampleRate);
    for (int ch = 0; ch < s.pcm.getNumChannels(); ++ch)
    {
        auto hash = SHA256(s.pcm.getReadPointer(ch), size_t(s.pcm.getNumSamples()) * 4).getRawData();
        digest.write(hash.getData(), hash.getSize());
    }
    return SHA256(digest.getData(), digest.getDataSize()).toHexString();
}
inline bool finitePCM(const float *a, int count)
{
    for (int i = 0; i < count; ++i)
        if (!std::isfinite(a[i]))
            return false;
    return true;
}
inline bool validClock(const SliceClock &c, int frames, double rate)
{
    return c.bufferFirstFrame >= 0 && c.bufferFirstFrame < INT64_C(100000000000000) &&
           std::isfinite(c.sourceStartSeconds) && std::isfinite(c.noteStartSeconds) &&
           std::isfinite(c.noteEndSeconds) && c.sourceStartSeconds >= 0 &&
           c.noteStartSeconds >= c.sourceStartSeconds - .001 && c.noteEndSeconds > c.noteStartSeconds &&
           c.noteEndSeconds < 1.e9 && c.originalStart >= 0 && c.originalEnd > c.originalStart &&
           c.originalEnd <= frames &&
           std::abs((std::llround(c.noteStartSeconds * rate) - std::llround(c.sourceStartSeconds * rate)) -
                    c.bufferFirstFrame - c.originalStart) <= 1 &&
           std::abs((std::llround(c.noteEndSeconds * rate) - std::llround(c.sourceStartSeconds * rate)) -
                    c.bufferFirstFrame - c.originalEnd) <= 1;
}
inline bool layerOK(const Layer &l)
{
    return l.sample && l.velocityLow >= 1 && l.velocityHigh >= l.velocityLow && l.velocityHigh <= 127 &&
           l.startFrame >= 0 && l.endFrame >= -1 && l.startFrame < endOf(l) &&
           endOf(l) <= l.sample->pcm.getNumSamples();
}
using Ids = std::map<const Sample *, String>;
inline Result checkKit(const Kit &k, Ids &identities, const Ids &trusted)
{
    if (!labelOK(k.name))
        return Result::fail("Kit name is too long.");
    std::set<String> unique;
    size_t total = 0;
    for (const auto &p : k.pads)
    {
        if (!labelOK(p.name) || p.layers.size() > maxLayers)
            return Result::fail("Each pad supports up to eight velocity or round-robin layers.");
        for (const auto &l : p.layers)
        {
            if (!layerOK(l) || !labelOK(l.sample->name) ||
                (l.clock && !validClock(*l.clock, l.sample->pcm.getNumSamples(), l.sample->sampleRate)))
                return Result::fail("Invalid sample trim or velocity range.");
            if (l.loop && (l.clock || !validLoop(*l.loop, l.startFrame, endOf(l))))
                return Result::fail("Place the sustain loop inside the trim, with an overlap shorter than half the loop.");
            const auto &s = *l.sample;
            if (!sizeOK(s.pcm.getNumChannels(), s.pcm.getNumSamples(), s.sampleRate))
                return Result::fail(juce::String::fromUTF8(u8"Choose a mono or stereo 8–384 kHz sample within the 48 MiB PCM budget."));
            if (factorySamples().count(&s) || identities.count(&s))
                continue;
            auto known = trusted.find(&s);
            String hash;
            if (known != trusted.end())
                hash = known->second;
            else
            {
                for (int c = 0; c < s.pcm.getNumChannels(); ++c)
                    if (!finitePCM(s.pcm.getReadPointer(c), s.pcm.getNumSamples()))
                        return Result::fail("The sample contains non-finite audio.");
                hash = identity(s);
            }
            identities[&s] = hash;
            if (unique.insert(hash).second)
                total += bytesOf(s);
            if (total > maxPcmBytes)
                return Result::fail("The kit exceeds 48 MiB of unique custom sample audio.");
        }
    }
    return Result::ok();
}
inline void label(OutputStream &o, const String &text)
{
    auto bytes = text.getNumBytesAsUTF8();
    o.writeInt(int(bytes));
    o.write(text.toRawUTF8(), bytes);
}
inline void encode(const Kit &k, const Ids &ids, const std::array<float, parameterCount> &controls, int program,
                   MemoryBlock &out)
{
    std::map<String, const Sample *> sorted;
    for (auto &[s, h] : ids)
        sorted.emplace(h, s);
    MemoryOutputStream o(out, false);
    o.write("UNDCMER1", 8);
    const bool hasLoops = std::any_of(k.pads.begin(), k.pads.end(), [](const Pad& pad) {
        return std::any_of(pad.layers.begin(), pad.layers.end(), [](const Layer& layer) { return layer.loop.has_value(); });
    });
    const bool extended = controls[legatoIndex] != 0.f || controls[glideIndex] != 0.f;
    o.writeInt(extended ? 4 : hasLoops ? 3 : 2);
    o.writeInt(int(sorted.size()));
    std::map<String, int> indices;
    int ordinal = 0;
    for (auto &[sha, s] : sorted)
    {
        indices[sha] = ordinal++;
        o.writeInt(s->pcm.getNumChannels());
        o.writeInt(s->pcm.getNumSamples());
        o.writeDouble(s->sampleRate);
        for (int ch = 0; ch < s->pcm.getNumChannels(); ++ch)
            o.write(s->pcm.getReadPointer(ch), size_t(s->pcm.getNumSamples()) * 4);
    }
    for (auto &item : sorted)
        label(o, item.second->name);
    o.writeInt(program);
    label(o, k.name);
    for (auto &p : k.pads)
    {
        label(o, p.name);
        o.writeInt(int(p.layers.size()));
        for (auto &l : p.layers)
        {
            auto f = factorySamples().find(l.sample.get());
            if (f != factorySamples().end())
            {
                o.writeInt(0);
                o.writeInt(f->second.kit);
                o.writeInt(f->second.pad);
                o.writeInt(f->second.layer);
            }
            else
            {
                o.writeInt(1);
                o.writeInt(indices.at(ids.at(l.sample.get())));
            }
            o.writeInt(l.velocityLow);
            o.writeInt(l.velocityHigh);
            o.writeInt(l.startFrame);
            o.writeInt(l.endFrame);
            o.writeInt(l.clock ? 1 : 0);
            if (l.clock)
            {
                const auto &c = *l.clock;
                o.writeInt64(c.bufferFirstFrame);
                o.writeDouble(c.sourceStartSeconds);
                o.writeDouble(c.noteStartSeconds);
                o.writeDouble(c.noteEndSeconds);
                o.writeInt(c.originalStart);
                o.writeInt(c.originalEnd);
            }
            if (hasLoops || extended)
            {
                o.writeInt(l.loop ? 1 : 0);
                if (l.loop)
                {
                    o.writeInt(l.loop->startFrame);
                    o.writeInt(l.loop->endFrame);
                    o.writeInt(l.loop->crossfadeFrames);
                }
            }
        }
    }
    const int savedCount = extended ? parameterCount : legacyParameterCount;
    o.writeInt(savedCount);
    for (int i = 0; i < savedCount; ++i)
        o.writeFloat(controls[size_t(i)]);
    auto checksum = SHA256(o.getData(), o.getDataSize()).getRawData();
    o.write(checksum.getData(), checksum.getSize());
    o.flush();
}
class Reader
{
  public:
    Reader(const void *p, size_t n) : cursor(static_cast<const uint8_t *>(p)), left(n) {}
    const uint8_t *take(size_t n)
    {
        if (!ok || n > left)
        {
            ok = false;
            return nullptr;
        }
        auto *p = cursor;
        cursor += n;
        left -= n;
        return p;
    }
    template <class T> T scalar()
    {
        T value{};
        if (auto *p = take(sizeof(T)))
            std::memcpy(&value, p, sizeof(T));
        return value;
    }
    int integer() { return scalar<int32_t>(); }
    String text()
    {
        const int n = integer();
        if (n < 0 || n > 512)
        {
            ok = false;
            return {};
        }
        auto *p = take(size_t(n));
        if (!p || !n)
            return {};
        if (!CharPointer_UTF8::isValidString(reinterpret_cast<const char *>(p), n) ||
            std::memchr(p, 0, size_t(n)))
        {
            ok = false;
            return {};
        }
        auto result = String::fromUTF8(reinterpret_cast<const char *>(p), n);
        if (!labelOK(result))
            ok = false;
        return result;
    }
    const uint8_t *cursor;
    size_t left;
    bool ok = true;
};
inline Result decode(const void *bytes, size_t length, Saved *destination)
{
    auto invalid = [] { return Result::fail("Invalid or incomplete Meridian kit state."); };
    if (!bytes || length < 48 || length > maxStateBytes || std::memcmp(bytes, "UNDCMER1", 8) != 0)
        return invalid();
    const auto *data = static_cast<const uint8_t *>(bytes);
    auto checksum = SHA256(data, length - 32).getRawData();
    if (std::memcmp(checksum.getData(), data + length - 32, 32) != 0)
        return invalid();
    Reader r(data + 8, length - 32 - 8);
    const int format = r.integer();
    if (format < 1 || format > 4)
        return invalid();
    const int count = r.integer();
    if (count < 0 || count > padCount * maxLayers)
        return invalid();
    struct Item
    {
        int frames = 0;
        double sampleRate = 0.;
        std::shared_ptr<Sample> sample;
        bool used = false;
    };
    std::array<Item, padCount * maxLayers> custom;
    size_t total = 0;
    for (int i = 0; i < count; ++i)
    {
        int ch = r.integer(), frames = r.integer();
        double rate = r.scalar<double>();
        if (!sizeOK(ch, frames, rate))
            return invalid();
        const size_t plane = size_t(frames) * 4;
        total += plane * size_t(ch);
        if (total > maxPcmBytes || total > length)
            return invalid();
        auto &item = custom[size_t(i)];
        item.frames = frames;
        item.sampleRate = rate;
        if (destination)
        {
            item.sample = std::make_shared<Sample>();
            item.sample->sampleRate = rate;
            item.sample->pcm.setSize(ch, frames);
        }
        for (int c = 0; c < ch; ++c)
        {
            auto *raw = r.take(plane);
            if (!raw)
                return invalid();
            // MIDI state blocks need not be aligned; copy each float before validating it.
            for (int frame = 0; frame < frames; ++frame)
            {
                float value;
                std::memcpy(&value, raw + size_t(frame) * 4, 4);
                if (!std::isfinite(value))
                    return invalid();
            }
            if (destination)
                std::memcpy(item.sample->pcm.getWritePointer(c), raw, plane);
        }
    }
    for (int i = 0; i < count; ++i)
    {
        auto n = r.text();
        if (destination)
            custom[size_t(i)].sample->name = n;
    }
    Saved next;
    next.program = r.integer();
    next.kit.name = r.text();
    auto &factories = factoryKits();
    if (next.program < 0 || next.program >= int(factories.size()))
        return invalid();
    for (auto &pad : next.kit.pads)
    {
        pad.name = r.text();
        int layers = r.integer();
        if (layers < 0 || layers > maxLayers)
            return invalid();
        for (int j = 0; j < layers; ++j)
        {
            Layer l;
            int frames = 0;
            double sampleRate = 0;
            int kind = r.integer();
            if (kind == 0)
            {
                int kit = r.integer(), p = r.integer(), zone = r.integer();
                if (!isPositiveAndBelow(kit, int(factories.size())) || !isPositiveAndBelow(p, padCount))
                    return invalid();
                const auto &versions = factories[size_t(kit)].kit.pads[size_t(p)].layers;
                if (!isPositiveAndBelow(zone, int(versions.size())) || !versions[size_t(zone)].sample)
                    return invalid();
                l.sample = versions[size_t(zone)].sample;
                frames = l.sample->pcm.getNumSamples();
                sampleRate = l.sample->sampleRate;
            }
            else if (kind == 1)
            {
                int index = r.integer();
                if (!isPositiveAndBelow(index, count))
                    return invalid();
                auto &item = custom[size_t(index)];
                item.used = true;
                frames = item.frames;
                sampleRate = item.sampleRate;
                l.sample = item.sample;
            }
            else
                return invalid();
            l.velocityLow = r.integer();
            l.velocityHigh = r.integer();
            l.startFrame = r.integer();
            l.endFrame = r.integer();
            if (format >= 2)
            {
                int present = r.integer();
                if (present != 0 && present != 1)
                    return invalid();
                if (present)
                {
                    SliceClock c;
                    c.bufferFirstFrame = r.scalar<int64_t>();
                    c.sourceStartSeconds = r.scalar<double>();
                    c.noteStartSeconds = r.scalar<double>();
                    c.noteEndSeconds = r.scalar<double>();
                    c.originalStart = r.integer();
                    c.originalEnd = r.integer();
                    if (!validClock(c, frames, sampleRate))
                        return invalid();
                    l.clock = c;
                }
            }
            if (l.velocityLow < 1 || l.velocityHigh < l.velocityLow || l.velocityHigh > 127 ||
                l.startFrame < 0 || l.startFrame >= frames ||
                (l.endFrame != -1 && (l.endFrame <= l.startFrame || l.endFrame > frames)))
                return invalid();
            if (format >= 3)
            {
                const int present = r.integer();
                if (present != 0 && present != 1)
                    return invalid();
                if (present)
                {
                    const SustainLoop loop{r.integer(), r.integer(), r.integer()};
                    if (l.clock || !validLoop(loop, l.startFrame, l.endFrame == -1 ? frames : l.endFrame))
                        return invalid();
                    l.loop = loop;
                }
            }
            if (destination)
                pad.layers.push_back(std::move(l));
        }
    }
    for (int i = 0; i < count; ++i)
        if (!custom[size_t(i)].used)
            return invalid();
    const int savedCount = format >= 4 ? parameterCount : legacyParameterCount;
    if (r.integer() != savedCount)
        return invalid();
    for (int i = 0; i < savedCount; ++i)
    {
        auto &value = next.controls[size_t(i)];
        value = r.scalar<float>();
        if (!std::isfinite(value) || value < 0 || value > 1)
            return invalid();
    }
    if (!r.ok || r.left != 0)
        return invalid();
    if (destination)
        *destination = std::move(next);
    return Result::ok();
}
} // namespace studio::meridian::detail
