#include "KeyStore.h"
#if JUCE_MAC
#include <Security/Security.h>
#elif JUCE_WINDOWS
#include <windows.h>
#include <wincred.h>
#elif JUCE_LINUX && defined(UNDERCUT_HAS_LIBSECRET)
#include <libsecret/secret.h>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#endif

namespace studio::lyria
{
#if JUCE_MAC
namespace
{
CFMutableDictionaryRef query(GenerationProvider provider)
{
    const auto stable = provider == GenerationProvider::stableAudio;
    const auto service = stable ? CFSTR("audio.undercut.stableaudio") : CFSTR("audio.undercut.lyria");
    auto q = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, service);
    CFDictionarySetValue(q, kSecAttrAccount, stable ? CFSTR("Stability AI") : CFSTR("Google AI Studio"));
    return q;
}
}

juce::String recalledKey(GenerationProvider provider)
{
    if (provider == GenerationProvider::localAudio) return {};
    auto q = query(provider);
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFTypeRef value = nullptr;
    const auto status = SecItemCopyMatching(q, &value);
    CFRelease(q);
    if (status != errSecSuccess || !value) return {};
    auto data = static_cast<CFDataRef>(value);
    auto key = juce::String::fromUTF8(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                                      static_cast<int>(CFDataGetLength(data)));
    CFRelease(value);
    return key;
}
juce::Result rememberKey(const juce::String& key, GenerationProvider provider)
{
    if (provider == GenerationProvider::localAudio) return juce::Result::fail("Imported audio uses no API key.");
    auto q = query(provider);
    auto data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(key.toRawUTF8()),
                             static_cast<CFIndex>(key.getNumBytesAsUTF8()));
    auto attributes = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(attributes, kSecValueData, data);
    auto status = SecItemUpdate(q, attributes);
    if (status == errSecItemNotFound)
    {
        CFDictionarySetValue(q, kSecValueData, data);
        status = SecItemAdd(q, nullptr);
    }
    CFRelease(attributes);
    CFRelease(data);
    CFRelease(q);
    return status == errSecSuccess ? juce::Result::ok() : juce::Result::fail("Keychain could not save the key.");
}
juce::Result forgetKey(GenerationProvider provider)
{
    if (provider == GenerationProvider::localAudio) return juce::Result::ok();
    auto q = query(provider);
    auto status = SecItemDelete(q);
    CFRelease(q);
    return status == errSecSuccess || status == errSecItemNotFound
               ? juce::Result::ok() : juce::Result::fail("Keychain could not remove the key.");
}

#elif JUCE_WINDOWS
namespace
{
constexpr wchar_t target[] = L"Undercut/Google AI Studio";
constexpr wchar_t stableTarget[] = L"Undercut/Stability AI";
}

juce::String recalledKey(GenerationProvider provider)
{
    if (provider == GenerationProvider::localAudio) return {};
    const auto name = provider == GenerationProvider::stableAudio ? stableTarget : target;
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(name, CRED_TYPE_GENERIC, 0, &credential)) return {};
    auto value = juce::String::fromUTF8(reinterpret_cast<const char*>(credential->CredentialBlob),
                                        static_cast<int>(credential->CredentialBlobSize));
    CredFree(credential);
    return value;
}
juce::Result rememberKey(const juce::String& key, GenerationProvider provider)
{
    if (provider == GenerationProvider::localAudio) return juce::Result::fail("Imported audio uses no API key.");
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t*>(provider == GenerationProvider::stableAudio ? stableTarget : target);
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.CredentialBlobSize = static_cast<DWORD>(key.getNumBytesAsUTF8());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(key.toRawUTF8()));
    return CredWriteW(&credential, 0) ? juce::Result::ok()
                                     : juce::Result::fail("Credential Manager could not save the key.");
}
juce::Result forgetKey(GenerationProvider provider)
{
    if (provider == GenerationProvider::localAudio) return juce::Result::ok();
    return CredDeleteW(provider == GenerationProvider::stableAudio ? stableTarget : target, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND
               ? juce::Result::ok() : juce::Result::fail("Credential Manager could not remove the key.");
}
#elif JUCE_LINUX && defined(UNDERCUT_HAS_LIBSECRET)
namespace
{
const SecretSchema schema {
    "audio.undercut.provider-key", SECRET_SCHEMA_NONE,
    {{"provider", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}}
};

const char* providerName(GenerationProvider provider)
{
    switch (provider)
    {
        case GenerationProvider::lyria: return "google-ai-studio";
        case GenerationProvider::stableAudio: return "stability-ai";
        case GenerationProvider::localAudio: return nullptr;
    }
    return nullptr;
}

class SecretRequest
{
public:
    SecretRequest()
    {
        try
        {
            timer = std::thread([this] {
                std::unique_lock<std::mutex> lock(mutex);
                if (!wake.wait_for(lock, std::chrono::seconds(15), [&] { return finished; }))
                {
                    lock.unlock();
                    g_cancellable_cancel(cancel);
                }
            });
        }
        catch (const std::system_error&)
        {
            g_cancellable_cancel(cancel);
        }
    }

    ~SecretRequest()
    {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            finished = true;
        }
        wake.notify_all();
        if (timer.joinable()) timer.join();
        g_clear_error(&error);
        g_object_unref(cancel);
    }

    GCancellable* const cancel = g_cancellable_new();
    GError* error = nullptr;

private:
    std::mutex mutex;
    std::condition_variable wake;
    bool finished = false;
    std::thread timer;
};
}

juce::String recalledKey(GenerationProvider provider)
{
    const auto* name = providerName(provider);
    if (name == nullptr) return {};
    SecretRequest request;
    auto* saved = secret_password_lookup_sync(&schema, request.cancel, &request.error, "provider", name, nullptr);
    const std::unique_ptr<gchar, decltype(&secret_password_free)> key(saved, &secret_password_free);
    return key ? juce::String::fromUTF8(key.get()) : juce::String{};
}

juce::Result rememberKey(const juce::String& key, GenerationProvider provider)
{
    const auto* name = providerName(provider);
    if (name == nullptr) return juce::Result::fail("Imported audio uses no API key.");
    if (key.isEmpty()) return juce::Result::fail("Enter a provider key first.");
    SecretRequest request;
    const auto* label = provider == GenerationProvider::stableAudio ? "Undercut — Stability AI" : "Undercut — Google AI Studio";
    const bool saved = secret_password_store_sync(&schema, SECRET_COLLECTION_DEFAULT, label, key.toRawUTF8(),
                                                   request.cancel, &request.error, "provider", name, nullptr);
    return saved ? juce::Result::ok() : juce::Result::fail("The desktop keyring could not save the key.");
}

juce::Result forgetKey(GenerationProvider provider)
{
    const auto* name = providerName(provider);
    if (name == nullptr) return juce::Result::ok();
    SecretRequest request;
    secret_password_clear_sync(&schema, request.cancel, &request.error, "provider", name, nullptr);
    if (request.error != nullptr)
        return juce::Result::fail("The desktop keyring could not remove the saved key.");

    // Clear only removes unlocked items. Verify absence without unlocking or reading any secret.
    auto* remaining = secret_password_search_sync(&schema, SECRET_SEARCH_ALL, request.cancel, &request.error,
                                                   "provider", name, nullptr);
    const auto removed = remaining == nullptr && request.error == nullptr;
    g_list_free_full(remaining, g_object_unref);
    return removed ? juce::Result::ok() : juce::Result::fail("Unlock the desktop keyring before removing its saved key.");
}
#else
juce::String recalledKey(GenerationProvider) { return {}; }
juce::Result rememberKey(const juce::String&, GenerationProvider) { return juce::Result::fail("Secure storage is unavailable on this platform."); }
juce::Result forgetKey(GenerationProvider) { return juce::Result::ok(); }
#endif
} // namespace studio::lyria
