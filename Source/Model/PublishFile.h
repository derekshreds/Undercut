#pragma once
#include <filesystem>
#include <juce_core/juce_core.h>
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
// The staging file is a sibling of the destination. An existing user file always wins the race.
inline bool publishNewFile(const juce::File &staging, const juce::File &destination)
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
} // namespace studio
