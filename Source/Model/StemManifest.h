#pragma once

#include <juce_core/juce_core.h>
#include <juce_cryptography/juce_cryptography.h>
#include <functional>

namespace studio::stemManifest
{
inline constexpr auto identityVersion = "audioIdentityVersion";

struct AudioIdentity
{
    juce::String checksum;
    juce::int64 bytes = 0;
};

inline bool readVersion(const juce::var& document, bool& hasIdentities)
{
    hasIdentities = document.hasProperty(identityVersion);
    const auto version = document[identityVersion];
    return !hasIdentities || (version.isInt() && int(version) == 1);
}

inline bool readIdentity(const juce::var& document, AudioIdentity& result)
{
    const auto hash = document["sha256"], bytes = document["bytes"];
    const auto checksum = hash.toString();
    if (!hash.isString() || checksum.length() != 64 || !checksum.containsOnly("0123456789abcdef") ||
        (!bytes.isInt() && !bytes.isInt64()) || juce::int64(bytes) <= 44)
        return false;
    result = {checksum, juce::int64(bytes)};
    return true;
}

inline void writeIdentity(juce::DynamicObject& document, const AudioIdentity& identity)
{
    document.setProperty("sha256", identity.checksum);
    document.setProperty("bytes", identity.bytes);
}

inline juce::Result fingerprint(const juce::File& file, AudioIdentity& identity,
                                const std::function<bool()>& cancel = {})
{
    using namespace juce;
    const auto bytes = file.getSize();
    const auto modified = file.getLastModificationTime();
    const auto fileId = file.getFileIdentifier();
    if (!file.existsAsFile() || file.isSymbolicLink() || bytes <= 44)
        return Result::fail("Cannot read stem audio for its checksum: " + file.getFileName());

    // JUCE's SHA-256 stream reader asks for 64 bytes at a time. Buffer the file reads and
    // check cancellation on refills so large deliveries do not stall import or export shutdown.
    struct CancellableInput final : InputStream
    {
        CancellableInput(const File& source, const std::function<bool()>& shouldCancel) : file(source), cancel(shouldCancel) {}
        int64 getTotalLength() override { return file.getTotalLength(); }
        int64 getPosition() override { return file.getPosition(); }
        bool setPosition(int64 at) override { return file.setPosition(at); }
        bool isExhausted() override { return interrupted || file.isExhausted(); }
        int read(void* data, int count) override
        {
            if (cancel && cancel()) { interrupted = true; return 0; }
            return file.read(data, count);
        }
        FileInputStream file;
        const std::function<bool()>& cancel;
        bool interrupted = false;
    } input(file, cancel);
    if (!input.file.openedOk())
        return Result::fail("Cannot read stem audio for its checksum: " + file.getFileName());
    BufferedInputStream buffered(&input, 65536, false);
    const auto sha = SHA256(buffered, bytes).toHexString();
    if (input.interrupted || (cancel && cancel())) return Result::fail("Stem checksum canceled.");
    if (buffered.getPosition() != bytes || file.getSize() != bytes || file.getFileIdentifier() != fileId ||
        file.getLastModificationTime() != modified || file.isSymbolicLink())
        return Result::fail("Stem audio changed while checking its checksum: " + file.getFileName());
    identity = {sha, bytes};
    return Result::ok();
}
} // namespace studio::stemManifest
