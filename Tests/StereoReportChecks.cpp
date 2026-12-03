#include "../Source/Engine/RenderAnalysis.h"
#include "../Source/Engine/ReferenceAudition.h"
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}
} // namespace
void checkStereoReport()
{
    using namespace juce;
    constexpr int rate = 48000, frames = rate * 4 + 73;
    AudioBuffer<float> pcm(2, frames);
    for (int i = 0; i < frames; ++i)
    {
        double a = .24 * std::sin(MathConstants<double>::twoPi * 70 * i / rate);
        double b = .43 * std::sin(MathConstants<double>::twoPi * 3700 * i / rate);
        // A symmetric upper signal conceals two seconds of inverted bass in the broadband correlation.
        pcm.setSample(0, i, float(a + b));
        pcm.setSample(1, i, float((i >= rate && i < 3 * rate ? -a : a) + b));
    }
    auto temp =
        File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("Undercut stereo report", ".wav");
    struct Remove
    {
        File file;
        ~Remove()
        {
            file.deleteFile();
        }
    } cleanup{temp};
    std::unique_ptr<OutputStream> stream = temp.createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    require(writer && writer->writeFromAudioSampleBuffer(pcm, 0, frames),
            "Could not prepare stereo measurement fixture.");
    writer.reset();
    RenderReport r;
    require(analyseRender(temp, r).wasOk() && r.stereoImage.has_value(), "Missing encoded stereo analysis.");
    auto &field = *r.stereoImage;
    require(field.count == 1 && field.passages.size() == 1, "Wrong number of mono-loss ranges.");
    const auto &span = field.passages.front();
    require(span.bass && span.start == rate && span.end == 3 * rate && span.energy.foldLossDb() > 20,
            "Bass mono loss time or severity mismatch.");
    require(field.total[0].correlation() > .6 && field.total[0].foldLossDb() < 1.,
            "Broadband result disagrees with the music.");
    const auto data = JSON::parse(JSON::toString(r.stereoMeasurement()));
    require(data["frames"].toString().getLargeIntValue() == frames &&
                data["passages"][0]["startFrame"].toString().getLargeIntValue() == rate,
            "Stereo measurement lost frame precision.");
    reference::Source source;
    source.file = temp;
    source.sampleRate = r.sampleRate;
    source.channels = r.channels;
    source.samples = r.frames;
    source.bytes = r.fileBytes;
    source.modified = r.modifiedMillis;
    String issue;
    auto deck = reference::Player::openEncoded(source, rate, {1.2, 1.4, 1.2, true}, issue);
    require(deck != nullptr, "Could not stream the encoded passage.");
    const auto limit = Time::getMillisecondCounterHiRes() + 3000;
    while (!deck->buffered() && Time::getMillisecondCounterHiRes() < limit)
        Thread::sleep(2);
    require(deck->buffered(), "Encoded loop never buffered.");
    std::array<float, 128> left{}, right{};
    double last = deck->position();
    int wraps = 0;
    float loudest = 0;
    for (int i = 0; i < 240; ++i)
    {
        deck->render(left.data(), right.data(), 128);
        const auto at = deck->position();
        if (at < last - .05)
            ++wraps;
        last = at;
        for (float v : left)
            loudest = std::max(loudest, std::abs(v));
        if (i % 6 == 0)
            Thread::sleep(1);
    }
    require(wraps >= 2 && !deck->failed() && !deck->ended() && loudest > .52f,
            "Looped file lost a boundary or its original level.");
    source.bytes++;
    require(!reference::Player::openEncoded(source, rate, {0, 1, 0, false}, issue),
            "Changed file opened with a stale report.");
    // A click shorter than a device buffer can still be looped and switched without starving the queue.
    const auto clickFile = temp.getSiblingFile(temp.getFileNameWithoutExtension() + " click.wav");
    Remove clickCleanup{clickFile};
    std::unique_ptr<OutputStream> clickStream = clickFile.createOutputStream();
    auto clickWriter = WavAudioFormat().createWriterFor(
        clickStream,
        AudioFormatWriterOptions().withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    AudioBuffer<float> click(2, 16);
    for (int i = 0; i < 16; ++i)
    {
        click.setSample(0, i, .75f);
        click.setSample(1, i, -.75f);
    }
    require(clickWriter && clickWriter->writeFromAudioSampleBuffer(click, 0, 16),
            "Cannot write short loop fixture.");
    clickWriter.reset();
    source.file = clickFile;
    source.bytes = clickFile.getSize();
    source.modified = clickFile.getLastModificationTime().toMilliseconds();
    source.samples = 16;
    deck = reference::Player::openEncoded(source, rate, {0, 16. / rate, 0, true}, issue);
    require(bool(deck), "Cannot loop a short encoded file.");
    const auto deadline = Time::getMillisecondCounterHiRes() + 3000;
    while (!deck->buffered() && Time::getMillisecondCounterHiRes() < deadline)
        Thread::sleep(1);
    require(deck->buffered(), "Short loop could not fill the playback queue.");
    for (int i = 0; i < 12; ++i)
        deck->render(left.data(), right.data(), 128);
    require(deck->position() < 16. / rate && !deck->ended() && !deck->failed() &&
                *std::max_element(left.begin(), left.end()) > .60f,
            "Short file loop lost its signal or file position.");
    deck.reset();
    stereo::Energy identical, opposed, one, silent;
    identical.add(.75, .75);
    opposed.add(.75, -.75);
    one.add(0, .75);
    silent.add(0, 0);
    require(identical.correlation() == 1 && identical.foldLossDb() == 0 && opposed.correlation() == -1 &&
                std::isinf(opposed.foldLossDb()),
            "Sum/difference reference values failed.");
    require(std::abs(one.foldLossDb() - 3.0102999566) < 1.e-8 && !std::isfinite(one.correlation()) &&
                !std::isfinite(silent.foldLossDb()),
            "Silent or one-sided measurement is misleading.");
    stereo::Accumulator fragmented(rate);
    for (int i = 0; i < frames; i += 193)
        fragmented.push(pcm.getReadPointer(0, i), pcm.getReadPointer(1, i), std::min(193, frames - i));
    const auto result = fragmented.finish();
    require(result.passages.size() == 1 && result.passages[0].start == span.start &&
                std::abs(result.total[0].foldLossDb() - field.total[0].foldLossDb()) < .00001,
            "Stereo analysis depends on reader chunk size.");
    stereo::Accumulator many(48000);
    std::array<float, 4800> a, b;
    a.fill(.1f);
    for (int n = 0; n < 42; ++n)
    {
        b.fill(n % 2 ? .1f : -.1f);
        many.push(a.data(), b.data(), int(a.size()));
    }
    const auto capped = many.finish();
    require(capped.count > 16 && capped.passages.size() == 16,
            "Long stereo reports must retain a bounded selection and total count.");
}
} // namespace studio
