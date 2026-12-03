#include "StableAudio.h"
#include "../Model/ProjectMedia.h"
#include <juce_cryptography/juce_cryptography.h>
#include <array>
#include <ctime>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <thread>

namespace studio::stableAudio
{
namespace
{
using namespace juce;

constexpr auto resultEndpoint = "https://api.stability.ai/v2beta/audio/results/";
constexpr size_t maxControlBytes = 64 * 1024, maxAudioBytes = 144 * 1024 * 1024;
constexpr auto cancelled = "Stopped waiting for Stable Audio. An accepted request may still run.";
constexpr auto timedOut = "Stable Audio did not finish within the local time limit. Check the request history before submitting again.";
constexpr auto localTimeLimit = std::chrono::minutes(8);
constexpr int maxRetrievalRetries = 3;

bool validJobId(const String& id)
{
    return id.length() == 64 && id.containsOnly("0123456789abcdefABCDEF");
}

bool validRequestId(const String& id)
{
    return id.length() == 32 && id.containsOnly("0123456789abcdef");
}

bool validKey(const String& key)
{
    if (key.isEmpty() || key.length() > 512)
        return false;
    for (const auto c : key)
        if (c < 33 || c > 126)
            return false;
    return true;
}

class RequestLease
{
  public:
    Result claim(const String& id)
    {
        if (!validRequestId(id)) return Result::fail("The saved generation request ID is invalid.");
        std::lock_guard<std::mutex> lock(mutex);
        if (active.count(id) != 0) return Result::fail("Undercut is already retrieving this Stable Audio job.");
        auto process = std::make_unique<InterProcessLock>("Undercut-stable-audio-" + id);
        if (!process->enter(0))
            return Result::fail("Another Undercut process is already retrieving this Stable Audio job.");
        active.insert(id);
        request = id;
        external = std::move(process);
        return Result::ok();
    }
    ~RequestLease()
    {
        if (!external) return;
        std::lock_guard<std::mutex> lock(mutex);
        external->exit();
        active.erase(request);
    }

  private:
    static inline std::mutex mutex;
    static inline std::set<String> active;
    String request;
    std::unique_ptr<InterProcessLock> external;
};

size_t maxResponseBytes(const HttpRequest& request, int status)
{
    return request.method == HttpMethod::get && status == 200 ? maxAudioBytes : maxControlBytes;
}

String stringField(const var& document, const Identifier& name)
{
    const auto& value = document.getProperty(name, {});
    return value.isString() ? value.toString() : String{};
}

var controlBody(const HttpResponse& response)
{
    if (response.body.getSize() > maxControlBytes) return {};
    return JSON::parse(response.body.toString());
}

String serviceError(const HttpResponse& response, const String& credential)
{
    String reason;
    switch (response.status)
    {
        case 400: reason = "Stable Audio could not accept the request settings."; break;
        case 401: reason = "The Stability AI API key was not accepted."; break;
        case 402: reason = "The Stability AI account has insufficient credits."; break;
        case 403: reason = "Stability AI blocked this request under its content policy."; break;
        case 404: reason = "Stability AI could not find the generation. It may have expired."; break;
        case 413: reason = "The Stable Audio request exceeded the provider's size limit."; break;
        case 422: reason = "Stability AI could not process the submitted description or settings."; break;
        case 429: reason = "Stability AI asked Undercut to slow down. Check the request history before submitting again."; break;
        default: reason = "Stable Audio returned HTTP " + String(response.status) + "."; break;
    }
    const auto data = controlBody(response);
    auto id = stringField(data, "id");
    if (id != credential && (id.length() == 32 || id.length() == 64) &&
        id.containsOnly("0123456789abcdefABCDEF"))
        reason += " Provider reference " + id + ".";
    return reason;
}

bool canRetryRetrieval(int status)
{
    return status == 408 || status == 429 || status == 500 || status == 502 || status == 503 || status == 504;
}

std::optional<std::chrono::milliseconds> retryAfter(const HttpResponse& response)
{
    using namespace std::chrono;
    const auto value = response.headers["Retry-After"].trim();
    if (value.isEmpty()) return {};
    const auto maxDelay = duration_cast<milliseconds>(localTimeLimit);
    if (value.containsOnly("0123456789"))
    {
        // Discard leading zeroes before checking length so overflow cannot become a short delay.
        const auto digits = value.trimCharactersAtStart("0");
        if (digits.length() > 6) return maxDelay;
        return std::min(maxDelay, duration_cast<milliseconds>(seconds(digits.getIntValue())));
    }

    // HTTP's preferred date format is in GMT, independently of the user's locale.
    if (value.length() != 29 || !value.endsWith(" GMT")) return {};
    std::istringstream input(value.toStdString());
    input.imbue(std::locale::classic());
    std::tm parsed{};
    input >> std::get_time(&parsed, "%a, %d %b %Y %H:%M:%S GMT");
    if (input.fail() || input.peek() != std::char_traits<char>::eof()) return {};
    const Time until(parsed.tm_year + 1900, parsed.tm_mon, parsed.tm_mday, parsed.tm_hour,
                     parsed.tm_min, parsed.tm_sec, 0, false);
    return std::clamp(milliseconds(until.toMilliseconds() - Time::currentTimeMillis()), milliseconds(0), maxDelay);
}

Result prepare(const File& project, const lyria::Brief& brief, const String& credential, Preview& output, HttpRequest& request)
{
    if (brief.provider != lyria::GenerationProvider::stableAudio)
        return Result::fail("Choose Stable Audio for this instrument or sample request.");
    const bool oneShot = brief.instrumentSource == lyria::InstrumentSource::oneShot;
    const auto seconds = brief.instrumentPart && !oneShot ? brief.instrumentPart->timing.seconds : double(brief.seconds);
    if (!std::isfinite(seconds) || seconds < minSeconds || seconds > (oneShot ? maxOneShotSeconds : maxSeconds))
        return Result::fail(oneShot ? "Set a one-shot duration from 1 to 15 seconds."
                                    : "Select a Stable Audio duration from 1 to 380 seconds.");
    String approved;
    if (auto result = lyria::prepareSamplePrompt(brief, approved, credential); result.failed()) return result;

    String prompt;
    if (oneShot)
        prompt = "TrackType: SFX\nOne isolated sound for a sampler. Make one clear attack and let the sound decay. "
                 "Leave out additional hits, accompaniment, and voices.\n\n";
    else
        prompt = "TrackType: Instrument\nCreate a repeatable musical loop for one isolated part. "
                 "Make the first downbeat clear, keep a consistent pocket, and avoid a fade in or fade out.\n\n";
    if (brief.audioReference)
        prompt += "Use the attached audio as the reference for this variation.\n\n";
    prompt += approved;
    if (prompt.length() > maxPromptCharacters)
        return Result::fail("Shorten the Stable Audio description and approved guides to 10,000 characters total.");

    const auto format = brief.outputFormat == lyria::OutputFormat::mp3 ? String("mp3") : String("wav");
    const auto duration = String(seconds, 9).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    String strength;
    MemoryBlock reference;
    auto boundaryIdentity = prompt;
    if (brief.audioReference)
    {
        if (project == File{}) return Result::fail("Open the project that contains the reviewed audio reference.");
        if (auto result = lyria::readAudioReference(project, *brief.audioReference, reference); result.failed())
            return result;
        strength = JSON::toString(var(brief.audioReference->strength), true, 17);
        boundaryIdentity += "\n" + brief.audioReference->sha256 + "\n" + strength;
    }
    const auto boundaryHash = SHA256(boundaryIdentity.toRawUTF8(), boundaryIdentity.getNumBytesAsUTF8()).toHexString();
    const auto boundary = "undercut-stable-audio-" + boundaryHash.substring(0, 32);
    if (prompt.contains("--" + boundary))
        return Result::fail("The description contains a reserved form delimiter. Edit the description and try again.");
    String body;
    const auto field = [&](const String& name, const String& value) {
        body << "--" << boundary << "\r\nContent-Disposition: form-data; name=\"" << name
             << "\"\r\n\r\n" << value << "\r\n";
    };
    field("model", model);
    field("prompt", prompt);
    field("duration", duration);
    field("output_format", format);
    MemoryOutputStream multipart;
    if (brief.audioReference)
    {
        const auto delimiter = "--" + boundary;
        const auto* start = static_cast<const char*>(reference.getData());
        const auto* end = start + reference.getSize();
        if (std::search(start, end, delimiter.toRawUTF8(), delimiter.toRawUTF8() + delimiter.getNumBytesAsUTF8()) != end)
            return Result::fail("The reference WAV contains a reserved form delimiter. Render a fresh copy and try again.");
        field("strength", strength);
        body << delimiter << "\r\nContent-Disposition: form-data; name=\"audio\"; filename=\"reference.wav\"\r\n"
             << "Content-Type: audio/wav\r\n\r\n";
        multipart.write(body.toRawUTF8(), body.getNumBytesAsUTF8());
        multipart.write(reference.getData(), reference.getSize());
        multipart.write("\r\n", 2);
    }
    else multipart.write(body.toRawUTF8(), body.getNumBytesAsUTF8());
    const auto close = "--" + boundary + "--\r\n";
    multipart.write(close.toRawUTF8(), close.getNumBytesAsUTF8());
    if (multipart.getDataSize() > maxRequestBytes)
        return Result::fail("The full Stable Audio request exceeds 12.5 MB. Select a shorter reference.");
    auto bytes = multipart.getMemoryBlock();
    const auto url = brief.audioReference ? audioEndpoint : endpoint;
    output = {prompt, SHA256(bytes).toHexString(), "Stable Audio 3.0", format.toUpperCase(), seconds, url,
              brief.audioReference.has_value()};
    request = {HttpMethod::post, url, "audio/*", "multipart/form-data; boundary=" + boundary, std::move(bytes)};
    return Result::ok();
}

void recordCompletionHeaders(lyria::Receipt& receipt, const HttpResponse& response)
{
    auto* record = receipt.record.getDynamicObject();
    if (!record) return;
    const auto seed = response.headers["seed"].trim();
    if (seed.isNotEmpty() && seed.length() <= 10 && seed.containsOnly("0123456789") &&
        seed.getLargeIntValue() <= 4294967294LL)
        record->setProperty("serviceSeed", seed.getLargeIntValue());
    const auto finish = response.headers["finish-reason"].trim().toUpperCase();
    if (finish.isNotEmpty() && finish.length() <= 40 && finish.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZ_"))
        record->setProperty("serviceFinishReason", finish);
}
} // namespace

juce::Result preview(const lyria::Brief& brief, Preview& output, const juce::String& credential)
{
    return preview({}, brief, output, credential);
}

juce::Result preview(const juce::File& project, const lyria::Brief& brief, Preview& output, const juce::String& credential)
{
    HttpRequest request;
    return prepare(project, brief, credential, output, request);
}

juce::Result readReceipt(const File& project, const String& requestId, lyria::Brief& brief, lyria::Receipt& receipt,
                        const String& credential)
{
    return lyria::readProviderReceipt(project, requestId, model, endpoint, brief, receipt, credential, audioEndpoint);
}

std::vector<RecoveryItem> recoverableJobs(const File& project)
{
    std::vector<RecoveryItem> jobs;
    File directory;
    if (projectMedia::resolvePath(project, "Sources/Generations/Requests", directory).failed()) return jobs;
    for (const auto& path : directory.findChildFiles(File::findFiles, false, "*.json"))
    {
        const auto requestId = path.getFileNameWithoutExtension();
        lyria::Receipt receipt;
        lyria::Brief brief;
        if (readReceipt(project, requestId, brief, receipt).failed()) continue;
        const auto status = stringField(receipt.record, "status");
        if (status != "completed")
            jobs.push_back({requestId, brief.title, status, Time::fromISO8601(stringField(receipt.record, "created"))});
    }
    std::sort(jobs.begin(), jobs.end(), [](const auto& a, const auto& b) {
        return a.created != b.created ? a.created > b.created : a.requestId > b.requestId;
    });
    return jobs;
}

Job::Job(Transport injected, std::chrono::milliseconds pollDelay)
    : Thread("Stable Audio generation"), transport(std::move(injected)), delay(std::max(std::chrono::milliseconds(0), pollDelay))
{
}

Job::~Job()
{
    cancelRequest();
    waitForThreadToExit(-1);
}

bool Job::start(const File& project, lyria::Brief input, String credential, Completion callback, Progress onProgress)
{
    return launch(project, std::move(input), {}, std::move(credential), std::move(callback), std::move(onProgress));
}

bool Job::resume(const File& project, String requestId, String credential, Completion callback, Progress onProgress)
{
    if (requestId.isEmpty()) return false;
    return launch(project, {}, std::move(requestId), std::move(credential), std::move(callback), std::move(onProgress));
}

bool Job::launch(const File& project, lyria::Brief input, String requestId, String credential,
                 Completion callback, Progress onProgress)
{
    if (isThreadRunning() || !callback) return false;
    folder = project;
    brief = std::move(input);
    recoveryId = std::move(requestId);
    key = std::move(credential);
    complete = std::move(callback);
    progress = std::move(onProgress);
    if (startThread()) return true;
    key.clear();
    complete = {};
    progress = {};
    return false;
}

void Job::cancelRequest()
{
    {
        std::lock_guard<std::mutex> lock(networkMutex);
        signalThreadShouldExit();
    }
    networkWake.notify_all();
}

void Job::report(String text) const
{
    if (progress)
        MessageManager::callAsync([notify = progress, message = std::move(text)] { notify(message); });
}

Job::Exchange Job::send(const HttpRequest& request, HttpResponse& response, Clock::time_point deadline)
{
    if (threadShouldExit()) return {Result::fail(cancelled)};
    if (Clock::now() >= deadline) return {Result::fail(timedOut)};
    const bool post = request.method == HttpMethod::post;
    const auto interrupted = [&] {
        return Exchange{Result::fail(post ? "Undercut could not confirm submission to Stability AI. Check it before submitting again."
                                          : "The Stable Audio download was interrupted."), true};
    };
    if (transport)
    {
        const auto stop = [&] { return threadShouldExit() || Clock::now() >= deadline; };
        auto result = transport(request, key, response, stop);
        if (threadShouldExit()) return {Result::fail(cancelled)};
        if (Clock::now() >= deadline) return {Result::fail(timedOut)};
        if (response.body.getSize() > maxResponseBytes(request, response.status))
            return {Result::fail("The Stable Audio reply exceeded the supported size.")};
        if (result.wasOk() && response.status <= 0) return interrupted();
        return {result, result.failed()};
    }
    auto url = URL(request.url);
    if (post) url = url.withPOSTData(request.body);
    auto stream = std::make_unique<WebInputStream>(url, post);
    auto headers = "Authorization: Bearer " + key + "\r\nAccept: " + request.accept + "\r\nAccept-Encoding: identity\r\n";
    if (post) headers += "Content-Type: " + request.contentType + "\r\n";
    stream->withCustomRequestCommand(post ? "POST" : "GET").withExtraHeaders(headers)
        .withConnectionTimeout(30000).withNumRedirectsToFollow(0);

    // The connection timeout applies to each I/O operation. Bound the whole
    // transfer and cancel from this watchdog so the editor stays responsive.
    const auto transferDeadline = std::min(deadline, Clock::now() + std::chrono::minutes(2));
    bool finished = false;
    std::thread watchdog([&] {
        std::unique_lock<std::mutex> lock(networkMutex);
        networkWake.wait_until(lock, transferDeadline, [&] { return finished || threadShouldExit(); });
        if (finished) return;
        lock.unlock();
        stream->cancel();
    });
    ScopeGuard join{[&] {
        {
            std::lock_guard<std::mutex> lock(networkMutex);
            finished = true;
        }
        networkWake.notify_all();
        watchdog.join();
    }};
    if (threadShouldExit()) return {Result::fail(cancelled)};
    const bool connected = stream->connect(nullptr);
    response.status = stream->getStatusCode();
    if (threadShouldExit()) return {Result::fail(cancelled)};
    if (Clock::now() >= deadline) return {Result::fail(timedOut)};
    if (response.status <= 0) return interrupted();
    response.headers = stream->getResponseHeaders();
    if (!connected)
        return response.status < 300 ? interrupted() : Exchange{Result::ok()};
    const auto maximum = maxResponseBytes(request, response.status);
    const auto encoding = response.headers["content-encoding"].trim();
    const auto expected = encoding.isEmpty() || encoding.equalsIgnoreCase("identity") ? stream->getTotalLength() : -1;
    if (expected > int64(maximum)) return {Result::fail("The Stable Audio reply exceeded the supported size.")};
    std::array<char, 64 * 1024> buffer{};
    while (!threadShouldExit() && Clock::now() < transferDeadline)
    {
        const auto count = stream->read(buffer.data(), int(buffer.size()));
        if (count <= 0) break;
        if (response.body.getSize() + size_t(count) > maximum)
            return {Result::fail("The Stable Audio reply exceeded the supported size.")};
        response.body.append(buffer.data(), size_t(count));
    }
    if (threadShouldExit()) return {Result::fail(cancelled)};
    if (Clock::now() >= deadline) return {Result::fail(timedOut)};
    if (Clock::now() >= transferDeadline || stream->isError() ||
        (expected >= 0 && response.body.getSize() != size_t(expected)))
        return interrupted();
    return {Result::ok()};
}

Result Job::submit(const HttpRequest& submission, lyria::Receipt& receipt, String& remoteId, Clock::time_point deadline)
{
    HttpResponse accepted;
    auto submitted = send(submission, accepted, deadline);
    if (accepted.status == 202)
    {
        const auto id = stringField(controlBody(accepted), "id");
        if (validJobId(id) && id != key)
        {
            remoteId = id;
            if (auto saved = lyria::rememberProviderJob(receipt, remoteId); saved.failed()) return saved;
        }
    }
    if (submitted.result.failed()) return submitted.result;
    if (accepted.status != 202) return Result::fail(serviceError(accepted, key));
    if (remoteId.isEmpty())
        return Result::fail("Stability AI accepted the request without a usable generation ID. Check the provider before submitting again.");
    if (threadShouldExit()) return Result::fail(cancelled);
    report("Stable Audio accepted the request. Waiting for the generated audio...");
    return Result::ok();
}

Result Job::poll(const String& remoteId, lyria::Receipt& receipt, lyria::Take& take, Clock::time_point deadline)
{
    using namespace std::chrono;
    const HttpRequest poll{HttpMethod::get, resultEndpoint + remoteId, "audio/*", {}, {}};
    int retries = 0;
    while (!threadShouldExit() && Clock::now() < deadline)
    {
        HttpResponse result;
        const auto exchange = send(poll, result, deadline);
        if (exchange.result.failed() && !exchange.interrupted) return exchange.result;
        if (exchange.result.wasOk() && result.status == 200)
        {
            if (result.headers["finish-reason"].trim().equalsIgnoreCase("CONTENT_FILTERED"))
                return Result::fail("Stability AI filtered the generated audio under its content policy.");
            const auto mime = result.headers["content-type"].upToFirstOccurrenceOf(";", false, false).trim().toLowerCase();
            if (threadShouldExit()) return Result::fail(cancelled);
            recordCompletionHeaders(receipt, result);
            return lyria::receiveProviderAudio(folder, brief, result.body, mime, remoteId, take, receipt);
        }
        auto pause = delay;
        const auto hint = retryAfter(result);
        if (exchange.result.wasOk() && result.status == 202)
        {
            // A normal in-progress reply ends the current sequence of connection failures.
            if (retries != 0) report("Stable Audio is still working on the accepted request.");
            retries = 0;
        }
        else
        {
            if (!canRetryRetrieval(result.status) &&
                !(exchange.interrupted && (result.status <= 0 || result.status == 200 || result.status == 202)))
                return Result::fail(serviceError(result, key));
            if (retries == maxRetrievalRetries)
            {
                const auto reason = exchange.result.failed() ? exchange.result.getErrorMessage() : serviceError(result, key);
                return Result::fail(reason + " Use Recover take to check the accepted request again.");
            }
            const auto ceiling = duration_cast<milliseconds>(seconds(60));
            pause = std::min(ceiling, std::min(delay, ceiling) * (1 << retries++));
            if (result.status == 429 && !hint) pause = ceiling;
            report(result.status == 429 ? "Stability AI paused retrieval. Waiting before checking the same request..."
                                        : "Stable Audio retrieval was interrupted. Checking the same request again...");
        }
        if (hint) pause = std::max(pause, *hint);
        std::unique_lock<std::mutex> lock(networkMutex);
        networkWake.wait_until(lock, std::min(deadline, Clock::now() + pause), [&] { return threadShouldExit(); });
    }
    return Result::fail(threadShouldExit() ? cancelled : timedOut);
}

Result Job::restore(lyria::Receipt& receipt, lyria::Take& take, String& remoteId, bool& writeFinal, Clock::time_point deadline)
{
    if (auto loaded = readReceipt(folder, recoveryId, brief, receipt, key); loaded.failed())
        return loaded;
    remoteId = stringField(receipt.record, "remoteJobId");
    bool found = false;
    if (auto local = lyria::recoverProviderTake(folder, receipt, take, found); local.failed()) return local;
    if (found)
    {
        writeFinal = stringField(receipt.record, "status") != "completed";
        return Result::ok();
    }
    if (!validKey(key) || key == remoteId)
        return Result::fail("Enter the Stability AI API key used for the saved request.");
    auto* active = receipt.record.getDynamicObject();
    active->setProperty("status", "submitted");
    for (const auto* field : {"takeIds", "audioDeliveries", "outputErrors", "recoverableSources"})
        active->removeProperty(field);
    writeFinal = true;
    report("Retrieving the saved Stable Audio job...");
    return poll(remoteId, receipt, take, deadline);
}

void Job::run()
{
    lyria::Take take;
    lyria::Receipt receipt;
    RequestLease lease;
    String remoteId;
    bool writeFinal = false;
    auto result = Result::ok();
    try
    {
        const auto deadline = Clock::now() + localTimeLimit;
        if (threadShouldExit()) result = Result::fail(cancelled);
        else if (recoveryId.isNotEmpty())
        {
            result = lease.claim(recoveryId);
            if (result.wasOk())
                result = restore(receipt, take, remoteId, writeFinal, deadline);
        }
        else if (!validKey(key)) result = Result::fail("Enter a valid Stability AI API key.");
        else
        {
            Preview prepared;
            HttpRequest request;
            result = prepare(folder, brief, key, prepared, request);
            if (result.wasOk())
                result = lyria::beginProviderReceipt(folder, brief, {model, prepared.endpointUrl, prepared.prompt, prepared.payloadSHA256},
                                                     receipt, key);
            if (result.wasOk())
            {
                writeFinal = true;
                result = lease.claim(stringField(receipt.record, "id"));
            }
            if (result.wasOk()) result = submit(request, receipt, remoteId, deadline);
            request.body.reset();
            if (result.wasOk()) result = poll(remoteId, receipt, take, deadline);
        }
    }
    catch (const std::exception&)
    {
        result = Result::fail("The Stable Audio request could not be processed on this computer.");
    }
    if (writeFinal)
    {
        const auto status = result.wasOk() ? "completed" : result.getErrorMessage() == cancelled ? "cancelled" : "failed";
        if (auto saved = lyria::finishReceipt(receipt, status, result.getErrorMessage(), result.wasOk() ? &take : nullptr, remoteId);
            saved.failed())
            result = Result::fail(saved.getErrorMessage() +
                (take.audio.existsAsFile() ? " The generated audio is saved in the project." : String{}));
    }
    key.clear();
    progress = {};
    MessageManager::callAsync([done = std::move(complete), result, item = std::move(take)]() mutable {
        done(result, std::move(item));
    });
}
} // namespace studio::stableAudio
