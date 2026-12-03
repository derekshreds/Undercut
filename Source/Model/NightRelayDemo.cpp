#include "PhrasingDemo.h"
#include "MidiCycle.h"
#include "MidiFiles.h"
#include "PublishFile.h"
#include <UndercutSessionData.h>

namespace studio
{
juce::Result makeNightRelay(const juce::File &directory, Session &destination)
{
    using namespace juce;
    if (directory.exists() &&
        (!directory.isDirectory() || directory.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty project folder for Night Relay.");
    if (auto r = createLayout(directory); r.failed())
        return r;
    const auto before = directory.getChildFile("Before recording.undercut");
    const auto raw = directory.getChildFile("Sources/Recordings/Night Relay - original performance.mid");
    struct Asset
    {
        File target;
        const void *bytes;
        int size;
    };
    const Asset assets[]{
        {before, UndercutSessionData::SessionBefore_undercut, UndercutSessionData::SessionBefore_undercutSize},
        {raw, UndercutSessionData::Performance_mid, UndercutSessionData::Performance_midSize},
        {midiCycleReceipt(raw), UndercutSessionData::Clock_json, UndercutSessionData::Clock_jsonSize},
        {raw.withFileExtension("midcycle.data"), UndercutSessionData::Journal_data,
         UndercutSessionData::Journal_dataSize}};
    for (const auto &a : assets)
    {
        TemporaryFile temp(a.target);
        if (!temp.getFile().replaceWithData(a.bytes, size_t(a.size)) ||
            !publishNewFile(temp.getFile(), a.target))
            return Result::fail("Could not collect " + a.target.getFileName());
    }
    Session s;
    MidiCycleCapture recorded;
    if (auto r = loadSession(before, s); r.failed())
        return r;
    if (auto r = readMidiCycle(raw, recorded); r.failed())
        return r;
    int clip = -1;
    if (auto r = placeMidiCycle(s, 0, recorded, clip); r.failed())
        return r;
    s.manifestName = "Session.undercut";
    if (auto r = saveSession(s); r.failed())
        return r;
    if (auto r = exportMidi(s, 0, s.folder.getChildFile("Sources/MIDI/Night Relay - edited performance.mid"));
        r.failed())
        return r;
    destination = std::move(s);
    return Result::ok();
}
} // namespace studio
