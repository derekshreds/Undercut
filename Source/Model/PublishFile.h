#pragma once
#include <filesystem>
#include <juce_core/juce_core.h>

namespace studio
{
// The staging file is a sibling of the destination. An existing user file always wins the race.
// Defined in PublishFile.cpp so the platform headers it needs, <windows.h> in particular, stay out of every includer.
bool publishNewFile(const juce::File &staging, const juce::File &destination);

// Windows limits a file path to 259 characters unless both the PC and the app allow longer ones, so Undercut keeps
// the names of folders and files it is still writing short: a write never needs a longer path than its result.

// A new, unused name in `parent`: `prefix`, 8 random hex digits, then `suffix`. Used for hidden staging folders.
juce::File freshChild(const juce::File &parent, const juce::String &prefix, const juce::String &suffix = {});

// A TemporaryFile beside `target` named ".~<8 hex digits><target extension>". JUCE's own name for it,
// "<target name>_temp<hex>", is longer than the target, and File::replaceWithText or replaceWithData on that file
// lengthens it again.
class StagingFile : public juce::TemporaryFile
{
  public:
    explicit StagingFile(const juce::File &target)
        : TemporaryFile(target, freshChild(target.getParentDirectory(), ".~", target.getFileExtension()))
    {
    }
};

// The longest path Undercut creates inside a project folder, counted from it:
// Sources/Generations/Cue Fits/<clip id>/Revision-<SHA-256>-Trim-<gain>.json
constexpr int longestProjectPath = 154;

// True where paths of any length work: macOS, Linux, and Windows PCs with long paths turned on.
bool longPathsAvailable();

// Empty when `folder` leaves room for paths `depth` characters long below it. Otherwise a message giving Windows'
// limit and the longest folder path that would work.
juce::String pathLengthProblem(const juce::File &folder, int depth);
} // namespace studio
