#pragma once
#include "Session.h"

namespace studio
{
enum class FrozenSectionPolicy
{
    requireThawed,
    thawInCopy
};
enum class LoopTimeEdit { repeat, remove };
enum class SectionMove { earlier, later };
// IDs refer to source markers. The source and any existing destination survive a rejected edit.
// A changed result is an independent musical arrangement that references the original collected media.
juce::Result arrangeSections(const Session &source, const std::vector<juce::String> &order, Session &output,
                             FrozenSectionPolicy policy = FrozenSectionPolicy::requireThawed);
juce::Result arrangeLoopTime(const Session &source, LoopTimeEdit, Session &output,
                            FrozenSectionPolicy policy = FrozenSectionPolicy::requireThawed);
juce::Result arrangeLoopTimeHere(const Session &source, LoopTimeEdit, Session &output);
juce::Result moveSectionHere(const Session& source, const juce::String& id, SectionMove, Session& output);
} // namespace studio
