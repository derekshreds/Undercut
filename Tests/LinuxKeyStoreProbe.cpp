#include "../Source/AI/KeyStore.h"
#include <libsecret/secret.h>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace
{
using studio::lyria::GenerationProvider;
using studio::lyria::forgetKey;
using studio::lyria::recalledKey;
using studio::lyria::rememberKey;

constexpr auto lyrics = GenerationProvider::lyria;
constexpr auto parts = GenerationProvider::stableAudio;
constexpr auto imported = GenerationProvider::localAudio;
constexpr auto songKey = "synthetic-song-key";
constexpr auto partKey = "synthetic-part-key";
constexpr auto revisedKey = "synthetic-revised-song-key";
const SecretSchema unrelatedSchema {
    "audio.undercut-test.unrelated-key", SECRET_SCHEMA_NONE,
    {{"provider", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, SECRET_SCHEMA_ATTRIBUTE_STRING}}
};

void require(bool condition, const char* description)
{
    if (!condition) throw std::runtime_error(description);
}

void store()
{
    require(recalledKey(lyrics).isEmpty() && recalledKey(parts).isEmpty(), "The fixture started with saved keys.");
    require(rememberKey(songKey, lyrics).wasOk() && rememberKey(partKey, parts).wasOk(),
            "The Secret Service did not store both independent fixture keys.");
    require(recalledKey(lyrics) == songKey && recalledKey(parts) == partKey, "The provider entries were mixed.");
    require(rememberKey(revisedKey, lyrics).wasOk() && recalledKey(lyrics) == revisedKey,
            "Replacing a key did not replace that provider's entry.");
    require(secret_password_store_sync(&unrelatedSchema, SECRET_COLLECTION_DEFAULT, "Fixture unrelated", "synthetic-other-key",
                                       nullptr, nullptr, "provider", "google-ai-studio", nullptr),
            "Could not create the unrelated fixture item.");
}

void recover()
{
    require(recalledKey(lyrics) == revisedKey && recalledKey(parts) == partKey,
            "The provider keys failed to survive a fresh desktop session.");
    require(forgetKey(lyrics).wasOk() && recalledKey(lyrics).isEmpty() && recalledKey(parts) == partKey,
            "Removing the song key affected the other provider or left the song key behind.");
    auto* unrelated = secret_password_lookup_sync(&unrelatedSchema, nullptr, nullptr,
                                                   "provider", "google-ai-studio", nullptr);
    const auto preserved = unrelated != nullptr && juce::String::fromUTF8(unrelated) == "synthetic-other-key";
    secret_password_free(unrelated);
    require(preserved, "Removing an Undercut key affected an item from another application.");
    require(forgetKey(lyrics).wasOk() && forgetKey(parts).wasOk() && recalledKey(parts).isEmpty(),
            "Repeat removal or removing the part key failed.");
}
}

int main(int argc, char** argv)
{
    try
    {
        require(argc == 2 && juce::File("/.dockerenv").existsAsFile() && std::getenv("UNDERCUT_KEYRING_FIXTURE") != nullptr,
                "Run the Linux keyring probe from the disposable fixture script.");
        require(recalledKey(imported).isEmpty() && rememberKey(songKey, imported).failed() && forgetKey(imported).wasOk(),
                "Imported audio unexpectedly used a credential.");
        const auto mode = juce::String(argv[1]);
        if (mode == "store") store();
        else if (mode == "recover") recover();
        else if (mode == "unavailable")
            require(recalledKey(lyrics).isEmpty() && rememberKey(songKey, lyrics).failed() && forgetKey(lyrics).failed(),
                    "An unavailable desktop keyring was treated as a successful operation.");
        else require(false, "Unknown probe mode.");
        std::cout << "PASS Secret Service " << argv[1] << '\n';
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
