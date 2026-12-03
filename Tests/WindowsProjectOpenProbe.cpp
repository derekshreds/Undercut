#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
namespace fs = std::filesystem;
constexpr auto classes = L"Software\\Classes\\";
constexpr auto project = L"audio.undercut.Project";
constexpr auto portable = L"audio.undercut.PortableProject";
constexpr auto fixtureProgId = L"UndercutFixture.KeepAnotherEditor";
struct ProjectType { const wchar_t* extension; const wchar_t* progId; };
constexpr std::array associations{
    ProjectType{L".undercut", project}, ProjectType{L".undercutpack", portable}
};

void check(bool condition, const char* reason)
{
    if (!condition) throw std::runtime_error(reason);
}

struct RegistryValue
{
    LSTATUS status = ERROR_FILE_NOT_FOUND;
    DWORD type = REG_NONE;
    std::wstring text;
    bool operator==(const RegistryValue& other) const
    {
        return status == other.status && type == other.type && text == other.text;
    }
};

RegistryValue read(const std::wstring& key, const wchar_t* name)
{
    RegistryValue value;
    DWORD size = 0;
    value.status = RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_ANY | RRF_NOEXPAND,
                                &value.type, nullptr, &size);
    if (value.status != ERROR_SUCCESS || size == 0) return value;
    value.text.resize((size + sizeof(wchar_t) - 1) / sizeof(wchar_t));
    value.status = RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_ANY | RRF_NOEXPAND,
                                &value.type, value.text.data(), &size);
    while (!value.text.empty() && value.text.back() == L'\0') value.text.pop_back();
    return value;
}

std::wstring commandKey(const wchar_t* progId)
{
    return std::wstring(classes) + progId + L"\\shell\\open\\command";
}

std::wstring openWithKey(const ProjectType& type)
{
    return std::wstring(classes) + type.extension + L"\\OpenWithProgids";
}

void waitFor(HANDLE process)
{
    check(process != nullptr, "The Windows process did not start.");
    if (WaitForSingleObject(process, 30000) != WAIT_OBJECT_0)
    {
        TerminateProcess(process, 1);
        CloseHandle(process);
        throw std::runtime_error("The Windows process did not finish.");
    }
    DWORD exit = 1;
    const auto readExit = GetExitCodeProcess(process, &exit);
    CloseHandle(process);
    check(readExit && exit == 0, "The Windows process reported a failure.");
}

void run(const fs::path& helper, const wchar_t* operation)
{
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    auto command = L"\"" + helper.native() + L"\" " + operation;
    if (!CreateProcessW(helper.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process))
        throw std::system_error(int(GetLastError()), std::system_category(), "Start the installed project-file helper");
    CloseHandle(process.hThread);
    waitFor(process.hProcess);
}

fs::path proofFile(const fs::path& document) { return document.native() + L".opened"; }

void openDocument(const fs::path& folder, const ProjectType& type)
{
    const auto file = folder / (std::wstring(L"Étoile bass & drums 日本語") + type.extension);
    std::ofstream(file, std::ios::binary) << "Fixture, written only for native shell dispatch";
    SHELLEXECUTEINFOW open{};
    open.cbSize = sizeof(open);
    open.fMask = SEE_MASK_CLASSNAME | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    open.lpVerb = L"open";
    open.lpFile = file.c_str();
    open.lpClass = type.progId;
    open.nShow = SW_HIDE;
    check(ShellExecuteExW(&open) != FALSE, "Explorer could not dispatch the registered open command.");
    waitFor(open.hProcess);
    std::ifstream observed(proofFile(file), std::ios::binary);
    const auto& expected = file.native();
    std::wstring result(expected.size(), L'\0');
    observed.read(reinterpret_cast<char*>(result.data()), std::streamsize(result.size() * sizeof(wchar_t)));
    check(observed.good() && result == expected && observed.peek() == std::char_traits<char>::eof(),
          "Explorer changed the full Unicode project path or the launch argument count.");
}

struct Fixture
{
    fs::path folder, first, second;
    std::array<bool, associations.size()> markers{};
    ~Fixture()
    {
        for (const auto* tool : {&first, &second})
        {
            try { if (fs::is_regular_file(*tool)) run(*tool, L"--unregister"); }
            catch (...) {}
        }
        for (size_t i = 0; i < associations.size(); ++i)
            if (markers[i]) RegDeleteKeyValueW(HKEY_CURRENT_USER, openWithKey(associations[i]).c_str(), fixtureProgId);
        std::error_code ignored;
        if (!folder.empty()) fs::remove_all(folder, ignored);
    }
};

fs::path copyPair(const fs::path& destination, const fs::path& installedTool, const fs::path& fixture)
{
    const auto tool = destination / L"Tools" / L"Undercut Project Files.exe";
    fs::create_directories(tool.parent_path());
    fs::copy_file(installedTool, tool);
    fs::copy_file(fixture, destination / L"Undercut.exe");
    return tool;
}

void verify(const fs::path& installedTool, const fs::path& self)
{
    for (const auto& type : associations)
        check(read(commandKey(type.progId), nullptr).status != ERROR_SUCCESS &&
              read(openWithKey(type), type.progId).status != ERROR_SUCCESS &&
              read(openWithKey(type), fixtureProgId).status != ERROR_SUCCESS,
              "Use a clean test account or offline Wine prefix for the registry fixture.");
    Fixture state;
    const auto folder = fs::temp_directory_path() / (L"Undercut Explorer fixture " + std::to_wstring(GetCurrentProcessId()) +
                                                      L" " + std::to_wstring(GetTickCount64()));
    check(fs::create_directory(folder), "Could not create the private fixture folder.");
    state.folder = folder;
    state.first = copyPair(folder / L"First studio Étoile", installedTool, self);
    state.second = copyPair(folder / L"Moved studio 日本語", installedTool, self);
    const auto fullCommand = [](const fs::path& tool) {
        return L"\"" + (tool.parent_path().parent_path() / L"Undercut.exe").native() + L"\" \"%1\"";
    };
    std::array<RegistryValue, associations.size()> defaults;
    for (size_t i = 0; i < associations.size(); ++i)
    {
        defaults[i] = read(std::wstring(classes) + associations[i].extension, nullptr);
        check(RegSetKeyValueW(HKEY_CURRENT_USER, openWithKey(associations[i]).c_str(), fixtureProgId,
                             REG_NONE, nullptr, 0) == ERROR_SUCCESS, "Could not create the other editor fixture.");
        state.markers[i] = true;
    }

    run(state.first, L"--register");
    run(state.first, L"--register");
    run(state.second, L"--unregister");
    check(read(commandKey(project), nullptr).text == fullCommand(state.first) &&
          read(commandKey(portable), nullptr).text == fullCommand(state.first),
          "Repeated registration or removal from a different package altered the active handler.");
    run(state.second, L"--register");
    run(state.first, L"--unregister");
    for (const auto& type : associations)
    {
        const auto registration = read(openWithKey(type), type.progId);
        check(registration.status == ERROR_SUCCESS && registration.type == REG_NONE &&
              read(commandKey(type.progId), nullptr).text == fullCommand(state.second),
              "The moved package lost one of the per-user Open with entries.");
        openDocument(folder, type);
    }
    run(state.second, L"--unregister");
    run(state.second, L"--unregister");
    for (size_t i = 0; i < associations.size(); ++i)
    {
        const auto& type = associations[i];
        const auto noDefaultChange = defaults[i] == read(std::wstring(classes) + type.extension, nullptr);
        const auto otherEditor = read(openWithKey(type), fixtureProgId);
        check(noDefaultChange && otherEditor.status == ERROR_SUCCESS && otherEditor.type == REG_NONE &&
              read(openWithKey(type), type.progId).status != ERROR_SUCCESS &&
              read(commandKey(type.progId), nullptr).status != ERROR_SUCCESS,
              "Unregister changed a default or removed another editor's Open with value.");
    }
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 2)
    {
        const auto file = fs::path(argv[1]);
        const auto& name = file.native();
        std::ofstream output(proofFile(file), std::ios::binary);
        output.write(reinterpret_cast<const char*>(name.data()), std::streamsize(name.size() * sizeof(wchar_t)));
        return output.good() ? 0 : 1;
    }
    if (argc != 3 || std::wstring(argv[1]) != L"--verify") return 2;
    try
    {
        verify(fs::absolute(argv[2]), fs::absolute(argv[0]));
        std::cout << "PASS Windows Open with registration, four Unicode shell launches, relocation and ownership-safe removal\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
