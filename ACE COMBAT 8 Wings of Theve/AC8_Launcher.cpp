#include <windows.h>

#include <string>

namespace
{

constexpr wchar_t gameRelativeFolder[] = L"Game\\Binaries\\Win64\\";
constexpr wchar_t gameExecutable[] = L"AceCombat8.exe";

std::wstring OwnFolder()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length < path.size())
        {
            path.resize(length);
            break;
        }
        path.resize(path.size() * 2);
    }
    return path.substr(0, path.find_last_of(L'\\') + 1);
}

const wchar_t* ArgumentsAfterProgram(const wchar_t* commandLine)
{
    bool quoted = false;
    for (; *commandLine; ++commandLine)
    {
        if (*commandLine == L'"')
            quoted = !quoted;
        else if (!quoted && (*commandLine == L' ' || *commandLine == L'\t'))
            break;
    }
    while (*commandLine == L' ' || *commandLine == L'\t')
        ++commandLine;
    return commandLine;
}

}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    const std::wstring folder = OwnFolder() + gameRelativeFolder;
    const std::wstring game = folder + gameExecutable;
    std::wstring commandLine = L"\"" + game + L"\" " + ArgumentsAfterProgram(GetCommandLineW());

    STARTUPINFOW startup{ sizeof(startup) };
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(game.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup,
                        &process))
    {
        const std::wstring message = L"Could not start " + game + L" (error " + std::to_wstring(GetLastError()) + L").";
        MessageBoxW(nullptr, message.c_str(), L"ACE COMBAT 8", MB_OK | MB_ICONERROR);
        return 1;
    }
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}
