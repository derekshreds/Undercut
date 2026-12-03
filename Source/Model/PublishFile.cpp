#include "PublishFile.h"
#include <filesystem>
#if JUCE_MAC
#include <stdio.h>
#elif JUCE_LINUX
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace studio
{
bool publishNewFile(const juce::File &staging, const juce::File &destination)
{
#if JUCE_MAC
    return ::renamex_np(staging.getFullPathName().toRawUTF8(), destination.getFullPathName().toRawUTF8(),
                        RENAME_EXCL) == 0;
#elif JUCE_WINDOWS
    return MoveFileExW(staging.getFullPathName().toWideCharPointer(),
                       destination.getFullPathName().toWideCharPointer(), MOVEFILE_WRITE_THROUGH) != 0;
#elif JUCE_LINUX && defined(SYS_renameat2)
    return ::syscall(SYS_renameat2, AT_FDCWD, staging.getFullPathName().toRawUTF8(), AT_FDCWD,
                     destination.getFullPathName().toRawUTF8(), RENAME_NOREPLACE) == 0;
#else
    std::error_code error;
    std::filesystem::create_hard_link(std::filesystem::u8path(staging.getFullPathName().toRawUTF8()),
                                      std::filesystem::u8path(destination.getFullPathName().toRawUTF8()),
                                      error);
    return !error;
#endif
}

juce::File freshChild(const juce::File &parent, const juce::String &prefix, const juce::String &suffix)
{
    for (int attempt = 0; attempt < 64; ++attempt)
    {
        const auto candidate = parent.getChildFile(prefix + juce::Uuid().toString().substring(0, 8) + suffix);
        if (!candidate.exists()) return candidate;
    }
    return parent.getChildFile(prefix + juce::Uuid().toString() + suffix);
}

bool longPathsAvailable()
{
#if JUCE_WINDOWS
    // True only when this program's manifest opts in and the PC's LongPathsEnabled policy is on.
    static const bool available = []
    {
        using Query = BOOLEAN(WINAPI *)();
        const auto ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto query = ntdll ? reinterpret_cast<Query>(GetProcAddress(ntdll, "RtlAreLongPathsEnabled")) : nullptr;
        return query != nullptr && query() != FALSE;
    }();
    return available;
#else
    return true;
#endif
}

juce::String pathLengthProblem(const juce::File &folder, int depth)
{
    constexpr int windowsPathLimit = 259;
    const int needed = folder.getFullPathName().length() + 1 + depth;
    if (needed <= windowsPathLimit || longPathsAvailable()) return {};
    const int room = windowsPathLimit - 1 - depth;
    juce::String message;
    message << "Windows limits file paths to " << windowsPathLimit << " characters, and files here could need "
            << needed << ". ";
    if (room >= 20)
        message << "Use a folder whose path is at most " << room << " characters, such as C:\\Music\\Undercut, ";
    else
        message << "Use a folder with a much shorter path, ";
    return message + "or turn on long paths in Windows.";
}
} // namespace studio
