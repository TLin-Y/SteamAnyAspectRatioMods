#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <atomic>
#include <cmath>

#if !defined(_M_IX86)
#error Call of Juarez: Gunslinger is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    constexpr const char* FixName = "CoJGunslinger_ARFix";
    constexpr const wchar_t* GameExe = L"CoJGunslinger.exe";

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;

    struct Settings
    {
        bool fullScreen = true;
        bool hideComicBorder = true;
        bool vertPlus = true;
        std::atomic<float> fovMultiplier = 1.0f;
    } settings;

    std::filesystem::path IniPath() { return FixFolder / (std::string(FixName) + ".ini"); }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        std::filesystem::path exe(path);
        FixFolder = exe.parent_path();
        return _wcsicmp(exe.filename().c_str(), GameExe) == 0;
    }

    void StartLog()
    {
        try {
            auto logger = spdlog::basic_logger_mt(FixName, (FixFolder / (std::string(FixName) + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    float ClampedMultiplier(float value) { return std::isfinite(value) ? std::clamp(value, 0.5f, 2.0f) : 1.0f; }

    void ReadConfig(bool fovOnly)
    {
        std::ifstream file(IniPath());
        if (!file) { if (!fovOnly) spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        float multiplier = settings.fovMultiplier;
        inipp::get_value(ini.sections["FOV"], "Multiplier", multiplier);
        multiplier = ClampedMultiplier(multiplier);
        if (multiplier != settings.fovMultiplier) spdlog::info("FOV multiplier {}", multiplier);
        settings.fovMultiplier = multiplier;
        if (fovOnly) return;
        inipp::get_value(ini.sections["Display"], "FullScreen", settings.fullScreen);
        inipp::get_value(ini.sections["Display"], "HideComicBorder", settings.hideComicBorder);
        inipp::get_value(ini.sections["FOV"], "VertPlus", settings.vertPlus);
        spdlog::info("FullScreen {}, HideComicBorder {}, VertPlus {}", settings.fullScreen, settings.hideComicBorder, settings.vertPlus);
    }

    namespace Code
    {
        struct Range { std::uint8_t* begin = nullptr; std::uint8_t* end = nullptr; };

        Range TextSection()
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (std::memcmp(section->Name, ".text", 6) == 0)
                    return { base + section->VirtualAddress, base + section->VirtualAddress + section->Misc.VirtualSize };
            return {};
        }

        bool Readable(const Range& range)
        {
            for (auto at = range.begin; at < range.end;) {
                MEMORY_BASIC_INFORMATION info{};
                if (!VirtualQuery(at, &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
                if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
                if (!(info.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_WRITECOPY | PAGE_WRITECOPY))) return false;
                at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize;
            }
            return true;
        }

        std::vector<std::uint8_t*> Scan(const Range& range, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            std::vector<std::uint8_t*> hits;
            for (auto at = range.begin; at + bytes.size() <= range.end; ++at) {
                size_t i = 0;
                while (i < bytes.size() && (bytes[i] < 0 || at[i] == bytes[i])) ++i;
                if (i == bytes.size()) hits.push_back(at);
            }
            return hits;
        }

        std::uint8_t* FindOnce(const char* name, const char* pattern)
        {
            auto hits = Scan(TextSection(), pattern);
            if (hits.size() == 1) {
                spdlog::info("{} at {:#x}", name, reinterpret_cast<std::uintptr_t>(hits[0]));
                return hits[0];
            }
            spdlog::error("{}: {} matches, feature disabled", name, hits.size());
            return nullptr;
        }

        bool Unpacked(const char* probePattern)
        {
            Range text = TextSection();
            return text.begin && Readable(text) && Scan(text, probePattern).size() == 1;
        }

        float FloatAt(const std::uint8_t* operand) { return **reinterpret_cast<float* const*>(operand); }

        bool Near(float value, float expected) { return std::fabs(value - expected) < 1e-4f; }
    }

    namespace FullScreen
    {
        constexpr const char* ViewportAspectGetter =
            "55 8B EC 83 EC 08 8B 88 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? 89 4D FC 83 F9 FF 75 ?? 39 88 ?? ?? ?? ?? 75 ?? DD D8 DB 40 ?? DA 70 ??";
        constexpr int DefaultAspectOperand = 14;
        constexpr int ScreenWidthField = 38;
        constexpr int ScreenHeightField = 41;
        constexpr float GameLetterboxAspect = 1280.0f / 672.0f;

        void Install()
        {
            auto getter = Code::FindOnce("Viewport aspect", ViewportAspectGetter);
            if (!getter) return;
            if (!Code::Near(Code::FloatAt(getter + DefaultAspectOperand), GameLetterboxAspect)) {
                spdlog::error("Viewport aspect: unexpected letterbox ratio, feature disabled");
                return;
            }
            const char screenAspect[] = {
                char(0xDB), 0x40, char(getter[ScreenWidthField]),
                char(0xDA), 0x70, char(getter[ScreenHeightField]),
                char(0xC3)
            };
            Memory::PatchBytes(getter, screenAspect, sizeof(screenAspect));
            spdlog::info("Letterbox removed");
        }
    }

    namespace Camera
    {
        constexpr const char* PerspectiveSetup =
            "D9 45 08 8B 0D ?? ?? ?? ?? D9 96 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? D9 F2 DD D8 D8 4D 0C D9 9E ?? ?? ?? ?? 8B 01";
        constexpr int HalfHeightField = 30;
        constexpr int AfterHalfHeight = 34;

        constexpr const char* KeepWidthSwitch =
            "80 B9 ?? ?? ?? ?? 00 74 ?? 8B 01 8B 90 ?? ?? ?? ?? FF D2 D9 05 ?? ?? ?? ?? D8 D1";
        constexpr int SwitchJump = 7;
        constexpr int KeepWidthAspectOperand = 21;
        constexpr float SixteenByNine = 16.0f / 9.0f;

        std::uint32_t halfHeightOffset = 0;
        SafetyHookMid fovHook;

        void ScaleHalfHeight(SafetyHookContext& ctx)
        {
            float multiplier = settings.fovMultiplier;
            if (multiplier != 1.0f) *reinterpret_cast<float*>(ctx.esi + halfHeightOffset) *= multiplier;
        }

        void InstallFov()
        {
            auto setup = Code::FindOnce("Camera perspective", PerspectiveSetup);
            if (!setup) return;
            halfHeightOffset = *reinterpret_cast<std::uint32_t*>(setup + HalfHeightField);
            fovHook = safetyhook::create_mid(setup + AfterHalfHeight, ScaleHalfHeight);
            if (!fovHook) spdlog::error("Camera perspective hook failed");
        }

        void InstallVertPlus()
        {
            auto keepWidth = Code::FindOnce("Camera keep width", KeepWidthSwitch);
            if (!keepWidth) return;
            if (!Code::Near(Code::FloatAt(keepWidth + KeepWidthAspectOperand), SixteenByNine)) {
                spdlog::error("Camera keep width: unexpected ratio, feature disabled");
                return;
            }
            Memory::PatchBytes(keepWidth + SwitchJump, "\x90\x90", 2);
            spdlog::info("Vert+ below 16:9 enabled");
        }
    }

    namespace ComicBorder
    {
        constexpr const char* BorderDisabledGetter =
            "55 8B EC 51 A1 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 80 B9 ?? ?? ?? ?? 00 0F 94 C2";
        constexpr int SetIfFlagClear = 22;

        void Install()
        {
            auto getter = Code::FindOnce("Comic border", BorderDisabledGetter);
            if (!getter) return;
            Memory::PatchBytes(getter + SetIfFlagClear, "\xB2\x01\x90", 3);
            spdlog::info("Comic border hidden");
        }
    }

    namespace LiveConfig
    {
        DWORD WINAPI Watch(void*)
        {
            std::error_code error;
            auto last = std::filesystem::last_write_time(IniPath(), error);
            for (;; Sleep(1000)) {
                auto now = std::filesystem::last_write_time(IniPath(), error);
                if (error || now == last) continue;
                last = now;
                ReadConfig(true);
            }
        }

        void Start()
        {
            if (HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(thread);
        }
    }

    void InstallPatches()
    {
        if (settings.fullScreen) FullScreen::Install();
        if (settings.vertPlus) Camera::InstallVertPlus();
        Camera::InstallFov();
        if (settings.hideComicBorder) ComicBorder::Install();
        LiveConfig::Start();
    }

    DWORD WINAPI InstallWhenUnpacked(void*)
    {
        constexpr int PollMs = 50, TimeoutMs = 120000;
        for (int waited = 0; !Code::Unpacked(Camera::PerspectiveSetup); waited += PollMs) {
            if (waited >= TimeoutMs) { spdlog::error("Game code not found, unsupported game version"); return 0; }
            Sleep(PollMs);
        }
        InstallPatches();
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess()) return TRUE;
        StartLog();
        spdlog::info("Call of Juarez: Gunslinger AR Fix {}", sFixVersion);
        ReadConfig(false);
        if (Code::Unpacked(Camera::PerspectiveSetup)) InstallPatches();
        else if (HANDLE thread = CreateThread(nullptr, 0, InstallWhenUnpacked, nullptr, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
