#include "../Transfer/Package.h"
#include <csignal>
#include <iostream>
#include <vector>
namespace
{
volatile std::sig_atomic_t interrupted = 0;
void stop(int) { interrupted = 1; }
int tool(const std::vector<std::filesystem::path> &args)
{
    using namespace undercut::pack;
    if (args.size() == 2 && args[1] == "--help")
    {
        std::cout << "Undercut Unpack\n  info PACKAGE [--list]\n  requirements PACKAGE\n"
                     "  verify PACKAGE\n  extract PACKAGE NEW_PROJECT_DIRECTORY\n  get PACKAGE "
                     "PROJECT_RELATIVE_FILE NEW_FILE\n";
        return 0;
    }
    if (args.size() < 3)
        throw std::runtime_error("Use --help for the command syntax.");
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    auto progress = [](auto, auto, const auto &) { return !interrupted; };
    Contents c;
    if (args[1] == "info" && (args.size() == 3 || (args.size() == 4 && args[3] == "--list")))
    {
        c = inspect(args[2]);
        if (args.size() == 4)
            for (const auto &f : c.members)
                std::cout << f.bytes << '\t' << f.sha256 << '\t' << f.name << '\n';
    }
    else if (args[1] == "requirements" && args.size() == 3)
    {
        std::cout << requirements(args[2]) << '\n';
        return 0;
    }
    else if (args[1] == "verify" && args.size() == 3)
        c = verify(args[2], progress);
    else if (args[1] == "extract" && args.size() == 4)
    {
        c = extract(args[2], args[3], progress);
        std::cout << (args[3] / std::filesystem::u8path(c.manifest)).u8string() << '\n';
    }
    else if (args[1] == "get" && args.size() == 5)
    {
        extractFile(args[2], args[3].generic_u8string(), args[4], progress);
        std::cout << args[4].u8string() << '\n';
        return 0;
    }
    else
        throw std::runtime_error("Unknown command or argument count. Use --help.");
    std::cout << "Manifest\t" << c.manifest << "\nProfile\t" << c.profile << "\nMissing or changed assets\t"
              << (c.incomplete ? "yes" : "no") << "\nMembers\t" << c.members.size() << "\nUncompressed bytes\t"
              << c.bytes << '\n';
    return 0;
}
} // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    try
    {
        std::vector<std::filesystem::path> args;
        for (int i = 0; i < argc; ++i)
            args.emplace_back(argv[i]);
        return tool(args);
    }
    catch (const std::exception &e)
    {
        std::cerr << "Undercut Unpack: " << e.what() << '\n';
        return interrupted ? 130 : 1;
    }
}
