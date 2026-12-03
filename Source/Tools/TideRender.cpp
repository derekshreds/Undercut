// Offline companion. The detector, timing, gain interpolation and channel linking come from Tide Rider.
#include "../../Plugins/RiderKernel.h"
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <locale>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <stdio.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace
{
namespace fs = std::filesystem;
using Byte = std::uint8_t;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
using studio::rider::Settings;
constexpr size_t block = 4096;
constexpr U32 marker = std::numeric_limits<U32>::max();
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
volatile std::sig_atomic_t interrupted = 0;
void onSignal(int) { interrupted = 1; }
#if defined(_WIN32)
std::atomic<bool> winInterrupted{false};
BOOL WINAPI interruptConsole(DWORD event)
{
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT)
    {
        winInterrupted.store(true);
        return TRUE;
    }
    return FALSE;
}
#endif
struct Cancelled
{
};
void checkCancel()
{
    if (interrupted
#if defined(_WIN32)
        || winInterrupted.load(std::memory_order_relaxed)
#endif
    )
        throw Cancelled{};
}
void require(bool condition, const std::string &message)
{
    if (!condition)
        throw std::runtime_error(message);
}
std::uint16_t u16(const Byte *p) { return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8); }
U32 u32(const Byte *p) { return U32(p[0]) | (U32(p[1]) << 8) | (U32(p[2]) << 16) | (U32(p[3]) << 24); }
U64 u64(const Byte *p) { return U64(u32(p)) | (U64(u32(p + 4)) << 32); }
void little16(std::ostream &f, unsigned v)
{
    char b[2] = {char(v), char(v >> 8)};
    f.write(b, 2);
}
void bytes32(Byte *p, U32 v)
{
    for (int i = 0; i < 4; ++i)
        p[i] = Byte(v >> (8 * i));
}
void little32(std::ostream &f, U32 v)
{
    Byte b[4];
    bytes32(b, v);
    f.write(reinterpret_cast<const char *>(b), 4);
}
void little64(std::ostream &f, U64 v)
{
    little32(f, U32(v));
    little32(f, U32(v >> 32));
}
bool tag(const Byte *p, const char *id) { return std::memcmp(p, id, 4) == 0; }

struct Wave
{
    unsigned channels = 0, rate = 0;
    U64 frames = 0;
    explicit Wave(const fs::path &path) : file(path, std::ios::binary), label(path.u8string())
    {
        verify(bool(file), "could not open input");
        const U64 length = fs::file_size(path);
        std::array<Byte, 40> buf{};
        auto at = [&](U64 pos, size_t size)
        {
            verify(pos <= length && size <= length - pos, "truncated WAV");
            file.seekg(std::streamoff(pos));
            file.read(reinterpret_cast<char *>(buf.data()), std::streamsize(size));
            verify(bool(file), "could not read WAV metadata");
        };
        at(0, 12);
        const bool large = tag(buf.data(), "RF64");
        verify((large || tag(buf.data(), "RIFF")) && tag(buf.data() + 8, "WAVE"), "expected RIFF or RF64 WAVE");
        const U64 declared = u32(buf.data() + 4);
        U64 end = declared + 8, next = 12, largeData = 0;
        if (large)
        {
            verify(declared == marker, "invalid RF64 header");
            at(next, 36);
            verify(tag(buf.data(), "ds64") && u32(buf.data() + 4) >= 28, "missing RF64 size metadata");
            const auto container = u64(buf.data() + 8);
            verify(container >= 40 && container <= length - 8, "invalid RF64 extent");
            end = container + 8;
            largeData = u64(buf.data() + 16);
            const U64 size = u32(buf.data() + 4);
            next += 8 + size + (size & 1);
        }
        verify(end >= next && end <= length, "truncated RIFF extent");
        bool fmt = false, data = false;
        U64 audio = 0, bytes = 0;
        while (next < end)
        {
            checkCancel();
            verify(end - next >= 8, "truncated chunk header");
            at(next, 8);
            const bool isFmt = tag(buf.data(), "fmt "), isData = tag(buf.data(), "data");
            U64 size = u32(buf.data() + 4);
            if (large && size == marker)
            {
                verify(isData, "unsupported extra RF64 size-table entry");
                size = largeData;
            }
            next += 8;
            verify(size <= end - next && (size & 1) <= end - next - size, "truncated or unpadded chunk");
            if (isFmt)
            {
                verify(!fmt && size >= 16, "invalid format chunk");
                at(next, size_t(std::min<U64>(size, 40)));
                unsigned format = u16(buf.data());
                channels = u16(buf.data() + 2);
                rate = u32(buf.data() + 4);
                width = u16(buf.data() + 14);
                if (format == 0xfffe)
                {
                    static constexpr Byte guidTail[]{0, 0, 16, 0, 128, 0, 0, 170, 0, 56, 155, 113};
                    verify(size >= 40 && u16(buf.data() + 16) >= 22 && u16(buf.data() + 16) <= size - 18 &&
                               std::memcmp(buf.data() + 28, guidTail, sizeof(guidTail)) == 0,
                           "invalid extensible WAV format");
                    const auto valid = u16(buf.data() + 18);
                    verify(valid == 0 || valid == width, "unsupported packed valid-bit count");
                    format = u32(buf.data() + 24);
                }
                floating = format == 3;
                verify((format == 1 && (width == 16 || width == 24 || width == 32)) ||
                           (floating && width == 32),
                       "expected 16/24/32-bit PCM or 32-bit IEEE float");
                verify((channels == 1 || channels == 2) && rate >= 4000 && rate <= 768000,
                       "expected mono/stereo at 4–768 kHz");
                align = channels * (width / 8);
                verify(u16(buf.data() + 12) == align && u32(buf.data() + 8) == rate * align,
                       "incorrect WAV byte rate or frame width");
                fmt = true;
            }
            else if (isData)
            {
                verify(!data, "multiple audio data chunks");
                data = true;
                audio = next;
                bytes = size;
            }
            next += size + (size & 1);
        }
        verify(fmt && data && bytes % align == 0, "missing or misaligned WAV audio");
        frames = remaining = bytes / align;
        file.seekg(std::streamoff(audio));
        verify(bool(file), "cannot seek to audio");
        scratch.resize(block * align);
    }
    size_t read(float *decoded, size_t wanted)
    {
        const size_t n = size_t(std::min<U64>(wanted, remaining));
        if (!n)
            return 0;
        file.read(reinterpret_cast<char *>(scratch.data()), std::streamsize(n * align));
        verify(bool(file), "short audio read");
        const auto stride = width / 8;
        const unsigned count = unsigned(n) * channels;
        for (unsigned i = 0; i < count; ++i)
        {
            const auto *p = scratch.data() + i * stride;
            if (floating)
            {
                const U32 bits = u32(p);
                std::memcpy(decoded + i, &bits, 4);
                verify(std::isfinite(decoded[i]), "audio contains a nonfinite sample");
            }
            else
            {
                const U32 raw = stride == 2   ? u16(p)
                                : stride == 3 ? (U32(p[0]) | (U32(p[1]) << 8) | (U32(p[2]) << 16))
                                              : u32(p);
                const U64 sign = U64(1) << (width - 1);
                const auto value = std::int64_t(raw) - ((raw & sign) ? std::int64_t(sign * 2) : 0);
                decoded[i] = float(double(value) / double(sign));
            }
        }
        remaining -= n;
        return n;
    }

  private:
    std::ifstream file;
    std::string label;
    unsigned width = 0, align = 0;
    U64 remaining = 0;
    bool floating = false;
    std::vector<Byte> scratch;
    void verify(bool ok, const char *issue) const
    {
        if (!ok)
            throw std::runtime_error(label + " — " + issue);
    }
};

void header(std::ostream &f, const Wave &input)
{
    const U32 align = input.channels * 4;
    require(input.frames <= (std::numeric_limits<U64>::max() - 84) / align, "Output is too large.");
    const U64 bytes = input.frames * align;
    const bool large = bytes > marker - 48;
    f.write(large ? "RF64" : "RIFF", 4);
    little32(f, large ? marker : U32(bytes + 48));
    f.write("WAVE", 4);
    if (large)
    {
        f.write("ds64", 4);
        little32(f, 28);
        little64(f, bytes + 84);
        little64(f, bytes);
        little64(f, input.frames);
        little32(f, 0);
    }
    f.write("fmt ", 4);
    little32(f, 16);
    little16(f, 3);
    little16(f, input.channels);
    little32(f, input.rate);
    little32(f, input.rate * align);
    little16(f, align);
    little16(f, 32);
    f.write("fact", 4);
    little32(f, 4);
    little32(f, U32(std::min<U64>(input.frames, marker)));
    f.write("data", 4);
    little32(f, large ? marker : U32(bytes));
}

struct Stage
{
    fs::path directory, wav;
    explicit Stage(const fs::path &output)
    {
        auto parent = output.parent_path();
        if (parent.empty())
            parent = fs::current_path();
        require(fs::is_directory(parent), "Output directory does not exist.");
        std::random_device random;
        for (int i = 0; i < 8; ++i)
        {
            std::ostringstream name;
            name << ".tide-render-" << std::hex << random() << '-' << random();
            const auto candidate = parent / fs::path(name.str());
            if (fs::create_directory(candidate))
            {
                directory = candidate;
                wav = directory / "audio.wav";
                return;
            }
        }
        throw std::runtime_error("Could not reserve temporary output.");
    }
    ~Stage()
    {
        std::error_code ec;
        fs::remove(wav, ec);
        fs::remove(directory, ec);
    }
    void publish(const fs::path &target)
    {
#if defined(_WIN32)
        if (!MoveFileExW(wav.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
            throw std::system_error(int(GetLastError()), std::system_category(),
                                    "Could not publish a new output");
#elif defined(__APPLE__)
        if (renamex_np(wav.c_str(), target.c_str(), RENAME_EXCL) != 0)
            throw std::system_error(errno, std::generic_category(), "Could not publish a new output");
#elif defined(__linux__) && defined(SYS_renameat2)
        if (syscall(SYS_renameat2, AT_FDCWD, wav.c_str(), AT_FDCWD, target.c_str(), 1) == 0)
            return;
        if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP)
            throw std::system_error(errno, std::generic_category(), "Could not publish a new output");
        fs::create_hard_link(wav, target);
#else
        fs::create_hard_link(wav, target);
#endif
    }
};

struct Options
{
    fs::path input, bed, output;
    Settings rider;
    bool help = false;
};
struct Parameter
{
    const char *option;
    double Settings::*member;
    double minimum, maximum;
};
constexpr Parameter parameters[] = {
    {"--target", &Settings::target, -48, -6},     {"--offset", &Settings::offset, -18, 18},
    {"--boost", &Settings::boost, 0, 24},         {"--cut", &Settings::cut, 0, 30},
    {"--response", &Settings::speedMs, 80, 5000}, {"--gate", &Settings::gate, -80, -24},
    {"--hold", &Settings::holdMs, 0, 4000},       {"--amount", &Settings::depth, 0, 100},
    {"--trim", &Settings::trim, -18, 18}};
void help()
{
    std::cout << "Tide Render — offline level riding\n\n"
                 "Tide Render --input lead.wav --output new.wav [--bed music.wav]\n\n"
                 "  --target    Fixed target or fallback, -48..-6 LUFS (default -20)\n"
                 "  --offset    Level above the music bed, -18..18 LU (3)\n"
                 "  --boost     Maximum gain increase, 0..24 dB (6)\n"
                 "  --cut       Maximum gain reduction, 0..30 dB (9)\n"
                 "  --response  Response time, 80..5000 ms (700)\n"
                 "  --gate      Activity threshold, -80..-24 LUFS (-50)\n"
                 "  --hold      Pause hold, 0..4000 ms (400)\n"
                 "  --amount    Ride amount, 0..100 percent (75)\n"
                 "  --trim      Output trim, -18..18 dB (0)\n\n"
                 "Mono or stereo PCM16/24/32 or float32 WAV input; new float32 WAV output.\n"
                 "The optional bed shares the input rate and starts at frame zero. A quiet or\n"
                 "finished bed returns the rider to its fixed target. Ctrl+C cancels the render.\n";
}
Options parse(const std::vector<fs::path> &args)
{
    Options o;
    std::set<std::string> seen;
    if (args.size() == 1 && (args[0] == "--help" || args[0] == "-h"))
    {
        o.help = true;
        return o;
    }
    for (size_t i = 0; i < args.size(); ++i)
    {
        const auto key = args[i].u8string();
        require(seen.insert(key).second, "Repeated option " + key);
        require(++i < args.size(), "Missing value for " + key);
        if (key == "--input")
        {
            o.input = args[i];
            continue;
        }
        if (key == "--bed")
        {
            o.bed = args[i];
            continue;
        }
        if (key == "--output")
        {
            o.output = args[i];
            continue;
        }
        const auto param = std::find_if(std::begin(parameters), std::end(parameters),
                                        [&](const auto &p) { return key == p.option; });
        require(param != std::end(parameters), "Unknown option " + key);
        double value = 0;
        const auto text = args[i].u8string();
        std::istringstream number(text);
        number.imbue(std::locale::classic());
        number >> std::noskipws >> value;
        require(number && number.eof() && std::isfinite(value) && value >= param->minimum &&
                    value <= param->maximum,
                "Invalid value for " + key + " (use --help for range)");
        o.rider.*(param->member) = value;
    }
    require(!o.input.empty() && !o.output.empty(), "Supply --input and --output (see --help).");
    o.rider.relative = !o.bed.empty();
    return o;
}
void render(const Options &o)
{
    require(!fs::exists(fs::symlink_status(o.output)), "Output already exists. Choose a new WAV path.");
    Wave main(o.input);
    std::unique_ptr<Wave> bed;
    if (!o.bed.empty())
    {
        bed = std::make_unique<Wave>(o.bed);
        require(bed->rate == main.rate, "Bed and input sample rates must match.");
    }
    Stage stage(o.output);
    std::ofstream output(stage.wav, std::ios::binary);
    require(bool(output), "Could not create a staged WAV.");
    header(output, main);
    studio::rider::Kernel kernel;
    kernel.prepare(main.rate);
    kernel.reset(o.rider.trim);
    std::array<float, block * 2> programme{}, key{};
    std::array<Byte, block * 2 * 4> encoded{};
    for (U64 done = 0; done < main.frames;)
    {
        checkCancel();
        const auto n = main.read(programme.data(), block);
        const unsigned keys = bed ? bed->channels : 0;
        const auto keyFrames = bed ? bed->read(key.data(), n) : 0;
        for (size_t i = 0; i < n; ++i)
        {
            const float *p = &programme[i * main.channels];
            const float *k = key.data() + i * keys;
            const float gain =
                kernel.process(p[0], main.channels == 2 ? p[1] : 0.f, main.channels, i < keyFrames ? k[0] : 0.f,
                               i < keyFrames && keys == 2 ? k[1] : 0.f, keys, o.rider);
            for (unsigned ch = 0; ch < main.channels; ++ch)
            {
                const float y = p[ch] * gain;
                if (!std::isfinite(y))
                    throw std::runtime_error("Output exceeds float32 headroom.");
                U32 bits;
                std::memcpy(&bits, &y, 4);
                bytes32(encoded.data() + (i * main.channels + ch) * 4, bits);
            }
        }
        output.write(reinterpret_cast<const char *>(encoded.data()), std::streamsize(n * main.channels * 4));
        require(bool(output), "Could not write audio. Check disk space.");
        done += n;
    }
    output.close();
    require(bool(output), "Could not finish WAV output.");
    checkCancel();
    stage.publish(o.output);
    std::cout << "Rendered " << main.frames << " frames at " << main.rate << " Hz, " << main.channels
              << " channel(s).\n";
}
template <class Char> int run(int argc, Char **argv)
{
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
#if defined(_WIN32)
    SetConsoleCtrlHandler(interruptConsole, TRUE);
#endif
    try
    {
        std::vector<fs::path> args(argv + 1, argv + argc);
        if (args.empty())
        {
            help();
            return 2;
        }
        const auto opts = parse(args);
        if (opts.help)
        {
            help();
            return 0;
        }
        render(opts);
        return 0;
    }
    catch (Cancelled &)
    {
        std::cerr << "Render canceled.\n";
        return 130;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Tide Render: " << e.what() << '\n';
        return 1;
    }
}
} // namespace
#if defined(_WIN32)
int wmain(int argc, wchar_t **argv) { return run(argc, argv); }
#else
int main(int argc, char **argv) { return run(argc, argv); }
#endif
