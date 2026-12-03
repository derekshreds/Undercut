#include "../Source/Engine/ClipLevels.h"
#include "../Source/Engine/ReferenceAudition.h"
#include "../Source/Model/ClipGain.h"
#include "../Source/Model/Conductor.h"
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
void check(bool v, const char *text)
{
    if (!v)
        throw std::runtime_error(text);
}
void success(Result r)
{
    if (r.failed())
        throw std::runtime_error(r.getErrorMessage().toStdString());
}
} // namespace
void checkClipLevels()
{
    using namespace juce;
    const File folder =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Undercut-levels-" + Uuid().toString());
    struct Cleanup
    {
        File f;
        ~Cleanup()
        {
            f.deleteRecursively();
        }
    } clean{folder};
    Session s;
    s.folder = folder;
    s.bpm = 120;
    s.bars = 7;
    s.renderRate = 48000;
    success(createLayout(folder));
    auto track = makeTrack("audio", "Original", 0);
    Clip clip;
    clip.name = "Changing tone";
    clip.beat = 7;
    clip.length = 12;
    clip.file = "Sources/Audio/Tone.wav";
    auto source = folder.getChildFile(clip.file);
    std::unique_ptr<OutputStream> stream = source.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
    AudioBuffer<float> block(2, 512);
    for (int pos = 0; pos < 288000; pos += 512)
    {
        const int n = std::min(512, 288000 - pos);
        for (int i = 0; i < n; ++i)
        {
            float x = float(std::sin((pos + i) * MathConstants<double>::twoPi * 1000 / 48000.));
            x *= pos < 144000 ? .035f : .28f;
            block.setSample(0, i, x);
            block.setSample(1, i, -.72f * x);
        }
        check(writer && writer->writeFromAudioSampleBuffer(block, 0, n), "Cannot write level fixture");
    }
    writer.reset();
    track.clips = {clip};
    s.tracks = {track};
    auto root = folder.getChildFile("Comparisons/Clip levels");
    clipLevels::Options o;
    o.target = -23;
    o.ceiling = -1;
    clipLevels::ResultData first;
    success(clipLevels::plan(s, 0, 0, o, root.getChildFile("Fixed"), first));
    check(std::abs(first.after.loudness.integrated + 23) < .12 && !first.peakConstrained,
          "Static loudness match missed target");
    auto sourceInfo=[](const RenderReport& r){reference::Source f;f.file=r.file;f.channels=r.channels;f.samples=r.frames;f.sampleRate=r.sampleRate;
        f.modified=r.modifiedMillis;f.bytes=r.fileBytes;return f;};
    String why;
    auto deck=reference::Player::openEncodedPair(sourceInfo(first.before),sourceInfo(first.after),48000.,{0,first.after.duration,0,false},0,why);
    check(bool(deck),"Could not start paired file preview");
    const auto deadline=Time::getMillisecondCounterHiRes()+3000.;
    while(!deck->buffered() && !deck->failed() && Time::getMillisecondCounterHiRes()<deadline)Thread::sleep(1);
    check(deck->buffered(),"Before/after preview failed to buffer");
    AudioFormatManager formats;formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> expected(formats.createReaderFor(first.after.file));check(bool(expected),"No proposed render");
    AudioBuffer<float> referenceAudio(2,128),actual(2,128);
    for(int i=0;i<32;++i){if(i==12)deck->select(1);deck->render(actual.getWritePointer(0),actual.getWritePointer(1),128);}
    check(expected->read(&referenceAudio,0,128,31*128,true,true),"Cannot read comparison frames");
    for(int ch=0;ch<2;++ch)for(int i=0;i<128;++i)check(std::abs(referenceAudio.getSample(ch,i)-actual.getSample(ch,i))<2.e-7,"A/B moved the playhead or automatically scaled the printed level");
    deck.reset();
    ClipGain restored;
    success(clipLevels::restore(s, 0, 0, first.folder.getChildFile("Levels.json"), restored));
    check(restored == first.proposed, "Retained level edit changed on restore");
    o.target = -6;
    o.ceiling = -16;
    clipLevels::ResultData limited;
    success(clipLevels::plan(s, 0, 0, o, root.getChildFile("Ceiling"), limited));
    check(limited.peakConstrained && std::abs(limited.after.truePeakDbTP[0] + 16) < .02,
          "True-peak bound did not constrain match");
    o.method = clipLevels::Method::ride;
    o.target = -20;
    o.ceiling = -1;
    o.ride.depth = 100;
    o.ride.speedMs = 250;
    auto &c = s.tracks[0].clips[0];
    success(clipGain::setNode(c, -1, 0, 0, GainInterpolation::linearDb, false, ConductorMap(s)));
    success(clipGain::setNode(c, -1, 5, -1.5f, GainInterpolation::smooth, false, ConductorMap(s)));
    const auto manual = c.gain.nodes;
    clipLevels::ResultData ride;
    success(clipLevels::plan(s, 0, 0, o, root.getChildFile("Ride"), ride));
    check(ride.ridePoints > 2 && ride.ridePoints < 350 && ride.proposed.nodes == manual,
          "Ride overwrote hand edits or failed to simplify");
    check(clipLevels::restore(s, 0, 0, first.folder.getChildFile("Levels.json"), restored).failed(),
          "Stale source accepted a prior level plan");
}
} // namespace studio
