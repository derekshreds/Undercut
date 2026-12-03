#include "../Source/Transfer/Package.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace studio
{
namespace
{
using namespace undercut::pack;
void ensurePack(bool test, const char *message)
{
    if (!test)
        throw std::runtime_error(std::string("Portable package: ") + message);
}
struct Sandbox
{
    fs::path path;
    Sandbox()
    {
        std::random_device seed;
        for (int i = 0; i < 20; ++i)
        {
            auto p = fs::temp_directory_path() / ("Undercut-pack-" + std::to_string(seed()) + std::to_string(seed()));
            if (fs::create_directory(p))
            {
                path = p;
                return;
            }
        }
        throw std::runtime_error("Package test folder");
    }
    ~Sandbox()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
void put(const fs::path &p, const std::string &value)
{
    fs::create_directories(p.parent_path());
    std::ofstream s(p, std::ios::binary);
    s.write(value.data(), std::streamsize(value.size()));
    s.close();
    ensurePack(bool(s), "test file");
}
std::string get(const fs::path &p)
{
    std::ifstream s(p, std::ios::binary);
    ensurePack(bool(s), "read file");
    std::ostringstream b;
    b << s.rdbuf();
    return b.str();
}
template <class Fn> void rejects(Fn &&fn, const char *reason)
{
    try
    {
        fn();
    }
    catch (const std::exception &)
    {
        return;
    }
    throw std::runtime_error(std::string("Portable package accepted ") + reason);
}
void noStaging(const fs::path &root)
{
    for (const auto &p : fs::directory_iterator(root))
        ensurePack(p.path().filename().u8string().rfind(".pending-undercut-pack-", 0) != 0,
                   "left partial staging directory");
}
} // namespace
void checkProjectPackage()
{
    using namespace undercut::pack;
    Sandbox area;
    const auto source = area.path / "Original", archive = area.path / fs::u8path(u8"Échange.undercutpack"),
               target = area.path / fs::u8path(u8"Restauré");
    const std::string manifest = "Session.undercut", lead = u8"Sources/Audio/Échos – nuit.wav";
    const auto session = source / manifest, sound = source / fs::u8path(lead), report = source / "transfer.json",
               empty = source / "empty.txt";
    put(session, "{\"project\":\"Original\"}\n");
    std::string payload(950123, '\0');
    for (size_t i = 0; i < payload.size(); ++i)
        payload[i] = char((23 * i + 7 * (i / 917)) % 256);
    put(sound, payload);
    put(report, "{\"format\":\"Undercut project transfer\",\"devices\":[\"Surge XT\"]}\n");
    put(empty, "");
    ensurePack(digest(empty) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
               "empty SHA256");
    const auto abc = source / "abc.txt";
    put(abc, "abc");
    ensurePack(digest(abc) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
               "independent SHA-256");
    const std::vector<Input> files{{"Project/" + manifest, session, digest(session)},
                                   {"Project/" + lead, sound, digest(sound)},
                                   {"Project/Extras/empty.txt", empty, digest(empty)},
                                   {"Undercut/Transfer.json", report, digest(report)}};
    uint64_t last = 0, totalWork = 0;
    auto expected = write(archive, manifest, "working", true, files,
                          [&](uint64_t now, uint64_t all, const std::string &)
                          {
                              ensurePack(now >= last && now <= all, "nonmonotone copy/verification progress");
                              last = now;
                              totalWork = all;
                              return true;
                          });
    ensurePack(last == totalWork && totalWork == 2 * expected.bytes, "two-pass verification progress");
    auto inspected = inspect(archive);
    ensurePack(inspected.incomplete && inspected.profile == "working" && inspected.manifest == manifest &&
                   inspected.members.size() == 4 && inspected.bytes == expected.bytes,
               "inspection and incomplete profile");
    ensurePack(requirements(archive) == get(report), "transfer report");
    auto verified = verify(archive);
    ensurePack(verified.members.size() == 4, "verify");
    extract(archive, target);
    ensurePack(get(target / manifest) == get(session) && get(target / fs::u8path(lead)) == payload &&
                   fs::file_size(target / "Extras" / "empty.txt") == 0,
               "all bytes and Unicode restore");
    ensurePack(!fs::exists(target / "Undercut" / "Transfer.json"), "container metadata entered project");
    extractFile(archive, lead, area.path / "recovered.wav");
    ensurePack(get(area.path / "recovered.wav") == payload, "selective restore");
    auto priorHash = digest(archive);
    rejects([&] { write(archive, manifest, "full", false, files); }, "overwriting package");
    rejects([&] { extract(archive, target); }, "overwriting project");
    rejects([&] { extractFile(archive, lead, session); }, "overwriting single file");
    rejects([&] { extractFile(archive, "unlisted.wav", area.path / "not-there"); }, "unlisted member");
    ensurePack(digest(archive) == priorHash && get(session) == "{\"project\":\"Original\"}\n",
               "destination preservation");
    auto failed = area.path / "cancelled";
    bool sawBytes = false;
    auto stop = [&](uint64_t at, uint64_t, const std::string &)
    {
        sawBytes |= at > 16384;
        return !sawBytes;
    };
    rejects([&] { extract(archive, failed, stop); }, "canceled extraction");
    ensurePack(sawBytes && !fs::exists(failed), "canceled project visible");
    sawBytes = false;
    rejects([&] { write(failed, manifest, "full", false, files, stop); }, "canceled write");
    ensurePack(sawBytes && !fs::exists(failed), "canceled package visible");
    auto wrong = files;
    wrong[1].expectedHash = digest(abc);
    rejects([&] { write(failed, manifest, "full", false, wrong); }, "changed inventoried source");
    ensurePack(!fs::exists(failed), "hash mismatch published");
    // Check portable naming rules directly on ordinary application input.
    for (auto name :
         {"", "/absolute", "C:/Audio", "take/../old", "AUX.wav", "Take./a", "trailing /a", "a:b", "a\\b"})
        ensurePack(!portablePath(name), "nonportable project name");
    ensurePack(portablePath(lead) && portablePath(u8"音楽/á.wav"), "Unicode path support");
    for (auto extra :
         {std::string(u8"Project/Sources/Audio/ÉCHOS – NUIT.WAV"),
          std::string(u8"Project/Sources/Audio/E\u0301chos – nuit.wav"), std::string("Project/Sources/Audio")})
    {
        auto twice = files;
        twice.push_back({extra, empty, {}});
        rejects([&] { write(failed, manifest, "full", false, twice); },
                "case, composition or file/directory conflict");
    }
    for (const auto &variants :
         {std::pair<std::string, std::string>{u8"Straße", u8"STRASSE"}, {u8"ς", u8"Σ"}, {u8"ﬃ", "FFI"}})
    {
        auto pair = files;
        pair.push_back({"Project/Extras/" + variants.first + ".wav", empty, {}});
        pair.push_back({"Project/Extras/" + variants.second + ".wav", empty, {}});
        rejects([&] { write(failed, manifest, "full", false, pair); }, "Unicode case-fold conflict");
    }
    // Truncate a normal completed package; the reader must leave unrelated files and destinations intact.
    const auto damaged = area.path / "incomplete.undercutpack";
    fs::copy_file(archive, damaged);
    fs::resize_file(damaged, fs::file_size(damaged) / 2);
    rejects([&] { verify(damaged); }, "truncated package");
    rejects([&] { extract(damaged, failed); }, "truncated restoration");
    ensurePack(!fs::exists(failed) && get(sound) == payload, "incomplete archive damaged source or destination");
    noStaging(area.path);
}
} // namespace studio
