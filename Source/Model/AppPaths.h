#pragma once

#include <juce_core/juce_core.h>

namespace studio::appPaths
{
inline juce::File settingsFile(const juce::String& relativeName)
{
    auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
#if JUCE_MAC
    base = base.getChildFile("Application Support");
#endif
    return base.getChildFile("Undercut").getChildFile(relativeName);
}

inline juce::File projectsDirectory()
{
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("Undercut/Projects");
}
}
