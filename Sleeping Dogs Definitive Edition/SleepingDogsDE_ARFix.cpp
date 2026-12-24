#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <set>

#if !defined(_M_X64)
#error Sleeping Dogs: Definitive Edition is a 64-bit game. Compile this project as x64.
#endif

namespace
{
    constexpr const char* FixName = "SleepingDogsDE_ARFix";
    constexpr const wchar_t* GameExe = L"sdhdship.exe";
    constexpr float SixteenByNine = 16.0f / 9.0f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;

    struct Settings
    {
        bool enabled = true;
        bool skipIntro = true;
        int width = 1280;
        int height = 800;
        std::atomic<float> fov = 1.0f;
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

    float ClampedFov(float value) { return std::isfinite(value) ? std::clamp(value, 0.5f, 2.0f) : 1.0f; }

    void ReadConfig(bool fovOnly)
    {
        std::ifstream file(IniPath());
        if (!file) { if (!fovOnly) spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        float fov = settings.fov;
        inipp::get_value(ini.sections["View"], "FOV", fov);
        fov = ClampedFov(fov);
        if (fov != settings.fov) spdlog::info("FOV {}", fov);
        settings.fov = fov;
        if (fovOnly) return;
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.enabled);
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        if (settings.width <= 0 || settings.height <= 0) settings.width = settings.height = 0;
        spdlog::info("AspectRatio {}, Skip Intro {}, Resolution {}x{}, FOV {}", settings.enabled, settings.skipIntro, settings.width, settings.height, float(settings.fov));
    }

    namespace Code
    {
        struct Range { std::uint8_t* begin = nullptr; std::uint8_t* end = nullptr; };

        Range Section(const char* name)
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (std::strncmp(reinterpret_cast<const char*>(section->Name), name, 8) == 0)
                    return { base + section->VirtualAddress, base + section->VirtualAddress + section->Misc.VirtualSize };
            return {};
        }

        bool Matches(const std::uint8_t* at, const std::vector<int>& bytes)
        {
            for (size_t i = 0; i < bytes.size(); ++i)
                if (bytes[i] >= 0 && at[i] != bytes[i]) return false;
            return true;
        }

        std::vector<std::uint8_t*> Scan(const Range& range, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            std::vector<std::uint8_t*> hits;
            for (auto at = range.begin; at + bytes.size() <= range.end; ++at)
                if (Matches(at, bytes)) hits.push_back(at);
            return hits;
        }

        std::uint8_t* FindOnce(const char* name, const char* pattern)
        {
            auto hits = Scan(Section(".text"), pattern);
            if (hits.size() == 1) {
                spdlog::info("{} at {:#x}", name, reinterpret_cast<std::uintptr_t>(hits[0]));
                return hits[0];
            }
            spdlog::error("{}: {} matches, feature disabled", name, hits.size());
            return nullptr;
        }

        std::uint8_t* Target(std::uint8_t* rel32End) { return rel32End + *reinterpret_cast<std::int32_t*>(rel32End - 4); }

        std::uint8_t* FindString(const char* text)
        {
            Range data = Section(".rdata");
            const size_t size = std::strlen(text) + 1;
            for (auto at = data.begin; at + size <= data.end; ++at)
                if (std::memcmp(at, text, size) == 0) return at;
            return nullptr;
        }

        std::uint8_t* FindLea(std::uint8_t rex, std::uint8_t modrm, const std::uint8_t* target, const char* follow)
        {
            Range text = Section(".text");
            auto bytes = Memory::PatternToBytes(follow);
            std::vector<std::uint8_t*> hits;
            for (auto at = text.begin; at + 7 + bytes.size() <= text.end; ++at)
                if (at[0] == rex && at[1] == 0x8D && at[2] == modrm && Target(at + 7) == target && Matches(at + 7, bytes)) hits.push_back(at);
            return hits.size() == 1 ? hits[0] : nullptr;
        }

        float FloatAt(std::uint8_t* rel32End) { return *reinterpret_cast<float*>(Target(rel32End)); }
    }

    namespace Movies
    {
        constexpr const char* const WorldScreens[] = { "BNK_Monitor", "PhotoCamera" };

        using Open_t = void* (__stdcall*)(const char*, unsigned);
        using Close_t = void (__stdcall*)(void*);

        Open_t open = nullptr;
        Close_t close = nullptr;
        std::mutex lock;
        std::set<void*> fullScreen;
        std::atomic<int> playing{0};

        bool IsFullScreen(const char* name)
        {
            if (!name) return false;
            std::string lower(name);
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (lower.find("movies") == std::string::npos) return false;
            for (const char* screen : WorldScreens) {
                std::string s(screen);
                std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                if (lower.find(s) != std::string::npos) return false;
            }
            return true;
        }

        void* __stdcall Open(const char* name, unsigned flags)
        {
            void* movie = open(name, flags);
            if (movie && IsFullScreen(name)) {
                std::lock_guard guard(lock);
                if (fullScreen.insert(movie).second) playing = int(fullScreen.size());
                spdlog::info("Movie {} keeps its 16:9 box", name);
            }
            return movie;
        }

        void __stdcall Close(void* movie)
        {
            {
                std::lock_guard guard(lock);
                if (fullScreen.erase(movie)) playing = int(fullScreen.size());
            }
            close(movie);
        }

        bool Playing() { return playing > 0; }

        void Install()
        {
            HMODULE bink = GetModuleHandleW(L"bink2w64.dll");
            open = bink ? reinterpret_cast<Open_t>(GetProcAddress(bink, "BinkOpen")) : nullptr;
            close = bink ? reinterpret_cast<Close_t>(GetProcAddress(bink, "BinkClose")) : nullptr;
            const bool hooked = open && close
                && Memory::HookIAT(exeModule, "bink2w64.dll", reinterpret_cast<void*>(open), reinterpret_cast<void*>(&Open))
                && Memory::HookIAT(exeModule, "bink2w64.dll", reinterpret_cast<void*>(close), reinterpret_cast<void*>(&Close));
            if (!hooked) spdlog::error("Bink hooks failed, movies fill the screen");
        }
    }

    namespace DisplayAspect
    {
        constexpr const char* AspectGetter = "48 83 EC 28 E8 ?? ?? ?? ?? 80 78 0A 00 74 ?? F3 0F 10 05 ?? ?? ?? ?? 48 83 C4 28 C3 "
                                             "80 3D ?? ?? ?? ?? 00 74 ?? F3 0F 10 05 ?? ?? ?? ?? 48 83 C4 28 C3 F3 0F 10 05";
        constexpr int FullscreenBranch = 35;

        void Install()
        {
            auto getter = Code::FindOnce("Fullscreen aspect", AspectGetter);
            if (!getter) return;
            Memory::PatchBytes(getter + FullscreenBranch, "\xEB", 1);
            spdlog::info("Fullscreen uses the display aspect");
        }
    }

    namespace Letterbox
    {
        constexpr const char* AspectGetter = "48 83 EC 28 E8 ?? ?? ?? ?? 80 78 0A 00 74 ?? F3 0F 10 05 ?? ?? ?? ?? 48 83 C4 28 C3";
        constexpr int StateCallEnd = 9;
        constexpr int AspectBranch = 13;
        constexpr int LetterboxAspectEnd = 23;
        constexpr const char* ViewportFit = "E8 ?? ?? ?? ?? 80 78 0A 00 0F 84 ?? ?? ?? ?? 44 8B 0E 8B 56 04";
        constexpr const char* TexelSize = "E8 ?? ?? ?? ?? 80 78 0A 00 0F 84 ?? ?? ?? ?? F3 0F 10 35 ?? ?? ?? ?? E8";
        constexpr int FitBranch = 9;
        constexpr const char* FovCorrection = "48 83 EC 38 0F 29 74 24 20 0F 28 F0 F3 0F 10 05 ?? ?? ?? ?? 0F 2F F0";

        using StateGetter = const std::uint8_t* (*)();
        using AspectFn = float (*)();
        constexpr int ActiveOffset = 0xA;

        StateGetter state = nullptr;
        AspectFn renderAspect = nullptr;
        SafetyHookInline fovHook;

        bool Active() { return state && state()[ActiveOffset] != 0; }

        float ScaleFov(float fov, float scale)
        {
            return std::clamp(2.0f * std::atan(std::tan(fov * 0.5f) * scale), 0.01f, 3.0f);
        }

        float CorrectFov(float fov)
        {
            float result = fovHook.unsafe_call<float>(fov);
            if (Active()) {
                const float aspect = renderAspect();
                if (aspect > 0.0f && aspect < SixteenByNine) result = ScaleFov(result, SixteenByNine / aspect);
            }
            const float multiplier = settings.fov;
            return multiplier != 1.0f ? ScaleFov(result, multiplier) : result;
        }

        constexpr std::uintptr_t ZeroFlag = 0x40;

        SafetyHookMid viewportHook, texelHook, aspectHook;

        void FullScreenUnlessMovie(SafetyHookContext& ctx)
        {
            if (!Movies::Playing()) ctx.rflags |= ZeroFlag;
        }

        bool FullViewport(const char* name, const char* pattern, SafetyHookMid& hook)
        {
            auto site = Code::FindOnce(name, pattern);
            if (!site) return false;
            hook = safetyhook::create_mid(site + FitBranch, FullScreenUnlessMovie);
            return bool(hook);
        }

        int AlwaysCorrectFov(std::uint8_t* correction)
        {
            int patched = 0;
            Code::Range text = Code::Section(".text");
            for (auto at = text.begin + 16; at + 5 <= text.end; ++at) {
                if (at[0] != 0xE8 || Code::Target(at + 5) != correction) continue;
                for (int moveSize : { 3, 4 }) {
                    std::uint8_t* jump = at - moveSize - 2;
                    const bool move = jump[2 + moveSize - 3] == 0x0F && jump[3 + moveSize - 3] == 0x28;
                    const bool skip = jump[0] == 0x75 && jump[1] == 2 * moveSize + 5;
                    const std::uint8_t* compare = jump - 4;
                    const bool stateTest = (compare[0] == 0x80 && compare[1] == 0x78 && compare[2] == ActiveOffset && compare[3] == 0x00)
                        || ((compare[0] == 0x40 || compare[0] == 0x44) && compare[1] == 0x38 && compare[3] == ActiveOffset);
                    if (move && skip && stateTest) {
                        Memory::PatchBytes(jump, "\x90\x90", 2);
                        ++patched;
                        break;
                    }
                }
            }
            return patched;
        }

        void Install()
        {
            auto getter = Code::FindOnce("Render aspect", AspectGetter);
            auto correction = Code::FindOnce("FOV correction", FovCorrection);
            if (!getter || !correction || std::fabs(Code::FloatAt(getter + LetterboxAspectEnd) - SixteenByNine) > 1e-4f) {
                spdlog::error("Letterbox: unsupported game version");
                return;
            }
            state = reinterpret_cast<StateGetter>(Code::Target(getter + StateCallEnd));
            renderAspect = reinterpret_cast<AspectFn>(getter);
            if (!FullViewport("Viewport fit", ViewportFit, viewportHook)) return;
            if (!FullViewport("Texel size", TexelSize, texelHook)) spdlog::warn("Texel size stays 16:9 in cutscenes");
            aspectHook = safetyhook::create_mid(getter + AspectBranch, FullScreenUnlessMovie);
            const int sites = AlwaysCorrectFov(correction);
            fovHook = safetyhook::create_inline(correction, CorrectFov);
            spdlog::info("Letterbox removed, FOV correction sites {}, hook {}", sites, bool(fovHook));
        }

        void InstallFovOnly()
        {
            auto correction = Code::FindOnce("FOV correction", FovCorrection);
            if (correction) fovHook = safetyhook::create_inline(correction, CorrectFov);
        }
    }

    namespace Resolution
    {
        constexpr const char* AfterHeightRead = "4C 8B C6 48 8B CF E8 ?? ?? ?? ?? 48 85 C0 74 ?? 8B 53 04 48 8B C8 E8 ?? ?? ?? ?? 89 43 04";
        constexpr int HookOffset = 7 + 30;

        SafetyHookMid optionsHook;

        void Install()
        {
            auto name = Code::FindString("ResolutionHeight");
            auto lea = name ? Code::FindLea(0x48, 0x15, name, AfterHeightRead) : nullptr;
            if (!lea) { spdlog::error("Options resolution read not found, Resolution disabled"); return; }
            spdlog::info("Options resolution read at {:#x}", reinterpret_cast<std::uintptr_t>(lea));
            optionsHook = safetyhook::create_mid(lea + HookOffset, [](SafetyHookContext& ctx) {
                auto size = reinterpret_cast<int*>(ctx.rbx);
                const int w = settings.width > 0 ? settings.width : GetSystemMetrics(SM_CXSCREEN);
                const int h = settings.height > 0 ? settings.height : GetSystemMetrics(SM_CYSCREEN);
                spdlog::info("Saved resolution {}x{} -> {}x{}", size[0], size[1], w, h);
                size[0] = w;
                size[1] = h;
            });
            if (!optionsHook) spdlog::error("Options resolution hook failed");
        }
    }

    namespace Window
    {
        constexpr LONG_PTR FrameStyle = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;

        decltype(&CreateWindowExA) createWindow = CreateWindowExA;
        decltype(&AdjustWindowRectEx) adjustRect = AdjustWindowRectEx;
        decltype(&SetWindowLongPtrW) setLong = SetWindowLongPtrW;
        decltype(&SetWindowPos) setPos = SetWindowPos;
        decltype(&MoveWindow) moveWindow = MoveWindow;

        LONG_PTR Borderless(LONG_PTR style) { return (style & FrameStyle) ? (style & ~FrameStyle) | WS_POPUP : style; }

        RECT MonitorOf(HWND window)
        {
            MONITORINFO monitor{ sizeof(monitor) };
            HMONITOR handle = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
            if (GetMonitorInfoW(handle, &monitor)) return monitor.rcMonitor;
            return { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        }

        void Place(HWND window, int& x, int& y, int& w, int& h)
        {
            const RECT m = MonitorOf(window);
            const int monitorWidth = m.right - m.left, monitorHeight = m.bottom - m.top;
            const float fit = (std::min)({ 1.0f, float(monitorWidth) / (std::max)(w, 1), float(monitorHeight) / (std::max)(h, 1) });
            if (fit < 1.0f) {
                w = (std::max)(1, int(std::lround(w * fit)));
                h = (std::max)(1, int(std::lround(h * fit)));
            }
            x = m.left + (monitorWidth - w) / 2;
            y = m.top + (monitorHeight - h) / 2;
        }

        bool IsPopup(HWND window) { return (GetWindowLongPtrW(window, GWL_STYLE) & (WS_POPUP | WS_CHILD)) == WS_POPUP; }

        HWND WINAPI CreateWindowHook(DWORD exStyle, LPCSTR className, LPCSTR title, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
        {
            if (!parent && (style & WS_CAPTION)) {
                style = DWORD(Borderless(style));
                Place(nullptr, x, y, w, h);
            }
            return createWindow(exStyle, className, title, style, x, y, w, h, parent, menu, instance, param);
        }

        BOOL WINAPI AdjustRectHook(LPRECT rect, DWORD style, BOOL menu, DWORD exStyle)
        {
            if (style & WS_CAPTION) return TRUE;
            return adjustRect(rect, style, menu, exStyle);
        }

        LONG_PTR WINAPI SetLongHook(HWND window, int index, LONG_PTR value)
        {
            if (index == GWL_STYLE && !GetParent(window)) value = Borderless(value);
            return setLong(window, index, value);
        }

        BOOL WINAPI SetPosHook(HWND window, HWND after, int x, int y, int w, int h, UINT flags)
        {
            if (!(flags & SWP_NOSIZE) && !GetParent(window) && IsPopup(window)) {
                Place(window, x, y, w, h);
                flags &= ~SWP_NOMOVE;
            }
            return setPos(window, after, x, y, w, h, flags);
        }

        BOOL WINAPI MoveHook(HWND window, int x, int y, int w, int h, BOOL repaint)
        {
            if (!GetParent(window) && IsPopup(window)) Place(window, x, y, w, h);
            return moveWindow(window, x, y, w, h, repaint);
        }

        void Install()
        {
            const bool hooked = Memory::HookIAT(exeModule, "USER32.dll", CreateWindowExA, CreateWindowHook)
                && Memory::HookIAT(exeModule, "USER32.dll", AdjustWindowRectEx, AdjustRectHook)
                && Memory::HookIAT(exeModule, "USER32.dll", SetWindowLongPtrW, SetLongHook)
                && Memory::HookIAT(exeModule, "USER32.dll", SetWindowPos, SetPosHook)
                && Memory::HookIAT(exeModule, "USER32.dll", MoveWindow, MoveHook);
            if (hooked) spdlog::info("Borderless window hooks installed");
            else spdlog::error("Borderless window hooks incomplete");
        }
    }
    namespace Intro
    {
        constexpr const char* SplashWaitsForLogos = "F6 83 D8 00 00 00 01 0F 86 ?? ?? ?? ?? C7 83 90 00 00 00 02 00 00 00";
        constexpr int ReadyFlagsField = 0xD8;
        constexpr std::uint8_t LogosDone = 1;

        constexpr const char* OpensAutosaveNotice = "C7 83 90 00 00 00 08 00 00 00 E8 ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 01";
        constexpr int NoticeCall = 10;
        constexpr const char* NoticeAccepted = "3B 15 ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? 48 8B CF E8 ?? ?? ?? ?? 48 8B 5C 24 30 48 8B 74 24 38 B0 01";
        constexpr int AcceptedCallEnd = 20;
        constexpr const char* NoticeText = "$COMMON_TRC_AUTOSAVE_PC";
        constexpr int NoticeSearchBytes = 0xC0;

        SafetyHookMid splashHook;

        bool ReferencesString(std::uint8_t* function, const std::uint8_t* text)
        {
            for (auto at = function; at < function + NoticeSearchBytes; ++at)
                if (at[0] == 0x48 && at[1] == 0x8D && (at[2] & 0xC7) == 0x05 && Code::Target(at + 7) == text) return true;
            return false;
        }

        void SkipLogos()
        {
            auto site = Code::FindOnce("Splash logos", SplashWaitsForLogos);
            if (!site) return;
            splashHook = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                *reinterpret_cast<std::uint8_t*>(ctx.rbx + ReadyFlagsField) |= LogosDone;
            });
            spdlog::info("Intro: logos skipped {}", bool(splashHook));
        }

        void SkipAutosaveNotice()
        {
            auto opens = Code::FindOnce("Autosave notice", OpensAutosaveNotice);
            auto accepted = Code::FindOnce("Autosave notice accepted", NoticeAccepted);
            auto text = Code::FindString(NoticeText);
            if (!opens || !accepted || !text) return;
            std::uint8_t* call = opens + NoticeCall;
            if (!ReferencesString(Code::Target(call + 5), text)) { spdlog::error("Intro: unexpected autosave notice, kept"); return; }
            const auto rel = static_cast<std::int32_t>(Code::Target(accepted + AcceptedCallEnd) - (call + 5));
            Memory::PatchBytes(call + 1, reinterpret_cast<const char*>(&rel), sizeof(rel));
            spdlog::info("Intro: autosave notice skipped");
        }

        void Install()
        {
            SkipLogos();
            SkipAutosaveNotice();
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

    void EnableDpiAwareness()
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        using SetContext = BOOL(WINAPI*)(HANDLE);
        auto setContext = user32 ? reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (setContext && setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) spdlog::info("DPI awareness: per monitor");
        else if (SetProcessDPIAware()) spdlog::info("DPI awareness: system");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess()) return TRUE;
        StartLog();
        spdlog::info("Sleeping Dogs: Definitive Edition AR Fix {}", sFixVersion);
        ReadConfig(false);
        EnableDpiAwareness();
        DisplayAspect::Install();
        if (settings.enabled) {
            Movies::Install();
            Letterbox::Install();
        }
        else Letterbox::InstallFovOnly();
        Resolution::Install();
        Window::Install();
        if (settings.skipIntro) Intro::Install();
        LiveConfig::Start();
    }
    return TRUE;
}
