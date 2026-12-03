#include "Package.h"
#include "UnicodeFoldData.h"
#include "miniz/miniz.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <bcrypt.h>
#else
#include <fcntl.h>
#include <linux/fs.h>
#include <openssl/evp.h>
#include <sys/syscall.h>
#include <unicode/unorm2.h>
#include <unicode/ustring.h>
#include <unistd.h>
#endif

namespace undercut::pack
{
namespace
{
constexpr const char *catalog = "Undercut/Receipt.tsv";
constexpr const char *transfer = "Undercut/Transfer.json";
constexpr const char *prefix = "Project/";
void require(bool ok, const std::string &why)
{
    if (!ok)
        throw std::runtime_error(why);
}
using Bytes = std::array<unsigned char, 32>;
std::string hex(const Bytes &b)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string s;
    for (auto n : b)
    {
        s += digits[n >> 4];
        s += digits[n & 15];
    }
    return s;
}
class Hash
{
  public:
    Hash()
    {
#if defined(__APPLE__)
        CC_SHA256_Init(&ctx);
#elif defined(_WIN32)
        require(BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
                "Cannot open SHA-256 provider.");
        if (BCryptCreateHash(provider, &ctx, nullptr, 0, nullptr, 0, 0) < 0)
        {
            BCryptCloseAlgorithmProvider(provider, 0);
            throw std::runtime_error("Cannot initialize SHA-256.");
        }
#else
        ctx = EVP_MD_CTX_new();
        require(ctx != nullptr, "Cannot allocate SHA-256.");
        if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1)
        {
            EVP_MD_CTX_free(ctx);
            throw std::runtime_error("Cannot initialize SHA-256.");
        }
#endif
    }
    Hash(const Hash &) = delete;
    Hash &operator=(const Hash &) = delete;
    ~Hash()
    {
#if defined(_WIN32)
        BCryptDestroyHash(ctx);
        BCryptCloseAlgorithmProvider(provider, 0);
#elif !defined(__APPLE__)
        EVP_MD_CTX_free(ctx);
#endif
    }
    void add(const void *p, size_t n)
    {
#if defined(__APPLE__)
        require(CC_SHA256_Update(&ctx, p, static_cast<CC_LONG>(n)) != 0, "SHA-256 update failed.");
#elif defined(_WIN32)
        require(BCryptHashData(ctx, (PUCHAR)p, static_cast<ULONG>(n), 0) >= 0, "SHA-256 update failed.");
#else
        require(EVP_DigestUpdate(ctx, p, n) == 1, "SHA-256 update failed.");
#endif
    }
    std::string finish()
    {
        Bytes b{};
#if defined(__APPLE__)
        require(CC_SHA256_Final(b.data(), &ctx) != 0, "Cannot finish SHA-256.");
#elif defined(_WIN32)
        require(BCryptFinishHash(ctx, b.data(), static_cast<ULONG>(b.size()), 0) >= 0, "Cannot finish SHA-256.");
#else
        require(EVP_DigestFinal_ex(ctx, b.data(), nullptr) == 1, "Cannot finish SHA-256.");
#endif
        return hex(b);
    }

  private:
#if defined(__APPLE__)
    CC_SHA256_CTX ctx{};
#elif defined(_WIN32)
    BCRYPT_ALG_HANDLE provider = nullptr;
    BCRYPT_HASH_HANDLE ctx = nullptr;
#else
    EVP_MD_CTX *ctx = nullptr;
#endif
};
class File
{
  public:
    File(const fs::path &p, bool write)
    {
#if defined(_WIN32)
        f = _wfopen(p.c_str(), write ? L"w+b" : L"rb");
#else
        f = std::fopen(p.c_str(), write ? "w+b" : "rb");
#endif
        require(f != nullptr, "Cannot open " + p.u8string());
    }
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    ~File()
    {
        if (f)
            std::fclose(f);
    }
    void close()
    {
        auto *p = f;
        f = nullptr;
        require(std::fclose(p) == 0, "Unable to finish the file. Check the destination drive.");
    }
    std::FILE *f = nullptr;
};
bool link(const fs::path &p)
{
#if defined(_WIN32)
    auto attr = GetFileAttributesW(p.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(fs::symlink_status(p));
#endif
}
void publish(const fs::path &a, const fs::path &b)
{
#if defined(__APPLE__)
    require(::renamex_np(a.c_str(), b.c_str(), RENAME_EXCL) == 0,
            "Could not publish new destination " + b.u8string());
#elif defined(_WIN32)
    require(MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_WRITE_THROUGH) != 0,
            "Could not publish new destination " + b.u8string());
#else
    require(::syscall(SYS_renameat2, AT_FDCWD, a.c_str(), AT_FDCWD, b.c_str(), RENAME_NOREPLACE) == 0,
            "Could not publish new destination " + b.u8string());
#endif
}
class Staging
{
  public:
    explicit Staging(const fs::path &dest)
    {
        require(!dest.empty() && !fs::exists(dest) && !link(dest), "Choose a new destination.");
        auto parent = fs::absolute(dest).parent_path();
        fs::create_directories(parent);
        std::random_device rng;
        for (unsigned i = 0; i < 32; ++i)
        {
            std::ostringstream s;
            // Short, so the staged project's deepest files stay within Windows' 259-character path limit.
            s << ".pending-undercut-pack-" << std::hex << rng();
            path = parent / fs::u8path(s.str());
            if (fs::create_directory(path))
                return;
        }
        throw std::runtime_error("Could not reserve a staging directory.");
    }
    ~Staging()
    {
        if (!path.empty())
        {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
    fs::path path;
};
bool validUtf8(const std::string &text)
{
    for (size_t i = 0; i < text.size();)
    {
        const auto c = static_cast<unsigned char>(text[i++]);
        if (c < 0x80)
            continue;
        int count;
        unsigned value, min;
        if (c >= 0xc2 && c <= 0xdf)
        {
            count = 1;
            value = c & 31;
            min = 0x80;
        }
        else if (c >= 0xe0 && c <= 0xef)
        {
            count = 2;
            value = c & 15;
            min = 0x800;
        }
        else if (c >= 0xf0 && c <= 0xf4)
        {
            count = 3;
            value = c & 7;
            min = 0x10000;
        }
        else
            return false;
        if (size_t(count) > text.size() - i)
            return false;
        for (int j = 0; j < count; ++j)
        {
            const auto b = static_cast<unsigned char>(text[i++]);
            if ((b & 0xc0) != 0x80)
                return false;
            value = value * 64 + (b & 63);
        }
        if (value < min || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
            return false;
    }
    return true;
}
std::string nfc(const std::string &utf)
{
#if defined(__APPLE__)
    auto *text = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8 *>(utf.data()), utf.size(),
                                         kCFStringEncodingUTF8, false);
    require(text, "Invalid Unicode path.");
    auto *result = CFStringCreateMutableCopy(nullptr, 0, text);
    CFRelease(text);
    require(result, "Cannot normalize path.");
    CFStringNormalize(result, kCFStringNormalizationFormC);
    const auto size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(result), kCFStringEncodingUTF8) + 1;
    std::vector<char> bytes(size);
    bool ok = CFStringGetCString(result, bytes.data(), size, kCFStringEncodingUTF8);
    CFRelease(result);
    require(ok, "Cannot normalize path.");
    return bytes.data();
#elif defined(_WIN32)
    auto wide = fs::u8path(utf).wstring();
    int n = NormalizeString(NormalizationC, wide.data(), int(wide.size()), nullptr, 0);
    require(n > 0, "Cannot normalize path.");
    std::wstring norm(size_t(n), L'\0');
    n = NormalizeString(NormalizationC, wide.data(), int(wide.size()), norm.data(), n);
    require(n > 0, "Cannot normalize path.");
    norm.resize(n);
    return fs::path(norm).u8string();
#else
    UErrorCode err = U_ZERO_ERROR;
    std::vector<UChar> in(utf.size() + 2);
    int32_t len = 0;
    u_strFromUTF8(in.data(), int(in.size()), &len, utf.data(), int(utf.size()), &err);
    require(U_SUCCESS(err), "Invalid Unicode path.");
    auto *normalizer = unorm2_getNFCInstance(&err);
    std::vector<UChar> norm(in.size() * 3 + 8);
    int32_t n = unorm2_normalize(normalizer, in.data(), len, norm.data(), int(norm.size()), &err);
    std::string out(norm.size() * 4, '\0');
    int32_t w = 0;
    u_strToUTF8(out.data(), int(out.size()), &w, norm.data(), n, &err);
    require(U_SUCCESS(err), "Cannot normalize path.");
    out.resize(w);
    return out;
#endif
}
void appendRune(std::string &out, uint32_t cp)
{
    if (cp < 0x80)
        out += char(cp);
    else if (cp < 0x800)
    {
        out += char(0xc0 | (cp >> 6));
        out += char(0x80 | (cp & 63));
    }
    else if (cp < 0x10000)
    {
        out += char(0xe0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 63));
        out += char(0x80 | (cp & 63));
    }
    else
    {
        out += char(0xf0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 63));
        out += char(0x80 | ((cp >> 6) & 63));
        out += char(0x80 | (cp & 63));
    }
}
std::string fold(const std::string &utf)
{
    if (std::all_of(utf.begin(), utf.end(), [](unsigned char c) { return c < 128; }))
    {
        auto s = utf;
        for (char &c : s)
            if (c >= 'A' && c <= 'Z')
                c = char(c - 'A' + 'a');
        return s;
    }
    // Each OS normalizes to NFC. Use the same full Unicode case fold everywhere; the Windows
    // lowercase operation alone does not equate sharp S, final sigma or Latin ligatures.
    const auto text = nfc(utf);
    std::string key;
    for (size_t i = 0; i < text.size();)
    {
        const auto c = static_cast<unsigned char>(text[i++]);
        uint32_t cp = c;
        if (c >= 128)
        {
            const int n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            cp = c & (0x7fu >> (n + 1));
            for (int j = 0; j < n; ++j)
                cp = (cp << 6) | (static_cast<unsigned char>(text[i++]) & 63);
        }
        const auto expanded = std::lower_bound(std::begin(unicode::expansions), std::end(unicode::expansions), cp,
                                               [](const auto &a, uint32_t b) { return a.input < b; });
        if (expanded != std::end(unicode::expansions) && expanded->input == cp)
        {
            for (auto value : expanded->output)
                if (value)
                    appendRune(key, value);
            continue;
        }
        const auto range = std::lower_bound(std::begin(unicode::ranges), std::end(unicode::ranges), cp,
                                            [](const auto &a, uint32_t b) { return a.last < b; });
        if (range != std::end(unicode::ranges) && range->first <= cp && (cp - range->first) % range->step == 0)
            cp = uint32_t(int32_t(cp) + range->delta);
        appendRune(key, cp);
    }
    return nfc(key);
}
bool component(const std::string &x)
{
    if (x.empty() || x == "." || x == ".." || x.back() == '.' || x.back() == ' ' || x.size() > 255)
        return false;
    for (unsigned char c : x)
        if (c < 32 || c == 127 || std::strchr("\\:\"<>|?*", c))
            return false;
    auto device = x.substr(0, x.find('.'));
    for (char &c : device)
        if (c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
    static const std::set<std::string> reserved{"CON", "AUX", "NUL", "PRN", "CONIN$", "CONOUT$"};
    if (reserved.count(device))
        return false;
    if (device.compare(0, 3, "COM") == 0 || device.compare(0, 3, "LPT") == 0)
    {
        auto n = device.substr(3);
        if ((n.size() == 1 && n[0] >= '0' && n[0] <= '9') || n == "\xc2\xb9" || n == "\xc2\xb2" || n == "\xc2\xb3")
            return false;
    }
    return true;
}
class Names
{
    std::map<std::string, std::pair<std::string, bool>> names;

  public:
    void add(const std::string &path)
    {
        require(portablePath(path), "This path cannot be transferred to Mac and Windows: " + path);
        size_t begin = 0;
        std::string key;
        for (;;)
        {
            const auto end = path.find('/', begin);
            const bool file = end == std::string::npos;
            const auto part = path.substr(begin, end - begin);
            key += (key.empty() ? "" : "/") + fold(part);
            const auto spelling = path.substr(0, end);
            auto result = names.emplace(key, std::make_pair(spelling, file));
            if (!result.second)
            {
                auto &stored = result.first->second;
                require(!file && !stored.second && stored.first == spelling,
                        "Conflicting project paths: " + stored.first + " and " + path);
            }
            if (file)
                break;
            begin = end + 1;
        }
    }
};
void memberName(const std::string &n)
{
    require(n == transfer || (n.compare(0, 8, prefix) == 0 && portablePath(n.substr(8))),
            "Unrecognized package member: " + n);
}
void advance(const Progress &p, std::uint64_t at, std::uint64_t total, const std::string &name)
{
    if (p && !p(at, total, name))
        throw std::runtime_error("Project transfer canceled.");
}
std::string zipError(mz_zip_archive &z) { return mz_zip_get_error_string(mz_zip_get_last_error(&z)); }
void increment(std::uint64_t &dst, std::uint64_t size)
{
    require(size <= std::numeric_limits<std::uint64_t>::max() - dst, "Project size overflow.");
    dst += size;
}
std::string listing(const Contents &c)
{
    std::ostringstream out;
    out << "Undercut portable project\t1\nmanifest\t" << c.manifest << "\nprofile\t" << c.profile
        << "\nincomplete\t" << (c.incomplete ? 1 : 0) << "\n";
    for (const auto &f : c.members)
        out << f.bytes << '\t' << f.sha256 << '\t' << f.name << '\n';
    return out.str();
}
constexpr size_t maximumReceipt = 64 * 1024 * 1024;
bool isHash(const std::string &s)
{
    return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
Contents parse(const std::string &raw)
{
    require(raw.size() <= maximumReceipt, "Package receipt exceeds the supported size.");
    std::istringstream in(raw);
    std::string row;
    auto line = [&](const char *heading)
    {
        require(bool(std::getline(in, row)) && row.rfind(heading, 0) == 0, "Unreadable package receipt.");
        return row.substr(std::strlen(heading));
    };
    require(line("Undercut portable project\t") == "1", "Unsupported package version.");
    Contents c;
    c.manifest = line("manifest\t");
    c.profile = line("profile\t");
    auto incomplete = line("incomplete\t");
    require(incomplete == "0" || incomplete == "1", "Unknown package completeness.");
    c.incomplete = incomplete == "1";
    require(c.profile == "full" || c.profile == "working", "Unknown transfer profile.");
    require(portablePath(c.manifest) && c.manifest.find('/') == std::string::npos,
            "Invalid active project manifest.");
    Names paths;
    bool active = false, meta = false;
    while (std::getline(in, row))
    {
        auto a = row.find('\t'), b = row.find('\t', a == std::string::npos ? 0 : a + 1);
        require(a != std::string::npos && b != std::string::npos && a > 0 && a <= 20, "Invalid file receipt.");
        const auto number = row.substr(0, a);
        require(number.find_first_not_of("0123456789") == std::string::npos, "Invalid file size.");
        Member f{row.substr(b + 1), row.substr(a + 1, b - a - 1), std::stoull(number)};
        memberName(f.name);
        paths.add(f.name);
        require(isHash(f.sha256), "Invalid file digest.");
        increment(c.bytes, f.bytes);
        active |= f.name == std::string(prefix) + c.manifest;
        meta |= f.name == transfer;
        c.members.push_back(std::move(f));
    }
    require(active && meta, "Package lacks its active session or transfer report.");
    return c;
}
struct ReadInput
{
    std::FILE *f;
    Hash hash;
    std::uint64_t bytes = 0, absolute = 0, total = 0;
    const Progress *progress = nullptr;
    const std::string *name = nullptr;
    bool failed = false;
    static size_t read(void *opaque, mz_uint64 ofs, void *data, size_t n) noexcept
    {
        auto &self = *static_cast<ReadInput *>(opaque);
        try
        {
            require(ofs == self.bytes, "Out-of-order read.");
            auto got = std::fread(data, 1, n, self.f);
            require(!std::ferror(self.f), "Source read failed.");
            self.hash.add(data, got);
            self.bytes += got;
            advance(*self.progress, self.absolute + self.bytes, self.total, *self.name);
            return got;
        }
        catch (...)
        {
            self.failed = true;
            return 0;
        }
    }
};
struct Sink
{
    const Member &entry;
    std::FILE *f;
    std::string *text;
    const Progress &progress;
    std::uint64_t done, total, count = 0;
    Hash hash;
    bool failed = false;
    static size_t write(void *ptr, mz_uint64 at, const void *buf, size_t size) noexcept
    {
        auto &s = *static_cast<Sink *>(ptr);
        try
        {
            require(at == s.count && size <= s.entry.bytes - s.count, "Unexpected member length.");
            if (s.f)
                require(std::fwrite(buf, 1, size, s.f) == size, "Destination write failed.");
            if (s.text)
                s.text->append(static_cast<const char *>(buf), size);
            s.hash.add(buf, size);
            s.count += size;
            advance(s.progress, s.done + s.count, s.total, s.entry.name);
            return size;
        }
        catch (...)
        {
            s.failed = true;
            return 0;
        }
    }
};
class Reader
{
  public:
    explicit Reader(const fs::path &file) : input(file, false)
    {
        require(mz_zip_reader_init_cfile(&zip, input.f, 0, 0) != 0, "Cannot open the project ZIP.");
        try
        {
            const int entry = mz_zip_reader_locate_file(&zip, catalog, nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
            require(entry >= 0, "This file has no Undercut transfer receipt.");
            mz_zip_archive_file_stat st{};
            require(mz_zip_reader_file_stat(&zip, entry, &st) && st.m_uncomp_size <= maximumReceipt,
                    "Invalid package receipt size.");
            std::vector<char> contents(size_t(st.m_uncomp_size));
            require(mz_zip_reader_extract_to_mem(&zip, entry, contents.data(), contents.size(), 0),
                    "Cannot read the transfer receipt.");
            info = parse(std::string(contents.begin(), contents.end()));
            require(mz_zip_reader_get_num_files(&zip) == info.members.size() + 1,
                    "File list differs from the receipt.");
            Names all;
            for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i)
            {
                auto count = mz_zip_reader_get_filename(&zip, i, nullptr, 0);
                require(count > 1, "Missing ZIP member name.");
                std::vector<char> name(count);
                require(mz_zip_reader_get_filename(&zip, i, name.data(), count) == count,
                        "Cannot decode ZIP member name.");
                std::string n(name.data(), count - 1);
                require(n.find('\0') == std::string::npos, "Invalid ZIP member name.");
                all.add(n);
                require(mz_zip_reader_file_stat(&zip, i, &st) && !st.m_is_directory && !st.m_is_encrypted &&
                            st.m_is_supported &&
                            (((st.m_external_attr >> 16) & 0170000) == 0 ||
                             ((st.m_external_attr >> 16) & 0170000) == 0100000),
                        "Unsupported non-regular archive member.");
                entries.emplace(n, std::make_pair(i, st.m_uncomp_size));
            }
            for (const auto &m : info.members)
            {
                auto it = entries.find(m.name);
                require(it != entries.end() && it->second.second == m.bytes,
                        "Missing or resized member: " + m.name);
            }
        }
        catch (...)
        {
            mz_zip_reader_end(&zip);
            throw;
        }
    }
    ~Reader() { mz_zip_reader_end(&zip); }
    void stream(const Member &m, std::FILE *out, std::string *text, const Progress &cb, std::uint64_t done,
                std::uint64_t total)
    {
        advance(cb, done, total, m.name);
        Sink sink{m, out, text, cb, done, total};
        auto ok = mz_zip_reader_extract_to_callback(&zip, entries.at(m.name).first, Sink::write, &sink, 0);
        require(!sink.failed, "Transfer interrupted while reading " + m.name);
        require(ok && sink.count == m.bytes && sink.hash.finish() == m.sha256,
                "Checksum or length mismatch: " + m.name);
    }
    Contents info;

  private:
    File input;
    mz_zip_archive zip{};
    std::map<std::string, std::pair<mz_uint, std::uint64_t>> entries;
};
} // namespace
bool portablePath(const std::string &path)
{
    if (path.empty() || path.size() > 65500 || !validUtf8(path))
        return false;
    size_t first = 0;
    for (;;)
    {
        auto end = path.find('/', first);
        if (!component(path.substr(first, end - first)))
            return false;
        if (end == std::string::npos)
            return true;
        first = end + 1;
    }
}
std::string digest(const fs::path &name)
{
    File file(name, false);
    Hash hash;
    std::array<unsigned char, 65536> buffer;
    for (;;)
    {
        auto n = std::fread(buffer.data(), 1, buffer.size(), file.f);
        require(!std::ferror(file.f), "Read failed.");
        if (!n)
            break;
        hash.add(buffer.data(), n);
    }
    return hash.finish();
}
Contents write(const fs::path &package, const std::string &manifest, const std::string &profile, bool incomplete,
               std::vector<Input> files, const Progress &cb)
{
    Contents result{manifest, profile, incomplete};
    Names names;
    bool active = false, meta = false;
    struct SourceStamp
    {
        std::uint64_t bytes;
        fs::file_time_type modified;
    };
    std::vector<SourceStamp> stamps;
    stamps.reserve(files.size());
    std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) { return a.member < b.member; });
    require(portablePath(manifest) && manifest.find('/') == std::string::npos &&
                (profile == "full" || profile == "working"),
            "Invalid project package definition.");
    for (const auto &f : files)
    {
        memberName(f.member);
        names.add(f.member);
        require(!link(f.source) && fs::is_regular_file(f.source),
                "Source is not a local regular file: " + f.member);
        stamps.push_back({fs::file_size(f.source), fs::last_write_time(f.source)});
        increment(result.bytes, stamps.back().bytes);
        active |= f.member == std::string(prefix) + manifest;
        meta |= f.member == transfer;
    }
    require(active && meta, "The project package needs an active manifest and a transfer report.");
    // Packing and the independent post-write verification each visit every source byte.
    auto totalWork = result.bytes;
    increment(totalWork, result.bytes);
    Staging pending(package);
    auto temp = pending.path / "project.zip";
    File file(temp, true);
    mz_zip_archive zip{};
    require(mz_zip_writer_init_cfile(&zip, file.f, MZ_ZIP_FLAG_WRITE_ZIP64), "Cannot start project package.");
    std::uint64_t done = 0;
    try
    {
        for (size_t i = 0; i < files.size(); ++i)
        {
            const auto &input = files[i];
            const auto size = stamps[i].bytes;
            const auto stamp = stamps[i].modified;
            advance(cb, done, totalWork, input.member);
            require(!link(input.source) && fs::is_regular_file(input.source) &&
                        fs::file_size(input.source) == size && fs::last_write_time(input.source) == stamp,
                    "Source changed before transfer: " + input.member);
            File src(input.source, false);
            ReadInput r{src.f};
            r.absolute = done;
            r.total = totalWork;
            r.progress = &cb;
            r.name = &input.member;
            bool ok =
                mz_zip_writer_add_read_buf_callback(&zip, input.member.c_str(), ReadInput::read, &r, size, nullptr,
                                                    nullptr, 0, MZ_BEST_SPEED, nullptr, 0, nullptr, 0) != 0;
            require(!r.failed, "Read canceled or interrupted: " + input.member);
            require(ok, "Cannot write " + input.member + ": " + zipError(zip));
            require(r.bytes == size && fs::file_size(input.source) == size &&
                        fs::last_write_time(input.source) == stamp,
                    "Source changed during transfer: " + input.member);
            const auto hash = r.hash.finish();
            require(input.expectedHash.empty() || hash == input.expectedHash,
                    "Source differs from inventory: " + input.member);
            result.members.push_back({input.member, hash, size});
            increment(done, size);
        }
        auto receipt = listing(result);
        require(receipt.size() <= maximumReceipt, "Transfer receipt exceeds the supported size.");
        require(mz_zip_writer_add_mem(&zip, catalog, receipt.data(), receipt.size(), MZ_BEST_SPEED),
                "Cannot write package receipt.");
        require(mz_zip_writer_finalize_archive(&zip), "Cannot finish project package.");
    }
    catch (...)
    {
        mz_zip_writer_end(&zip);
        throw;
    }
    require(mz_zip_writer_end(&zip) != 0, "Cannot close package.");
    file.close();
    // Reopen the staged archive and verify the stored bytes before making it visible.
    {
        Reader check(temp);
        std::uint64_t checked = result.bytes;
        for (const auto &m : check.info.members)
        {
            check.stream(m, nullptr, nullptr, cb, checked, totalWork);
            increment(checked, m.bytes);
        }
    }
    advance(cb, totalWork, totalWork, "Publishing");
    publish(temp, package);
    return result;
}
Contents inspect(const fs::path &path) { return Reader(path).info; }
Preview preview(const fs::path &path, const Progress &cb)
{
    Reader reader(path);
    const auto findMember = [&](const std::string& name) -> const Member& {
        const auto it = std::find_if(reader.info.members.begin(), reader.info.members.end(),
                                     [&](const auto& member) { return member.name == name; });
        require(it != reader.info.members.end(), "Missing archive member: " + name);
        return *it;
    };
    const auto& manifest = findMember(std::string(prefix) + reader.info.manifest);
    const auto& receipt = findMember(transfer);
    require(receipt.bytes <= maximumReceipt, "Invalid transfer report.");
    const auto manifestBytes = manifest.bytes <= maximumReceipt ? manifest.bytes : 0;
    const auto total = manifestBytes + receipt.bytes;
    const auto readText = [&](const Member& member, std::uint64_t done) {
        std::string value;
        value.reserve(size_t(member.bytes));
        reader.stream(member, nullptr, &value, cb, done, total);
        return value;
    };
    std::optional<std::string> manifestText;
    if (manifest.bytes <= maximumReceipt) manifestText = readText(manifest, 0);
    auto transferText = readText(receipt, manifestBytes);
    return {std::move(reader.info), std::move(manifestText), std::move(transferText)};
}
Contents verify(const fs::path &path, const Progress &cb)
{
    Reader r(path);
    std::uint64_t done = 0;
    for (const auto &m : r.info.members)
    {
        r.stream(m, nullptr, nullptr, cb, done, r.info.bytes);
        increment(done, m.bytes);
    }
    return r.info;
}
Contents extract(const fs::path &path, const fs::path &dest, const Progress &cb)
{
    Reader r(path);
    Staging pending(dest);
    std::uint64_t done = 0;
    const auto space = fs::space(pending.path);
    require(r.info.bytes <= space.available, "Insufficient free space for the restored project.");
    for (const auto &m : r.info.members)
    {
        if (m.name == transfer)
            r.stream(m, nullptr, nullptr, cb, done, r.info.bytes);
        else
        {
            auto output = pending.path / fs::u8path(m.name.substr(8));
            fs::create_directories(output.parent_path());
            require(!fs::exists(output) && !link(output), "Destination file already exists.");
            File f(output, true);
            r.stream(m, f.f, nullptr, cb, done, r.info.bytes);
            f.close();
        }
        increment(done, m.bytes);
    }
    advance(cb, done, r.info.bytes, "Publishing");
    publish(pending.path, dest);
    pending.path.clear();
    return r.info;
}
void extractFile(const fs::path &path, const std::string &relative, const fs::path &dest, const Progress &cb)
{
    Reader r(path);
    auto n = std::string(prefix) + relative;
    auto m =
        std::find_if(r.info.members.begin(), r.info.members.end(), [&](const auto &x) { return x.name == n; });
    require(m != r.info.members.end(), "No such project file in the package.");
    Staging stage(dest);
    require(m->bytes <= fs::space(stage.path).available, "Insufficient free space for the recovered file.");
    auto output = stage.path / "member";
    File f(output, true);
    r.stream(*m, f.f, nullptr, cb, 0, m->bytes);
    f.close();
    advance(cb, m->bytes, m->bytes, "Publishing");
    publish(output, dest);
}
std::string requirements(const fs::path &path)
{
    Reader r(path);
    const auto it = std::find_if(r.info.members.begin(), r.info.members.end(),
                                 [](const auto &m) { return m.name == transfer; });
    require(it != r.info.members.end() && it->bytes <= maximumReceipt, "Invalid transfer report.");
    std::string text;
    text.reserve(size_t(it->bytes));
    r.stream(*it, nullptr, &text, {}, 0, it->bytes);
    return text;
}
} // namespace undercut::pack
