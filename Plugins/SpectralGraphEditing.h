#pragma once
#include "ParametricEQ.h"
#include <bitset>
#include <cmath>
#include <optional>
#include <vector>

namespace studio::spectral
{
// All functions are message-thread operations on the original automatable band parameters.
using BandSelection = std::bitset<bandCount>;

class GraphParameterChanges
{
  public:
    void set(juce::RangedAudioParameter &parameter, float normalized)
    {
        normalized = juce::jlimit(0.f, 1.f, normalized);
        auto it =
            std::find_if(writes.begin(), writes.end(), [&](const auto &w) { return w.first == &parameter; });
        if (it == writes.end())
            writes.emplace_back(&parameter, normalized);
        else
            it->second = normalized;
    }
    bool apply()
    {
        writes.erase(
            std::remove_if(writes.begin(), writes.end(),
                           [](const auto &w) { return std::abs(w.first->getValue() - w.second) < .0000001f; }),
            writes.end());
        // Open every touched parameter before writing. Hosts see one overlapping edit transaction.
        for (auto &w : writes)
            w.first->beginChangeGesture();
        for (auto &w : writes)
            w.first->setValueNotifyingHost(w.second);
        for (auto i = writes.rbegin(); i != writes.rend(); ++i)
            i->first->endChangeGesture();
        return !writes.empty();
    }
    std::vector<std::pair<juce::RangedAudioParameter *, float>> writes;
};

class SpectralGraphEditing
{
  public:
    explicit SpectralGraphEditing(Processor &processor) : eq(processor)
    {
        for (int band = 0; band < bandCount; ++band)
        {
            const auto prefix = parameterID(band, "");
            for (auto *p : eq.getParameters())
                if (auto *r = dynamic_cast<juce::RangedAudioParameter *>(p);
                    r && r->getParameterID().startsWith(prefix))
                    parameters[size_t(band)].push_back(r);
        }
    }
    ~SpectralGraphEditing()
    {
        finish();
    }
    bool factorySettings(int i) const
    {
        auto *active = get(i, "enabled");
        for (auto *p : parameters[size_t(i)])
            if (p != active && std::abs(p->getValue() - p->getDefaultValue()) > .000001f)
                return false;
        return true;
    }
    int available(double hz) const
    {
        int best = -1, bestPriority = 4;
        double bestDistance = std::numeric_limits<double>::infinity();
        for (int i = 0; i < bandCount; ++i)
        {
            const auto b = eq.band(i);
            if (b.enabled || !factorySettings(i))
                continue;
            // Prefer empty expansion slots. Bypassed, customised bands keep their stored processing.
            const int priority = i >= legacyBandCount ? 0 : 1;
            const double distance = std::abs(std::log(hz / b.hz));
            if (priority < bestPriority || (priority == bestPriority && distance < bestDistance))
            {
                best = i;
                bestPriority = priority;
                bestDistance = distance;
            }
        }
        return best;
    }
    int create(float hz, float db, std::optional<float> external, Placement target, bool perFrequency = false)
    {
        int i = available(hz);
        if (i < 0)
            return -1;
        GraphParameterChanges changes;
        defaults(changes, i);
        set(changes, i, "shape", float(Shape::bell));
        set(changes, i, "hz", hz);
        set(changes, i, "gain", external ? 0.f : db);
        set(changes, i, "q", external ? 1.4f : 1.f);
        set(changes, i, "placement", float(target));
        if (external)
        {
            set(changes, i, "key", 1.f);
            set(changes, i, "threshold", *external);
            set(changes, i, "range", -4.f);
            set(changes, i, "dynamic", 1.f);
        }
        if (perFrequency)
        {
            set(changes, i, "dynamic", 1.f);
            set(changes, i, "spectral", 1.f);
            set(changes, i, "selectivity", 65.f);
            if (auto *global = eq.parameters.getParameter("frequencyProcessing"))
                changes.set(*global, 1.f);
        }
        set(changes, i, "enabled", 1.f);
        changes.apply();
        return i;
    }
    void remove(const BandSelection &selection)
    {
        GraphParameterChanges changes;
        each(selection, [&](int i) {
            set(changes, i, "enabled", 0.f);
            defaults(changes, i);
        });
        changes.apply();
    }
    void reset(const BandSelection &selection)
    {
        GraphParameterChanges changes;
        each(selection, [&](int i) { defaults(changes, i); });
        changes.apply();
    }
    void enable(const BandSelection &selection, bool active)
    {
        GraphParameterChanges changes;
        each(selection, [&](int i) { set(changes, i, "enabled", active ? 1.f : 0.f); });
        changes.apply();
    }
    void changeQ(const BandSelection &selection, double octaves)
    {
        GraphParameterChanges changes;
        double lo = -100., hi = 100.;
        each(selection, [&](int i) {
            double q = eq.band(i).q;
            lo = std::max(lo, std::log2(.2 / q));
            hi = std::min(hi, std::log2(12. / q));
        });
        auto ratio = std::exp2(std::clamp(octaves, std::min(0., lo), std::max(0., hi)));
        each(selection, [&](int i) { set(changes, i, "q", float(eq.band(i).q * ratio)); });
        changes.apply();
    }
    void begin(const BandSelection &bands)
    {
        finish();
        dragged = bands;
        each(dragged, [&](int i) { start[size_t(i)] = eq.band(i); });
    }
    bool moving() const
    {
        return dragged.any();
    }
    void move(double octaves, double db, double ceiling, bool activateSingle)
    {
        if (!moving())
            return;
        double minX = -100., maxX = 100., minY = -100., maxY = 100.;
        each(dragged, [&](int i) {
            const auto &b = start[size_t(i)];
            minX = std::max(minX, std::log2(20. / b.hz));
            maxX = std::min(maxX, std::log2(ceiling / b.hz));
            const bool cut = isCut(b.shape);
            const double gain = cut ? 20. * std::log10(b.q) : b.gain;
            minY = std::max(minY, (cut ? 20. * std::log10(.2) : -24.) - gain);
            maxY = std::min(maxY, (cut ? 20. * std::log10(12.) : 24.) - gain);
        });
        const auto x = std::clamp(octaves, std::min(minX, 0.), std::max(maxX, 0.));
        const auto y = std::clamp(db, std::min(minY, 0.), std::max(maxY, 0.));
        GraphParameterChanges changes;
        each(dragged, [&](int i) {
            const auto &b = start[size_t(i)];
            if (activateSingle && dragged.count() == 1)
                set(changes, i, "enabled", 1.f);
            if (octaves != 0 || hasGesture(get(i, "hz")))
                set(changes, i, "hz", float(b.hz * std::exp2(x)));
            if (isCut(b.shape))
            {
                if (db != 0 || hasGesture(get(i, "q")))
                    set(changes, i, "q", float(b.q * std::pow(10., y / 20.)));
            }
            else if (db != 0 || hasGesture(get(i, "gain")))
                set(changes, i, "gain", float(b.gain + y));
        });
        for (auto &w : changes.writes)
            if (std::abs(w.first->getValue() - w.second) > .0000001f && !hasGesture(w.first))
            {
                ongoing.emplace_back(w.first, w.first->getValue());
                w.first->beginChangeGesture();
            }
        for (auto &w : changes.writes)
            if (std::abs(w.first->getValue() - w.second) > .0000001f)
                w.first->setValueNotifyingHost(w.second);
    }
    void finish(bool cancel = false)
    {
        if (cancel)
            for (const auto &w : ongoing)
                w.first->setValueNotifyingHost(w.second);
        for (auto i = ongoing.rbegin(); i != ongoing.rend(); ++i)
            i->first->endChangeGesture();
        ongoing.clear();
        dragged.reset();
    }

  private:
    Processor &eq;
    std::array<std::vector<juce::RangedAudioParameter *>, bandCount> parameters;
    std::array<Band, bandCount> start{};
    BandSelection dragged;
    std::vector<std::pair<juce::RangedAudioParameter *, float>> ongoing;
    template <class F> static void each(const BandSelection &bands, F &&f)
    {
        for (int i = 0; i < bandCount; ++i)
            if (bands.test(size_t(i)))
                f(i);
    }
    bool hasGesture(const juce::RangedAudioParameter *p) const
    {
        return std::any_of(ongoing.begin(), ongoing.end(), [&](const auto &w) { return w.first == p; });
    }
    juce::RangedAudioParameter *get(int i, const char *field) const
    {
        return eq.parameters.getParameter(parameterID(i, field));
    }
    void set(GraphParameterChanges &changes, int i, const char *key, float actual) const
    {
        if (auto *p = get(i, key))
        {
            const auto &range = p->getNormalisableRange();
            auto physical = range.snapToLegalValue(juce::jlimit(range.start, range.end, actual));
            changes.set(*p, p->convertTo0to1(physical));
        }
    }
    void defaults(GraphParameterChanges &changes, int i) const
    {
        auto *active = get(i, "enabled");
        for (auto *p : parameters[size_t(i)])
            if (p != active)
                changes.set(*p, p->getDefaultValue());
    }
};
} // namespace studio::spectral
