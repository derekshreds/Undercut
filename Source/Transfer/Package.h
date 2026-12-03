#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace undercut::pack
{
namespace fs = std::filesystem;
struct Input
{
    std::string member; // Project/<relative file> or Undercut/Transfer.json
    fs::path source;
    std::string expectedHash; // optional hash of the exact bytes observed during collection
};
struct Member
{
    std::string name, sha256;
    std::uint64_t bytes = 0;
};
struct Contents
{
    std::string manifest, profile;
    bool incomplete = false;
    std::vector<Member> members;
    std::uint64_t bytes = 0;
};
struct Preview
{
    Contents contents;
    std::optional<std::string> arrangement;
    std::string transfer;
};
using Progress = std::function<bool(std::uint64_t done, std::uint64_t total, const std::string &member)>;
// All exceptions leave any existing destination intact. Unpack accepts a fresh folder only.
Contents write(const fs::path &package, const std::string &manifest, const std::string &profile, bool incomplete,
               std::vector<Input> files, const Progress &progress = {});
Contents inspect(const fs::path &package);
Preview preview(const fs::path &package, const Progress &progress = {});
Contents verify(const fs::path &package, const Progress &progress = {});
Contents extract(const fs::path &package, const fs::path &newProject, const Progress &progress = {});
void extractFile(const fs::path &package, const std::string &relative, const fs::path &newFile,
                 const Progress &progress = {});
std::string requirements(const fs::path &package);
std::string digest(const fs::path &file);
bool portablePath(const std::string &relative);
} // namespace undercut::pack
