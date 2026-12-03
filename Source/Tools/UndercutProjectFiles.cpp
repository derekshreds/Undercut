#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <array>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace
{
constexpr auto classes = L"Software\\Classes\\";
struct ProjectType
{
    const wchar_t* progId;
    const wchar_t* description;
};
constexpr ProjectType session{L"audio.undercut.Project", L"Undercut Project"};
constexpr ProjectType portable{L"audio.undercut.PortableProject", L"Undercut Portable Project"};
constexpr std::array types{session, portable};
struct Association
{
    const wchar_t* extension;
    size_t type;
};
constexpr std::array associations{
    Association{L".undercut", 0}, Association{L".undercutpack", 1}
};

std::filesystem::path executable()
{
    std::wstring name(256, L'\0');
    for (;;)
    {
        const auto size = GetModuleFileNameW(nullptr, name.data(), DWORD(name.size()));
        if (size == 0) throw std::system_error(int(GetLastError()), std::system_category(), "Locate the tool");
        if (size < name.size()) return std::filesystem::path(name.substr(0, size));
        name.resize(name.size() * 2);
    }
}

std::wstring classKey(const ProjectType& type) { return std::wstring(classes) + type.progId; }
std::wstring commandKey(const ProjectType& type) { return classKey(type) + L"\\shell\\open\\command"; }
std::wstring openWithKey(const Association& entry) { return std::wstring(classes) + entry.extension + L"\\OpenWithProgids"; }

void requireRegistry(LSTATUS status)
{
    if (status != ERROR_SUCCESS)
        throw std::system_error(int(status), std::system_category(), "Update Windows Open with registration");
}

void writeText(const std::wstring& key, const std::wstring& value)
{
    requireRegistry(RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, REG_SZ, value.c_str(),
                                   DWORD((value.size() + 1) * sizeof(wchar_t))));
}

std::wstring readCommand(const ProjectType& type)
{
    const auto key = commandKey(type);
    DWORD bytes = 0;
    auto result = RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, nullptr, &bytes);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return {};
    requireRegistry(result);
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    requireRegistry(RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value.data(), &bytes));
    if (const auto end = value.find(L'\0'); end != std::wstring::npos) value.resize(end);
    return value;
}

void applyRegistration(const std::wstring& app, const std::wstring& command, bool install)
{
    if (install)
    {
        for (const auto& type : types)
        {
            writeText(classKey(type), type.description);
            writeText(classKey(type) + L"\\DefaultIcon", L"\"" + app + L"\",0");
            writeText(commandKey(type), command);
        }
        for (const auto& entry : associations)
            requireRegistry(RegSetKeyValueW(HKEY_CURRENT_USER, openWithKey(entry).c_str(), types[entry.type].progId,
                                           REG_NONE, nullptr, 0));
    }
    else
    {
        std::array<bool, types.size()> owned{};
        for (size_t i = 0; i < types.size(); ++i) owned[i] = readCommand(types[i]) == command;
        for (const auto& entry : associations)
        {
            if (!owned[entry.type]) continue;
            const auto status = RegDeleteKeyValueW(HKEY_CURRENT_USER, openWithKey(entry).c_str(), types[entry.type].progId);
            if (status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND) requireRegistry(status);
        }
        for (size_t i = 0; i < types.size(); ++i)
            if (owned[i]) requireRegistry(RegDeleteTreeW(HKEY_CURRENT_USER, classKey(types[i]).c_str()));
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

constexpr auto title = L"Undercut project files";
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int argc = 0;
    const std::unique_ptr<LPWSTR, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &argc), &LocalFree);
    if (!args) return 1;
    const bool interactive = argc == 1;
    const auto option = argc == 2 ? std::wstring(args.get()[1]) : std::wstring{};
    if (!interactive && option != L"--register" && option != L"--unregister") return 2;

    try
    {
        const auto app = executable().parent_path().parent_path() / L"Undercut.exe";
        const auto command = L"\"" + app.native() + L"\" \"%1\"";
        bool install = option == L"--register";
        if (interactive)
        {
            const bool registered = readCommand(session) == command || readCommand(portable) == command;
            const auto choice = registered
                ? MessageBoxW(nullptr, L"Yes updates this copy in Open with.\nNo removes it from Open with.", title,
                              MB_YESNOCANCEL | MB_ICONQUESTION)
                : MessageBoxW(nullptr, L"Add this copy of Undercut to Open with for project files and portable archives?",
                              title, MB_OKCANCEL | MB_ICONQUESTION);
            if (choice == 0 || choice == IDCANCEL) return 0;
            install = choice != IDNO;
        }
        if (install && !std::filesystem::is_regular_file(app))
            throw std::runtime_error("Extract the complete Undercut package before running this tool.");
        applyRegistration(app.native(), command, install);
        if (interactive)
            MessageBoxW(nullptr, install ? L"Use Open with > Undercut in File Explorer." : L"This copy was removed from Open with.",
                        title, MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    catch (const std::exception& error)
    {
        if (interactive)
            MessageBoxA(nullptr, error.what(), "Undercut project files", MB_OK | MB_ICONERROR);
        return 1;
    }
}
