#include "stdafx.h"
#include <windows.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#if !defined(_M_IX86)
#error To the Moon (mkxp) is a 32-bit game. Compile this project as x86.
#endif

namespace fs = std::filesystem;

namespace
{
    constexpr int BaseWidth = 640;
    constexpr int BaseHeight = 480;
    constexpr int TileSize = 32;
    constexpr int MaxTileColumns = 127;
    constexpr const wchar_t* ScriptName = L"ToTheMoon_ARFix.rb";
    constexpr const char* WidthVariable = "TTM_ARFIX_WIDTH";

    HMODULE thisModule = nullptr;
    fs::path fixFolder;

    struct Settings
    {
        int width = 0;
        int height = 0;
    } settings;

    struct Patch
    {
        std::uint8_t* address;
        std::uint32_t value;
        size_t size;
    };

    namespace Image
    {
        struct Range { std::uint8_t* begin; std::uint8_t* end; };

        Range Executable()
        {
            auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            return { base, base + nt->OptionalHeader.SizeOfImage };
        }

        std::vector<std::uint8_t*> Find(const std::vector<int>& pattern)
        {
            std::vector<std::uint8_t*> hits;
            const auto [begin, end] = Executable();
            for (auto* p = begin; p + pattern.size() <= end; ++p) {
                if (std::equal(pattern.begin(), pattern.end(), p, [](int want, std::uint8_t have) { return want < 0 || want == have; })) {
                    hits.push_back(p);
                }
            }
            return hits;
        }

        void Write(std::uint8_t* address, std::uint32_t value, size_t size)
        {
            DWORD old;
            VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &old);
            std::memcpy(address, &value, size);
            VirtualProtect(address, size, old, &old);
        }
    }

    namespace Sites
    {
        constexpr int _ = -1;

        const std::vector<int> ScreenWidthDefault = { 0x66, 0xBA, 0x20, 0x02, 0x89, 0xC1, 0xB8, 0x80, 0x02, 0x00, 0x00, 0x0F, 0x45, 0xC2 };
        const std::vector<int> WindowWidthDefault = { 0xB9, 0x20, 0x02, 0x00, 0x00, 0xBA, 0x80, 0x02, 0x00, 0x00, 0x0F, 0x45, 0xD1 };
        const std::vector<int> ScissorBoxDefault = {
            0xC7, 0x45, _, 0x80, 0x02, 0x00, 0x00, 0xC7, 0x45, _, 0xE0, 0x01, 0x00, 0x00,
            0xC7, 0x40, _, 0x00, 0x00, 0x00, 0x00, 0xC7, 0x40, _, 0x00, 0x00, 0x00, 0x00,
            0xC7, 0x40, _, 0x80, 0x02, 0x00, 0x00, 0xC7, 0x40, _, 0xE0, 0x01, 0x00, 0x00 };
        const std::vector<int> TilemapColumnLoop = {
            0x83, 0xF8, 0x10, 0x0F, 0x85, _, _, _, _, 0x83, 0x85, _, _, _, _, 0x01,
            0x8B, 0x85, _, _, _, _, 0x83, 0xF8, 0x15, 0x0F, 0x85 };
        const std::vector<int> FlashViewportWidth = { 0xC7, _, 0x10, 0x02, 0x00, 0x00, 0x15, 0x00, 0x00, 0x00 };

        std::optional<std::vector<Patch>> Collect(int screenWidth, int columns)
        {
            std::vector<Patch> patches;
            auto require = [&](const char* name, const std::vector<int>& pattern, size_t expected) -> std::vector<std::uint8_t*> {
                auto hits = Image::Find(pattern);
                if (hits.size() != expected) {
                    spdlog::error("{}: found {} matches, expected {}", name, hits.size(), expected);
                    return {};
                }
                return hits;
            };

            auto screen = require("Screen width", ScreenWidthDefault, 1);
            auto scissor = require("Scissor box", ScissorBoxDefault, 1);
            auto tilemap = require("Tilemap columns", TilemapColumnLoop, 1);
            auto flash = Image::Find(FlashViewportWidth);
            flash.erase(std::remove_if(flash.begin(), flash.end(), [](std::uint8_t* p) { return (p[1] & 0xF8) != 0x80; }), flash.end());
            if (screen.empty() || scissor.empty() || tilemap.empty() || flash.size() != 2) {
                if (flash.size() != 2) spdlog::error("Flash viewport: found {} matches, expected 2", flash.size());
                return std::nullopt;
            }

            patches.push_back({ screen[0] + 7, static_cast<std::uint32_t>(screenWidth), 4 });
            patches.push_back({ scissor[0] + 3, static_cast<std::uint32_t>(screenWidth), 4 });
            patches.push_back({ scissor[0] + 31, static_cast<std::uint32_t>(screenWidth), 4 });
            patches.push_back({ tilemap[0] + TilemapColumnLoop.size() - 3, static_cast<std::uint32_t>(columns), 1 });
            for (auto* site : flash) patches.push_back({ site + 6, static_cast<std::uint32_t>(columns), 1 });

            auto window = Image::Find(WindowWidthDefault);
            if (window.size() == 1) patches.push_back({ window[0] + 6, static_cast<std::uint32_t>(screenWidth), 4 });
            else spdlog::warn("Default window width: found {} matches, window keeps its stock size", window.size());
            return patches;
        }
    }

    namespace CommandLine
    {
        std::string extraA;
        std::wstring extraW;
        std::string lineA;
        std::wstring lineW;
        std::vector<char*> argv;

        using GetCommandLineAFn = LPSTR(WINAPI*)();
        using GetCommandLineWFn = LPWSTR(WINAPI*)();
        using GetMainArgsFn = int(__cdecl*)(int*, char***, char***, int, void*);
        GetCommandLineAFn originalA = nullptr;
        GetCommandLineWFn originalW = nullptr;
        GetMainArgsFn originalMainArgs = nullptr;

        LPSTR WINAPI GetCommandLineAHook()
        {
            if (lineA.empty()) lineA = std::string(originalA()) + " \"" + extraA + "\"";
            return lineA.data();
        }

        LPWSTR WINAPI GetCommandLineWHook()
        {
            if (lineW.empty()) lineW = std::wstring(originalW()) + L" \"" + extraW + L"\"";
            return lineW.data();
        }

        int __cdecl GetMainArgsHook(int* argc, char*** args, char*** env, int wildcard, void* startup)
        {
            const int result = originalMainArgs(argc, args, env, wildcard, startup);
            if (result == 0 && argc && args && *args) {
                argv.assign(*args, *args + *argc);
                argv.push_back(extraA.data());
                argv.push_back(nullptr);
                *argc += 1;
                *args = argv.data();
            }
            return result;
        }

        template <typename Fn>
        bool HookImport(const char* dll, const char* name, void* hook, Fn& original)
        {
            auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            for (auto* imp = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(base + dir.VirtualAddress); imp->Name; ++imp) {
                if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dll) != 0) continue;
                auto* names = reinterpret_cast<PIMAGE_THUNK_DATA>(base + imp->OriginalFirstThunk);
                auto* slots = reinterpret_cast<PIMAGE_THUNK_DATA>(base + imp->FirstThunk);
                for (; names->u1.AddressOfData; ++names, ++slots) {
                    if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                    auto* byName = reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(base + names->u1.AddressOfData);
                    if (std::strcmp(reinterpret_cast<const char*>(byName->Name), name) != 0) continue;
                    original = reinterpret_cast<Fn>(slots->u1.Function);
                    Image::Write(reinterpret_cast<std::uint8_t*>(&slots->u1.Function), reinterpret_cast<std::uint32_t>(hook), sizeof(void*));
                    return true;
                }
            }
            return false;
        }

        bool AddPreloadScript(const fs::path& script)
        {
            extraW = L"--preloadScript=" + script.wstring();
            const int size = WideCharToMultiByte(CP_ACP, 0, extraW.c_str(), -1, nullptr, 0, nullptr, nullptr);
            extraA.resize(size > 0 ? size - 1 : 0);
            WideCharToMultiByte(CP_ACP, 0, extraW.c_str(), -1, extraA.data(), size, nullptr, nullptr);

            const bool a = HookImport("KERNEL32.dll", "GetCommandLineA", reinterpret_cast<void*>(&GetCommandLineAHook), originalA);
            const bool w = HookImport("KERNEL32.dll", "GetCommandLineW", reinterpret_cast<void*>(&GetCommandLineWHook), originalW);
            const bool m = HookImport("msvcrt.dll", "__getmainargs", reinterpret_cast<void*>(&GetMainArgsHook), originalMainArgs);
            spdlog::info("Command line hooks: GetCommandLineA={} GetCommandLineW={} __getmainargs={}", a, w, m);
            return a || w || m;
        }
    }

    void UseRealPixels()
    {
        using SetContextFn = BOOL(WINAPI*)(HANDLE);
        auto setContext = reinterpret_cast<SetContextFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
        const bool aware = setContext ? setContext(reinterpret_cast<HANDLE>(-4)) : SetProcessDPIAware();
        spdlog::info("DPI aware: {}", aware);
    }

    void LoadConfiguration()
    {
        std::ifstream file(fixFolder / "ToTheMoon_ARFix.ini");
        if (!file)
            file.open(fixFolder.parent_path() / "ToTheMoon_ARFix.ini");
        if (!file) {
            spdlog::warn("ToTheMoon_ARFix.ini not found, using {}x{}", settings.width, settings.height);
            return;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
    }

    double TargetAspect()
    {
        constexpr int useGameSize = 1;
        if (settings.width > useGameSize && settings.height > 0) return static_cast<double>(settings.width) / settings.height;
        return static_cast<double>(GetSystemMetrics(SM_CXSCREEN)) / GetSystemMetrics(SM_CYSCREEN);
    }

    int ScreenWidthFor(double aspect)
    {
        const int width = static_cast<int>(std::lround(BaseHeight * aspect / 2.0)) * 2;
        return std::clamp(width, BaseWidth, (MaxTileColumns - 2) * TileSize);
    }

    void Initialize()
    {
        wchar_t modulePath[MAX_PATH]{};
        GetModuleFileNameW(thisModule, modulePath, MAX_PATH);
        fixFolder = fs::path(modulePath).parent_path();

        spdlog::set_default_logger(spdlog::basic_logger_mt("ToTheMoon_ARFix", (fixFolder / "ToTheMoon_ARFix.log").string(), true));
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
        spdlog::flush_on(spdlog::level::info);
        spdlog::info("{} v{}.{}.{}", FIX_NAME, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);

        LoadConfiguration();
        const double aspect = TargetAspect();
        const int screenWidth = ScreenWidthFor(aspect);
        spdlog::info("Config {}x{}, aspect {:.4f}, game screen {}x{}", settings.width, settings.height, aspect, screenWidth, BaseHeight);
        if (screenWidth <= BaseWidth) {
            UseRealPixels();
            spdlog::info("Aspect is 4:3 or narrower, nothing else to change");
            return;
        }

        const fs::path script = fixFolder / ScriptName;
        if (!fs::exists(script)) {
            spdlog::error("{} is missing, mod disabled", script.string());
            return;
        }

        const int columns = std::min(MaxTileColumns, screenWidth / TileSize + 2);
        auto patches = Sites::Collect(screenWidth, columns);
        if (!patches) {
            spdlog::error("Unsupported game version, mod disabled");
            return;
        }
        if (!CommandLine::AddPreloadScript(script)) {
            spdlog::error("Could not add the preload script, mod disabled");
            return;
        }
        for (const auto& p : *patches) Image::Write(p.address, p.value, p.size);
        UseRealPixels();
        SetEnvironmentVariableA(WidthVariable, std::to_string(screenWidth).c_str());
        spdlog::info("Applied {} patches, tilemap columns {}", patches->size(), columns);
    }

    bool IsGameProcess()
    {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        return _wcsicmp(fs::path(exePath).filename().c_str(), L"To the Moon.exe") == 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        if (IsGameProcess()) Initialize();
    }
    return TRUE;
}
