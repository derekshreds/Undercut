#include "../Source/Model/ProjectMedia.h"
#include "../Source/Model/Comp.h"
#include "../Source/Model/Conductor.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <filesystem>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
namespace pm = projectMedia;
void expect(bool result,const String& message)
{
    if (!result) throw std::runtime_error(("Project media: " + message).toStdString());
}
void ok(const Result& r) { expect(r.wasOk(),r.getErrorMessage()); }
const pm::Entry& at(const pm::Audit& audit,const String& p)
{
    for (const auto& e : audit.entries) if (e.path == p) return e;
    throw std::runtime_error(("Missing inventory row: " + p).toStdString());
}
File write(const File& dir,const String& path,const String& text)
{
    auto f = dir.getChildFile(path);
    ok(f.getParentDirectory().createDirectory());
    expect(f.replaceWithText(text),path);
    return f;
}
void tone(const File& f,float gain)
{
    ok(f.getParentDirectory().createDirectory());
    WavAudioFormat wav;
    std::unique_ptr<OutputStream> out(f.createOutputStream().release());
    auto w = wav.createWriterFor(out,AudioFormatWriterOptions().withSampleRate(48000)
                                     .withNumChannels(1).withBitsPerSample(16));
    expect(w != nullptr,"WAV fixture writer");
    AudioBuffer<float> audio(1,300);
    for (int i=0;i<300;++i) audio.setSample(0,i,gain * std::sin(float(i) * .173f));
    expect(w->writeFromAudioSampleBuffer(audio,0,300),"fixture PCM");
}
}
void checkProjectMedia()
{
    using namespace juce;
    namespace pm = projectMedia;
    const auto tmp = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str())).getChildFile("Undercut media test " + Uuid().toString());
    ScopeGuard clean{[&] { tmp.deleteRecursively(); }};
    Session s;
    s.folder = tmp.getChildFile("Project");
    const auto searchRoot = tmp.getChildFile("Candidates");
    const String dry = "Sources/Audio/Guitar.wav", alternate = "Sources/Audio/Alternate.wav";
    const String active = "Stems/Printed cue.wav", history = "Mixdowns/Earlier cue.wav";
    auto& track = s.tracks.emplace_back(makeTrack("audio","Guitars",0));
    Clip c;
    c.name = "Verse"; c.length = 2; c.file = dry;
    ok(comp::addTake(c,"Alternate",alternate,0.,0.,1.,ConductorMap(s)));
    ok(comp::selectWhole(c,c.takes.front().id,ConductorMap(s)));
    track.clips.push_back(c);
    Clip printed; printed.name = "Print"; printed.file = active; track.clips.push_back(printed);
    s.artwork = "Artwork/Cover.png";
    for (const auto& f : {dry,alternate,active,history}) tone(s.folder.getChildFile(f),.31f);
    write(s.folder,"Stems/Unused.wav","old stem");
    write(s.folder,"Artwork/Cover.png","art");
    write(s.folder,"Mixdowns/Unused.wav","optional");
    write(s.folder,"Cache/Elastic/transient-cache","cache");
    write(s.folder,"Sources/Generations/a/take.json",R"({"model":"lyria","audio":"source.mp3","rejected":true,"requestId":"r"})");
    write(s.folder,"Sources/Generations/a/source.mp3","returned data");
    write(s.folder,"Sources/Generations/Requests/r.json",R"({"takeIds":["a","unplaced"],"status":"completed"})");
    auto midi = write(s.folder,"Sources/Recordings/Pass.mid","original midi");
    auto journal = write(s.folder,"Sources/Recordings/Pass.midcycle.data","original event timing");
    auto receipt = "{\"format\":\"Undercut MIDI cycle\",\"midi\":\"Pass.mid\",\"midiSha256\":\"" +
                     SHA256(midi).toHexString() + "\",\"journalSha256\":\"" + SHA256(journal).toHexString() + "\"}";
    write(s.folder,"Sources/Recordings/Pass.midcycle.json",receipt);
    ok(saveSession(s));
    auto historical = s;
    historical.tracks[0].clips[1].file = history;
    ok(saveSessionSnapshot(historical,s.folder.getChildFile("Versions/Retained.undercutversion")));

    pm::Audit audit;
    ok(pm::scan(s,audit));
    expect(!audit.indexed && at(audit,dry).playback && !at(audit,alternate).playback &&
           at(audit,alternate).current && !at(audit,dry).optional,"comp audibility and retained take state");
    expect(!at(audit,history).optional && !at(audit,history).current && !at(audit,history).playback &&
           !at(audit,active).optional && at(audit,active).playback && at(audit,"Stems/Unused.wav").optional,
           "referenced exports distinguish archival and current playback");
    expect(at(audit,"Artwork/Cover.png").current && !at(audit,"Artwork/Cover.png").playback &&
           at(audit,"Sources/Generations/a/source.mp3").usedBy.joinIntoString(" ").contains("rejected") &&
           at(audit,"Sources/Generations/unplaced/take.json").status == pm::Status::missing,
           "artwork, rejected and undelivered listed generation outputs");
    expect(at(audit,"Sources/Recordings/Pass.midcycle.data").status == pm::Status::verified &&
           !at(audit,"Sources/Recordings/Pass.mid").playback,"receipt verifies unselected MIDI capture bytes");
    expect(at(audit,dry).status == pm::Status::unindexed,"legacy bytes were silently identified");
    for(const auto& e:audit.entries)expect(!e.path.startsWith("Cache/"),"derived cache entered inventory");
    auto slim = pm::encodeIndex(audit,false);
    auto json = JSON::toString(slim);
    expect(json.contains(active) && json.contains(history) && !json.contains("Unused.wav"),"working archive media scope");
    auto snapshot = tmp.getChildFile("Working.json");
    ok(pm::writeIndexCopy(audit,snapshot,false));
    expect(pm::writeIndexCopy(audit,snapshot,false).failed(),"index copy overwrote an existing artifact");
    ok(pm::writeIndex(s,audit));
    ok(pm::scan(s,audit));
    expect(audit.indexed && at(audit,dry).status == pm::Status::verified,"checkpoint pin");
    auto protectedFile = s.folder.getChildFile(dry);
    const auto expected = SHA256(protectedFile).toHexString();
    ok(searchRoot.createDirectory());
    auto renamed = searchRoot.getChildFile("Renamed.wav");
    expect(protectedFile.copyFileTo(renamed),"renamed candidate");
    write(searchRoot,"Elsewhere/Guitar.wav","same name wrong bytes");
    expect(protectedFile.deleteFile(),"vacate test fixture");
    ok(pm::scan(s,audit));
    expect(at(audit,dry).expectedSha256 == expected && at(audit,dry).status == pm::Status::missing,"missing retained pin");
    pm::Audit selected = audit; selected.entries = {at(audit,dry)};
    std::vector<pm::Match> matches;
    ok(pm::search(selected,{searchRoot,renamed},matches));
    expect(matches.size() == 2 && matches[0].exact && matches[0].file == renamed && !matches[1].exact,
           "renamed exact and ambiguous same-name candidates");
    StringArray repaired;
    expect(pm::restoreExact(audit,{matches[1]},repaired).failed() && !protectedFile.exists(),"name-only restoration");
    expect(pm::restoreExact(audit,{matches.front()},repaired,[]{return true;}).failed() && !protectedFile.exists(),"canceled repair installed a source");
    write(s.folder,dry,"existing replacement");
    expect(pm::restoreExact(audit,{matches.front()},repaired).failed() && protectedFile.loadFileAsString()=="existing replacement",
           "race at original path overwrote bytes");
    ok(pm::scan(s,audit));
    expect(at(audit,dry).status == pm::Status::changed && at(audit,dry).expectedSha256 == expected,"changed bytes replaced prior identity");
    ok(pm::writeIndex(s,audit));
    ok(pm::scan(s,audit));
    expect(at(audit,dry).status == pm::Status::changed && at(audit,dry).expectedSha256 == expected,"checkpoint blessed a substitution");
    expect(protectedFile.deleteFile(),"vacate changed fixture");
    ok(pm::scan(s,audit));
    ok(pm::restoreExact(audit,{matches.front(),matches.front()},repaired));
    expect(repaired.size()==1 && SHA256(protectedFile).toHexString()==expected && renamed.existsAsFile(),"exact restore and candidate retention");

    auto oldBytes = sessionFile(s).loadFileAsString();
    const String missing = "Sources/Audio/Unidentified.wav";
    s.tracks[0].clips[1].file = missing;
    ok(pm::scan(s,audit));
    expect(at(audit,missing).expectedSha256.isEmpty() && at(audit,missing).status == pm::Status::missing,"unknown missing identity");
    Session recovered;
    auto invalidCandidate = searchRoot.getChildFile("Elsewhere/Guitar.wav");
    expect(pm::recoverLegacy(s,at(audit,missing),invalidCandidate,recovered).failed(),"non-audio replacement accepted");
    ok(pm::recoverLegacy(s,at(audit,missing),renamed,recovered));
    auto remapped = recovered.tracks[0].clips[1].file;
    expect(remapped.startsWith("Sources/Recovered/") && SHA256(s.folder.getChildFile(remapped)).toHexString()==expected &&
           !s.folder.getChildFile(missing).exists() && sessionFile(s).loadFileAsString()==oldBytes &&
           sessionFile(recovered).existsAsFile() && renamed.existsAsFile(),"nondestructive independent legacy version");
    Session loaded;
    ok(loadSession(sessionFile(recovered),loaded));
    expect(loaded.tracks[0].clips[1].file==remapped,"new version failed to reopen independently");

    for(const auto& bad: StringArray{"../source.wav","C:/file.wav","C:relative","/abs","src\\file","A//B",
                                     "track/CON.wav","track/LpT1.txt","track/end. ","x/../y","x/.","x/pipe|"})
        expect(!pm::portablePath(bad),"nonportable path accepted: " + bad);
    expect(pm::portablePath("Sources/Audio/Room - take 02.wav"),"regular source path rejected");
    auto hostile=s; hostile.tracks[0].clips[1].file="../outside.wav";
    auto other=hostile.tracks[0].clips.front();other.takes.clear();other.compRanges.clear();other.file="sources/Audio/Guitar.wav";
    hostile.tracks[0].clips.push_back(other);
    ok(pm::scan(hostile,audit));
    expect(at(audit,"../outside.wav").status==pm::Status::unsafe && at(audit,dry).status==pm::Status::unsafe,
           "escaping path or case alias accepted");
    expect(pm::writeIndex(hostile,audit).failed(),"unsafe paths enrolled");
    auto previous=audit;
    expect(pm::scan(s,audit,[]{return true;}).failed() && audit.entries.size()==previous.entries.size(),"canceled scan replaced results");
#if !JUCE_WINDOWS
    std::error_code ec;
    auto link=s.folder.getChildFile("Sources/Linked recordings");
    std::filesystem::create_directory_symlink(std::filesystem::u8path(searchRoot.getFullPathName().toRawUTF8()),
                                             std::filesystem::u8path(link.getFullPathName().toRawUTF8()),ec);
    expect(!ec,"fixture symlink");
    ok(pm::scan(s,audit));
    expect(at(audit,"Sources/Linked recordings").status==pm::Status::unsafe,"followed a symlink directory");
#endif
    auto index=s.folder.getChildFile(pm::indexName);
    auto damaged=JSON::parse(index);
    damaged.getDynamicObject()->setProperty("entriesSha256",String::repeatedString("0",64));
    expect(index.replaceWithText(JSON::toString(damaged)) && pm::scan(s,audit).failed(),"index corruption accepted");
}
} // namespace studio
