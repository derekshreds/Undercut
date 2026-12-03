#pragma once
#include "SectionEdit.h"

namespace studio::sectionMarkers
{
constexpr size_t maxSections = 4096, maxOrders = 256, maxSteps = maxSections;
juce::String fileStem(const juce::String& title);
juce::Result validate(const Session&);
juce::Range<double> range(const Session&, const juce::String& id);
juce::Result put(Session&, SongSection);
juce::Result remove(Session&, const juce::String& id);
juce::Result fromClips(Session&, int trackIndex);
juce::Result saveOrder(Session&, SectionOrder);
juce::Result publishVersion(const Session&, const std::vector<juce::String>& order, const juce::String& name,
                            Session& published, const juce::File& destination = {},
                            FrozenSectionPolicy policy=FrozenSectionPolicy::requireThawed);
juce::Result publishLoopVersion(const Session &, LoopTimeEdit, const juce::String &name, Session &published,
                               const juce::File &destination = {},
                               FrozenSectionPolicy policy = FrozenSectionPolicy::requireThawed);
void encode(juce::var& document, const Session&);
juce::Result decode(const juce::var& document, Session&);
}
