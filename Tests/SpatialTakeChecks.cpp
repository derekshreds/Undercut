#include "../Source/UI/Studio.h"
#include "../Source/AI/Lyria.h"
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>
namespace studio
{
void checkSpatialTake()
{
    using namespace juce;
    auto check = [](bool ok, const char *reason)
    {
        if (!ok)
            throw std::runtime_error(reason);
    };
    auto folder =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-spatial-take-" + Uuid().toString());
    struct Cleanup
    {
        File folder;
        ~Cleanup()
        {
            folder.deleteRecursively();
        }
    } cleanup{folder};
    Session s;
    s.folder = folder;
    s.name = "Spatial take check";
    s.tracks.push_back(makeTrack("audio", "Existing track", 0));
    check(saveSession(s).wasOk(), "Could not make spatial project");
    MemoryBlock wav;
    std::unique_ptr<OutputStream> out = std::make_unique<MemoryOutputStream>(wav, false);
    auto w = WavAudioFormat().createWriterFor(
        out, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(1).withBitsPerSample(24));
    AudioBuffer<float> b(1, 24000);
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample(0, i, float(.13 * std::sin(i * 2. * MathConstants<double>::pi * 1130. / 48000.)));
    check(w && w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()), "Could not collect take fixture");
    w.reset();
    lyria::Brief brief;
    brief.title = "Spatial variation";
    brief.direction = "Upper-register plucked notes.";
    auto response = JSON::parse(
        R"({"status":"completed","steps":[{"type":"model_output","content":[{"type":"audio","mime_type":"audio/wav"}]}]})");
    auto &item = response["steps"].getArray()->getReference(0)["content"].getArray()->getReference(0);
    item.getDynamicObject()->setProperty("data", Base64::toBase64(wav.getData(), wav.getSize()));
    lyria::Take take;
    lyria::Receipt receipt;
    check(lyria::beginReceipt(folder, brief, receipt).wasOk() &&
              lyria::receive(folder, brief, response, take, &receipt).wasOk(),
          "Could not store local take fixture");
    check(lyria::setRejected(folder, take, true).wasOk(), "Could not mark the alternate rejected");
    auto audioHash = SHA256(take.audio), recordHash = SHA256(take.directory.getChildFile("take.json")),
         requestHash = SHA256(receipt.path);
    Studio host(sessionFile(s), folder);
    check(host.placeStereoTake(take).wasOk() && host.session.tracks.size() == 2,
          "Could not place spatial take from library");
    const auto &t = host.session.tracks.back();
    check(t.inserts.size() == 1 && t.inserts.front().identifier == "parallax" &&
              t.inserts[0].state.isNotEmpty() && t.clips.size() == 1 &&
              folder.getChildFile(t.clips[0].file) == take.audio,
          "Spatial version lost its original source or processor");
    host.undo();
    check(host.session.tracks.size() == 1, "One Undo did not remove the new spatial track");
    host.undo(true);
    check(host.session.tracks.size() == 2 && host.session.tracks.back().inserts[0].identifier == "parallax",
          "Redo lost the spatial insert");
    const auto lib = lyria::library(folder);
    check(lib.size() == 1 && lib.front().rejected && audioHash == SHA256(take.audio) &&
              recordHash == SHA256(take.directory.getChildFile("take.json")) &&
              requestHash == SHA256(receipt.path),
          "Placing an alternate changed its original audio, status or request");
    check(host.placeLevelTake(take).wasOk() && host.levelWindow && host.session.tracks.size()==3,
          "The saved take did not open as a new editable level-matching track");
    const auto& added=host.session.tracks.back();
    const auto owner=added.id,id=added.clips[0].id;const auto original=added.clips[0].gain;
    auto updated=original;updated.trimDb=-5.f;
    check(host.arrangement.onClipGainEdit(owner,{{id,original,updated}},ClipGainPhase::preview).wasOk() &&
          host.session.tracks.back().clips[0].gain==original,"A clip gain preview changed the authored source");
    check(host.arrangement.onClipGainEdit(owner,{{id,original,updated}},ClipGainPhase::commit).wasOk(),"Failed to apply clip gain to generated take");
    host.undo();check(host.session.tracks.back().clips[0].gain==original,"One Undo did not restore generated take levels");
    host.undo(true);check(host.session.tracks.back().clips[0].gain==updated,"Redo did not restore generated take levels");
    const auto recovered=lyria::library(folder);
    check(recovered.size()==1 && recovered[0].rejected && audioHash==SHA256(take.audio) && recordHash==SHA256(take.directory.getChildFile("take.json")),
        "A clip gain edit changed a saved generation or its rejection");

}
} // namespace studio
