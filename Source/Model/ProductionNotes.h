#pragma once
#include "Session.h"

namespace studio::productionNotes
{
struct Chapter
{
    juce::String id,title,body,focusTrack,instance,parameter;
    juce::StringArray tracks;
    juce::Range<double> beats;
};
struct Guide {juce::String name,summary;std::vector<Chapter> chapters;};
struct Draft
{
    Guide guide;
    juce::MemoryBlock revision;
};
juce::File file(const Session&);
bool isGuidePath(const juce::String& projectRelativePath);
juce::Result read(const Session&,Guide&);
juce::Result write(const Session&,const Guide&);
juce::Result openDraft(const Session&, Draft&);
// Existing chapters keep their stored range and bindings. New chapters may be appended.
juce::Result saveDraft(const Session&, Draft&);
// The factory author can address a real strip by name. A missing or ambiguous channel is an authoring error.
struct Lesson
{
    juce::String title,body; int firstBar,lastBar; juce::StringArray channels;
    juce::String focusName;int slot=-1;juce::String parameter;
};
juce::Result publish(const Session&,const juce::String& summary,const std::vector<Lesson>&);
}
