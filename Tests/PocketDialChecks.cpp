#include "../Plugins/Meridian.h"
#include "../Source/Engine/Engine.h"
#include "../Source/Model/PocketDial.h"
#include "../Source/Model/ProductionNotes.h"
#include "../Source/Model/SectionMarkers.h"
#include <filesystem>
#include <set>
#include <stdexcept>

namespace studio
{
void checkPocketDial()
{
    using namespace juce;
    auto insist = [](bool ok, const String &why)
    {
        if (!ok)
            throw std::runtime_error(("Pocket Dial: " + why).toStdString());
    };
    const auto root = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                          .getChildFile("Undercut-pocket-" + Uuid().toString());
    ScopeGuard cleanup{[&] { root.deleteRecursively(); }};
    Session song;
    auto result = makePocketDial(root, song);
    insist(result.wasOk(), result.getErrorMessage());
    insist(song.bars == 96 && song.bpm == 126 && song.sections.size() == 7 &&
               sectionMarkers::validate(song).wasOk(),
           "96-bar sectioned score");
    auto find = [&](const String &name) -> const Track &
    {
        auto i =
            std::find_if(song.tracks.begin(), song.tracks.end(), [&](const Track &t) { return t.name == name; });
        insist(i != song.tracks.end(), name);
        return *i;
    };
    const auto &bass = find("Pocket bass");
    const auto &kick = find("Floor kick");
    const auto &top = find("Clap and shuffle");
    const auto &vox = find("Handset cuts");
    const auto &keys = find("Felt stabs");
    insist(bass.inserts.front().sidechainTrackId == kick.id && !bass.parameterLanes.empty() && !vox.sends.empty() &&
               !vox.sends.front().automation.empty(),
           "keyed bass and editable throws");
    std::set<int> dynamics, pads;
    for (const auto &c : top.clips)
        for (const auto &note : c.notes)
        {
            dynamics.insert(roundToInt(127 * note.velocity));
            pads.insert(note.pitch);
        }
    insist(dynamics.size() > 15 && pads.count(42) && pads.count(44) && pads.count(46),
           "real open, closed and pedal patterns with velocity");
    std::vector<int> order;
    insist(channelRenderOrder(song, order).wasOk(), "acyclic routing");
    insist(!song.masterPostFx.empty() && song.masterPostFx.front().identifier == "limiter", "downstream mastering");
    for (const auto &t : song.tracks)
        if (t.type == "midi")
            insist(root.getChildFile("Sources/MIDI/" + t.name + ".mid").existsAsFile(),
                   "collected performance for " + t.name);
    productionNotes::Guide guide;
    insist(productionNotes::read(song, guide).wasOk() && guide.chapters.size() == 6, "six production notes");
    insist(root.getChildFile("Sources/Audio/Handset and felt.wav").existsAsFile() &&
               root.getChildFile("Sources/Audio/Room hands/CC0.txt").existsAsFile(),
           "sample source and credit");
    // The musical cut-up uses a single embedded source with independently editable boundaries and playback
    // directions.
    meridian::Processor p;
    MemoryBlock state;
    insist(state.fromBase64Encoding(vox.instrumentPlugin.state) &&
               meridian::validateState(state.getData(), state.getSize()).wasOk(),
           "read embedded instrument");
    p.setStateInformation(state.getData(), int(state.getSize()));
    auto kit = p.snapshot();
    insist(kit && kit->name == "Handset and felt" &&
               kit->pads[0].layers[0].sample == kit->pads[7].layers[0].sample &&
               kit->pads[3].layers[0].startFrame > 0 &&
               kit->pads[3].layers[0].endFrame == kit->pads[4].layers[0].startFrame &&
               vox.instrumentPlugin.instanceId != keys.instrumentPlugin.instanceId,
           "independent edited slices share one retained PCM source");
    const auto &factory = meridian::factoryKits();
    insist(factory.size() >= 3, "three factory kits");
    for (const auto &kit : factory)
    {
        std::set<const meridian::Sample *> sources;
        for (int i = 0; i < 16; ++i)
        {
            const auto &layers = kit.kit.pads[size_t(i)].layers;
            insist(layers.size() == 4 && layers[0].velocityHigh < layers[2].velocityLow &&
                       layers[0].velocityLow == layers[1].velocityLow,
                   "two velocity layers and RR");
            for (const auto &l : layers)
                insist(l.sample && sources.insert(l.sample.get()).second &&
                           l.sample->pcm.getMagnitude(0, l.sample->pcm.getNumSamples()) > .4f,
                       "distinct playable attacks");
            insist(layers[0].sample->pcm.getNumSamples() != layers[1].sample->pcm.getNumSamples(),
                   "round robin changes the physical decay");
        }
        insist(kit.settings[6].choke > 0 && kit.settings[6].choke == kit.settings[10].choke,
               "open and closed hats share a choke group");
    }
}
} // namespace studio
