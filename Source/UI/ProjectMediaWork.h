#pragma once
#include "../Engine/ReferenceAudition.h"
#include "../Engine/StereoMonitor.h"
#include "../Model/ProjectMedia.h"
#include "../Model/PublishFile.h"
#include <filesystem>
#include <juce_audio_formats/juce_audio_formats.h>
#include <mutex>

namespace studio::mediaWork
{
enum class Task
{
    audit,
    search,
    restore,
    legacy,
    index,
    report,
    audio,
    reveal
};
struct Job
{
    explicit Job(Task k) : task(k) {}
    Task task;
    std::atomic<bool> cancel{false}, done{false};
    juce::File project, manifest, file;
    juce::String targetPath;
    bool candidate = false;
    std::uint64_t revision = 0;
    juce::Result result = juce::Result::ok();
    std::shared_ptr<projectMedia::Audit> inventory;
    std::vector<projectMedia::Match> matches;
    juce::StringArray restored;
    std::vector<juce::File> searchRoots;
    std::unique_ptr<reference::Player> deck;
    struct Progress
    {
        juce::String text;
        std::int64_t completed = 0, total = 0;
    };
    Progress progress;
    std::mutex lock;
    bool stopped() const noexcept { return cancel.load(std::memory_order_acquire); }
    void update(const juce::String &text, std::int64_t completed, std::int64_t total)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (completed != 0 && completed != total && now - lastUpdate < 50)
            return;
        lastUpdate = now;
        std::lock_guard<std::mutex> protect(lock);
        progress = {text, completed, total};
    }
    Progress readProgress()
    {
        std::lock_guard<std::mutex> protect(lock);
        return progress;
    }

  private:
    std::uint32_t lastUpdate = 0;
};
// Jobs hold their inputs and results. Closing a window never joins a hashing or copying thread.
inline juce::ThreadPool &queue()
{
    static juce::ThreadPool pool(2);
    return pool;
}
inline void submit(const std::shared_ptr<Job> &j, std::function<void(Job &)> action)
{
    queue().addJob(
        [j, action = std::move(action)]
        {
            try
            {
                if (!j->stopped())
                    action(*j);
            }
            catch (const std::exception &e)
            {
                j->result = juce::Result::fail(juce::String::fromUTF8(e.what()));
            }
            catch (...)
            {
                j->result = juce::Result::fail("The media operation could not finish.");
            }
            j->done.store(true, std::memory_order_release);
        });
}
inline projectMedia::Progress meter(Job &j)
{
    return [&j](const juce::String &s, std::int64_t d, std::int64_t n) { j.update(s, d, n); };
}
inline projectMedia::Cancel stop(Job &j)
{
    return [&j] { return j.stopped(); };
}
inline bool audioFile(const juce::String &name)
{
    static const juce::StringArray extensions{"wav", "wave", "aif", "aiff", "flac", "mp3", "ogg", "m4a", "caf"};
    return extensions.contains(name.fromLastOccurrenceOf(".", false, false), true);
}
// Reveal/play only a regular file below the project or an explicitly selected search root.
inline juce::File containedFile(const juce::File &root, const juce::File &item)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    auto base = fs::canonical(fs::u8path(root.getFullPathName().toRawUTF8()), ec);
    if (ec)
        return {};
    auto actual = fs::canonical(fs::u8path(item.getFullPathName().toRawUTF8()), ec);
    if (ec)
        return {};
    auto relative = actual.lexically_relative(base);
    if (relative.empty() || relative == "." || relative.has_root_path() || *relative.begin() == "..")
        return {};
    if (!fs::is_regular_file(actual, ec) || ec)
        return {};
    return juce::File(juce::String::fromUTF8(actual.u8string().c_str()));
}
inline juce::Result prepareAudio(Job &j, const juce::File &f, double rate)
{
    using namespace juce;
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(f));
    if (!reader || !(reader->sampleRate > 0.) || reader->lengthInSamples <= 0 || reader->numChannels < 1 ||
        reader->numChannels > 2)
        return Result::fail("Audition requires a readable mono or stereo audio file.");
    reference::Source info;
    info.file = f;
    info.bytes = f.getSize();
    info.modified = f.getLastModificationTime().toMilliseconds();
    info.channels = int(reader->numChannels);
    info.samples = reader->lengthInSamples;
    info.sampleRate = reader->sampleRate;
    reader.reset();
    if (j.stopped())
        return Result::fail("Audition canceled.");
    String error;
    j.deck = reference::Player::openEncoded(info, rate, {0., double(info.samples) / info.sampleRate, 0., false},
                                            error);
    if (!j.deck)
        return Result::fail(error);
    j.deck->setMonitor(-6.f);
    return Result::ok();
}
inline void retire(std::unique_ptr<reference::Player> old, std::shared_ptr<void> source = {})
{
    if (!old)
        return;
    // Detach on the message thread. Joining the decoder belongs with the other disk work.
    auto held = std::shared_ptr<reference::Player>(std::move(old));
    queue().addJob([held = std::move(held), source = std::move(source)]() mutable {
        held.reset();
        source.reset();
    });
}
class Audition final : private juce::AudioIODeviceCallback
{
  public:
    explicit Audition(juce::AudioDeviceManager &m) : manager(m) {}
    ~Audition() override { stop(); }
    bool start(std::unique_ptr<reference::Player> next, std::shared_ptr<void> source = {})
    {
        stop();
        auto *d = manager.getCurrentAudioDevice();
        if (!next || !d || d->getActiveOutputChannels().isZero() ||
            std::abs(d->getCurrentSampleRate() - next->sampleRate()) > .01)
            return false;
        player = std::move(next);
        sourceLease = std::move(source);
        invalid = false;
        attachMonitorSource(manager, this);
        return true;
    }
    void stop()
    {
        if (player)
        {
            detachMonitorSource(manager, this);
            retire(std::move(player), std::move(sourceLease));
        }
    }
    bool active() const { return bool(player); }
    bool ended() const { return player && (invalid.load() || player->ended() || player->failed()); }
    double position() const { return player ? player->position() : 0.; }

  private:
    juce::AudioDeviceManager &manager;
    std::unique_ptr<reference::Player> player;
    std::shared_ptr<void> sourceLease;
    std::atomic<bool> invalid{false};
    void audioDeviceAboutToStart(juce::AudioIODevice *d) override
    {
        if (!d || !player || std::abs(d->getCurrentSampleRate() - player->sampleRate()) > .01)
            invalid = true;
    }
    void audioDeviceStopped() override { invalid = true; }
    void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *output, int channels,
                                          int frames, const juce::AudioIODeviceCallbackContext &) override
    {
        float *left = nullptr, *right = nullptr;
        for (int i = 0; i < channels; ++i)
            if (output[i])
            {
                juce::FloatVectorOperations::clear(output[i], frames);
                if (!left)
                    left = output[i];
                else if (!right)
                    right = output[i];
            }
        if (left && player && !invalid.load(std::memory_order_relaxed))
            player->render(left, right, frames);
    }
};
} // namespace studio::mediaWork
