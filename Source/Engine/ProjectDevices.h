#pragma once
#include "Engine.h"

namespace studio::projectDevices
{
struct Match
{
    ProjectDevice device;
    std::optional<juce::PluginDescription> candidate;
    juce::String advertisedClass;
};
Match resolve(const PluginSlot&,const juce::String& identifier,const juce::Array<juce::PluginDescription>& catalog);
// Called on a newly created VST3, before handing it opaque state or MIDI mappings belonging to a saved class.
juce::Result verifyInstance(juce::AudioPluginInstance&,const PluginSlot&,Match&);
juce::String diagnostic(const ProjectDevice&);
}
