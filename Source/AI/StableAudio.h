#pragma once

#include "Lyria.h"
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace studio::stableAudio
{
inline constexpr auto model = "stable-audio-3";
inline constexpr auto endpoint = "https://api.stability.ai/v2beta/audio/stable-audio/text-to-audio";
inline constexpr auto audioEndpoint = "https://api.stability.ai/v2beta/audio/stable-audio/audio-to-audio";
inline constexpr double minSeconds = 1., maxSeconds = 380., maxOneShotSeconds = 15.;
inline constexpr double minReferenceSeconds = 6.;
inline constexpr size_t maxRequestBytes = 12'500'000, referenceBodyHeadroom = 64 * 1024;
inline constexpr int maxPromptCharacters = 10000;

struct Preview
{
    juce::String prompt, payloadSHA256, modelName, requestedFormat;
    double seconds = 0.;
    juce::String endpointUrl;
    bool usesAudioReference = false;
};
juce::Result preview(const lyria::Brief&, Preview&, const juce::String& credential = {});
juce::Result preview(const juce::File& project, const lyria::Brief&, Preview&, const juce::String& credential = {});
juce::Result readReceipt(const juce::File& project, const juce::String& requestId, lyria::Brief&, lyria::Receipt&,
                        const juce::String& credential = {});

struct RecoveryItem
{
    juce::String requestId, title, status;
    juce::Time created;
};
std::vector<RecoveryItem> recoverableJobs(const juce::File& project);

enum class HttpMethod { post, get };
struct HttpRequest
{
    HttpMethod method = HttpMethod::get;
    juce::String url, accept, contentType;
    juce::MemoryBlock body;
};
struct HttpResponse
{
    int status = 0;
    juce::StringPairArray headers;
    juce::MemoryBlock body;
};

class Job final : private juce::Thread
{
  public:
    using Completion = std::function<void(juce::Result, lyria::Take)>;
    using Progress = std::function<void(juce::String)>;
    using Transport = std::function<juce::Result(const HttpRequest&, const juce::String& credential,
                                                HttpResponse&, const std::function<bool()>& stop)>;
    explicit Job(Transport = {}, std::chrono::milliseconds pollDelay = std::chrono::seconds(10));
    ~Job() override;
    bool start(const juce::File&, lyria::Brief, juce::String credential, Completion, Progress = {});
    bool resume(const juce::File&, juce::String requestId, juce::String credential, Completion, Progress = {});
    void cancelRequest();
    bool busy() const { return isThreadRunning(); }

  private:
    using Clock = std::chrono::steady_clock;
    struct Exchange
    {
        juce::Result result;
        bool interrupted = false;
    };
    bool launch(const juce::File&, lyria::Brief, juce::String requestId, juce::String credential, Completion, Progress);
    void run() override;
    juce::Result restore(lyria::Receipt&, lyria::Take&, juce::String& remoteId, bool& writeFinal, Clock::time_point deadline);
    juce::Result submit(const HttpRequest&, lyria::Receipt&, juce::String& remoteId, Clock::time_point deadline);
    juce::Result poll(const juce::String& remoteId, lyria::Receipt&, lyria::Take&, Clock::time_point deadline);
    Exchange send(const HttpRequest&, HttpResponse&, Clock::time_point deadline);
    void report(juce::String) const;

    const Transport transport;
    const std::chrono::milliseconds delay;
    juce::File folder;
    lyria::Brief brief;
    juce::String key, recoveryId;
    Completion complete;
    Progress progress;
    std::mutex networkMutex;
    std::condition_variable networkWake;
};
} // namespace studio::stableAudio
