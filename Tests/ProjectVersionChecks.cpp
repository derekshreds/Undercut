#include "../Source/Model/Session.h"
#include <filesystem>
#include <stdexcept>

namespace studio
{
void checkProjectVersions()
{
    using namespace juce;
    auto require = [](bool ok, const char *msg)
    {
        if (!ok)
            throw std::runtime_error(msg);
    };
    auto dir = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                   .getChildFile("UndercutVersion-" + Uuid().toString());
    ScopeGuard cleanup{[&] { dir.deleteRecursively(); }};
    Session s;
    s.name = "Tracking";
    s.folder = dir;
    auto track = makeTrack("midi", "Keys", 0);
    Clip midi;
    midi.name = "Intro";
    midi.notes = {{60, 0, 1, .8f}};
    track.clips.push_back(midi);
    s.tracks.push_back(track);
    require(saveSession(s).wasOk() && savedVersions(s).isEmpty(),
            "A new project has unexpected prior versions");
    auto saved = sessionFile(s).loadFileAsString();
    require(saveSession(s).wasOk() && savedVersions(s).isEmpty(),
            "An unchanged save created a duplicate revision");
    s.bpm = 147;
    s.tracks[0].clips[0].notes[0].pitch = 65;
    require(saveSession(s).wasOk(), "Failed to update project");
    const auto history = savedVersions(s);
    require(history.size() == 1 && history[0].loadFileAsString() == saved,
            "Previous manifest bytes were not preserved");
    Session restored;
    require(restoreVersionAsCopy(s, history[0], restored).wasOk(), "Could not recover a prior mix");
    require(restored.folder == dir && sessionFile(restored) != sessionFile(s) &&
                restored.tracks[0].clips[0].notes[0].pitch == 60 &&
                sessionFile(restored).hasIdenticalContentTo(history[0]),
            "Restored mix lost contents or asset root");
    Session again;
    require(loadSession(sessionFile(s), again).wasOk() && again.bpm == 147 &&
                again.tracks[0].clips[0].notes[0].pitch == 65,
            "Restoration overwrote the current mix");
    require(!restoreVersionAsCopy(s, sessionFile(s), again).wasOk(),
            "A file outside the version folder was treated as a snapshot");
}
} // namespace studio
