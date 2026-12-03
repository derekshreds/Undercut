#include "Studio.h"
#include "ExampleBrowser.h"
#include "../Model/FactoryProjects.h"

namespace studio
{
using namespace juce;

namespace
{
String exampleDetails(const String& name)
{
    static constexpr std::pair<const char*, const char*> notes[]{
        {"Carbon Pocket", "Bass house / 128 BPM / E minor / Driven saw and alternating echoes"},
        {"Clocked In", "Minimal tech house / 127 BPM / B-flat minor / Offbeat bass and swung echoes"},
        {"Closing Shift", "Bass house / 126 BPM / D minor / Swung stereo throws"},
        {"Closing Shift - Club Mix", "Bass house / 126 BPM / D minor / DJ intro and two drops"},
        {"Contact Patch", "Bass house / 128 BPM / E minor / Held saw and a prepared Stable Audio brief"},
        {"Counterweight - Original", "Progressive house / 126 BPM / Original 104-bar arrangement"},
        {"Grip Shift", "Bass house / 130 BPM / F-sharp minor / Saw motion and vowel chop"},
        {"Load Limit", "Tech house / 127 BPM / F-sharp minor / Bass and rim replies"},
        {"Low Relay", "Bass house / 129 BPM / C-sharp minor / Ripple saw and alternating echoes"},
        {"Night Current", "Bass house / 128 BPM / G-sharp minor / Saw automation and alternating echoes"},
        {"Night Current - Afterimage", "Bass house / 128 BPM / G-sharp minor / Saw swell and stereo echo / A/B at 11.25 s"},
        {"Scatterglass - Portable Recovery", "Editable recovery / Printed lead and a Vector Poly version"},
        {"Side Door", "Bass house / 132 BPM / G minor / Broken kicks and left/right echo"},
        {"Tread Signal", "Minimal techno / 134 BPM / F Dorian / Syncopated saw bass and filtered stereo throws"}
    };
    for (const auto& [title, detail] : notes)
        if (name == juce::String(title)) return detail;
    return "Packaged session";
}

File examplePreview(const File& archive)
{
    const auto title = archive.getFileNameWithoutExtension();
    for (const auto& name : {title + " A-B.wav", title + ".mp3"})
    {
        const auto preview = archive.getSiblingFile(name);
        if (preview.existsAsFile() && !preview.isSymbolicLink()) return preview;
    }
    return {};
}

std::vector<ExampleBrowser::Cue> exampleCues(const String& name)
{
    if (name == "Tread Signal")
        return {{"Alternating echoes", 47.8}, {"Held saw swell", 58.4}};
    if (name == "Low Relay")
        return {{"Drop", 7.44}, {"Held C-sharp", 11.32}, {"Held E", 26.75}};
    if (name == "Night Current - Afterimage")
        return {{"Original mix", 0.}, {"Afterimage mix", 11.25}};
    return {};
}
} // namespace

void Studio::browseExamples()
{
    if (!exampleBrowser)
    {
        std::vector<ExampleBrowser::Entry> entries;
        const auto safe = SafePointer<Studio>(this);
        for (const auto& archive : packagedExampleProjects())
        {
            const auto name = archive.getFileNameWithoutExtension();
            entries.push_back({name, exampleDetails(name), examplePreview(archive), true, [safe, archive] {
                if (!safe || safe->recording || safe->exporting) return;
                safe->exampleBrowser->setVisible(false);
                safe->requestOpen(archive);
            }, exampleCues(name)});
        }
        for (const auto& example : examples)
            entries.push_back({example.menuName, example.featured ? "Factory arrangement" : "Production study", {}, false,
                [safe, id = example.id] {
                    if (!safe || safe->recording || safe->exporting) return;
                    safe->exampleBrowser->setVisible(false);
                    safe->openFactoryExample(id);
                }, {}});
        exampleBrowser = std::make_unique<ExampleBrowser>(std::move(entries), engine.devices(), [safe] {
            if (!safe || safe->recording) return false;
            safe->stopMidiSource();
            safe->stopFileAudition();
            if (safe->referenceWindow) safe->referenceWindow->stopAudition();
            if (safe->generator) safe->generator->stopAudition();
            safe->arrangement.stopTakeAudition();
            safe->engine.stop();
            return true;
        });
    }
    exampleBrowser->setVisible(true);
    exampleBrowser->toFront(true);
}

void Studio::openFactoryExample(Example id)
{
    const auto* example = factoryProjectFromMenuCommand(factoryProjectMenuCommand(id));
    if (!example) return;
    confirmChanges([safe = SafePointer<Studio>(this), owner = projectOpenRevision, example] {
        if (!safe || safe->projectOpenRevision != owner) return;
        const String name = example->name;
        const auto parent = safe->projectsFolder();
        auto directory = parent.getChildFile(name);
        const auto manifest = directory.getChildFile("Session.undercut");
        const auto opened = [safe, id = int(example->id)] { if (safe) safe->showFactoryView(id); };
        Session next;
        if (manifest.existsAsFile() && loadSession(manifest, next).wasOk())
        {
            safe->resetSession(std::move(next), opened);
            return;
        }
        if (directory.exists())
            directory = parent.getNonexistentChildFile(name, {});
        if (auto result = createFactoryProject(example->id, directory, next); result.failed())
            safe->showProblem(result.getErrorMessage());
        else
            safe->resetSession(std::move(next), opened);
    });
}
} // namespace studio
