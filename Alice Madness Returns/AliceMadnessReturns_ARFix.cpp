#include "stdafx.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

#if !defined(_M_IX86)
#error Alice: Madness Returns is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    constexpr wchar_t GameExe[] = L"AliceMadnessReturns.exe";
    constexpr char ModName[] = "AliceMadnessReturns_ARFix";
    constexpr float NativeAspect = 16.0f / 9.0f;
    constexpr float MinHalfFov = 0.01f;
    constexpr float MaxHalfFov = 1.55f;
    constexpr DWORD WindowPollMs = 250;
    constexpr int ReloadEveryPolls = 4;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path fixDir;

    struct Settings
    {
        bool aspectRatio = true;
        int width = 1280;
        int height = 800;
        bool borderless = true;
        float fov = 1.0f;
        bool hudEdges = true;
        int frameRateLimit = 60;
        bool backgroundStreaming = false;
        float loadMapTimeLimit = 10.0f;
        bool instantMips = true;
        bool skipIntro = true;
    };

    std::mutex settingsLock;
    Settings settings;

    Settings Current()
    {
        std::lock_guard guard(settingsLock);
        return settings;
    }
}

namespace Config
{
    std::filesystem::file_time_type lastWrite{};

    std::filesystem::path Path()
    {
        return fixDir / (std::string(ModName) + ".ini");
    }

    Settings Read()
    {
        Settings s;
        std::ifstream file(Path());
        if (!file) {
            spdlog::warn("INI not found, using defaults");
            return s;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", s.aspectRatio);
        inipp::get_value(ini.sections["Resolution"], "Width", s.width);
        inipp::get_value(ini.sections["Resolution"], "Height", s.height);
        inipp::get_value(ini.sections["Resolution"], "Borderless", s.borderless);
        inipp::get_value(ini.sections["View"], "FOV", s.fov);
        inipp::get_value(ini.sections["HUD"], "Edges", s.hudEdges);
        inipp::get_value(ini.sections["Performance"], "FrameRateLimit", s.frameRateLimit);
        inipp::get_value(ini.sections["Performance"], "BackgroundStreaming", s.backgroundStreaming);
        inipp::get_value(ini.sections["Performance"], "LoadMapTimeLimit", s.loadMapTimeLimit);
        inipp::get_value(ini.sections["Performance"], "InstantMips", s.instantMips);
        inipp::get_value(ini.sections["Startup"], "SkipIntro", s.skipIntro);
        s.frameRateLimit = (std::max)(0, s.frameRateLimit);
        if (s.width < 320 || s.height < 200) s.width = s.height = 0;
        s.fov = std::clamp(s.fov, 0.5f, 2.0f);
        return s;
    }

    void Load()
    {
        std::error_code ec;
        lastWrite = std::filesystem::last_write_time(Path(), ec);
        Settings s = Read();
        {
            std::lock_guard guard(settingsLock);
            settings = s;
        }
        spdlog::info("Settings: aspect ratio {}, resolution {}x{}, borderless {}, FOV {}, HUD edges {}", s.aspectRatio, s.width, s.height, s.borderless, s.fov, s.hudEdges);
        spdlog::info("Performance: frame rate limit {}, background streaming {}, load map time limit {}, instant mips {}",
            s.frameRateLimit, s.backgroundStreaming, s.loadMapTimeLimit, s.instantMips);
    }

    bool ReloadIfChanged()
    {
        std::error_code ec;
        auto time = std::filesystem::last_write_time(Path(), ec);
        if (ec || time == lastWrite) return false;
        Load();
        return true;
    }
}

namespace Display
{
    std::atomic<int> requestedWidth{0}, requestedHeight{0};
    std::atomic<bool> fullscreen{false};

    void DesktopSize(int& w, int& h)
    {
        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &info);
        w = info.rcMonitor.right - info.rcMonitor.left;
        h = info.rcMonitor.bottom - info.rcMonitor.top;
    }

    void Target(int& w, int& h)
    {
        Settings s = Current();
        w = s.width;
        h = s.height;
        if (w <= 0 || h <= 0) DesktopSize(w, h);
    }

    void EnableDpiAwareness()
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        using SetContext = BOOL(WINAPI*)(HANDLE);
        auto setContext = user32 ? reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (setContext && setContext(reinterpret_cast<HANDLE>(-4))) spdlog::info("DPI awareness: per monitor");
        else if (SetProcessDPIAware()) spdlog::info("DPI awareness: system");
        else spdlog::warn("DPI awareness not set");
    }

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        RECT client{};
        if (process == GetCurrentProcessId() && IsWindowVisible(window) && !GetWindow(window, GW_OWNER) && !IsIconic(window)
            && GetClientRect(window, &client) && client.right >= 320 && client.bottom >= 200) {
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }
        return TRUE;
    }

    void ApplyBorderless()
    {
        if (fullscreen || !Current().borderless) return;
        int w = requestedWidth, h = requestedHeight;
        if (w <= 0 || h <= 0) return;
        HWND window = nullptr;
        EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
        if (!window) return;
        LONG style = GetWindowLongW(window, GWL_STYLE);
        if (style & WS_MAXIMIZE) return;
        MONITORINFO monitor{ sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        const RECT& m = monitor.rcMonitor;
        const float fit = (std::min)({ 1.0f, float(m.right - m.left) / w, float(m.bottom - m.top) / h });
        if (fit < 1.0f) {
            w = (std::max)(1, int(std::lround(w * fit)));
            h = (std::max)(1, int(std::lround(h * fit)));
        }
        int x = m.left + (m.right - m.left - w) / 2, y = m.top + (m.bottom - m.top - h) / 2;
        LONG desired = (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP;
        RECT current{};
        GetWindowRect(window, &current);
        if (style == desired && current.left == x && current.top == y && current.right - x == w && current.bottom - y == h) return;
        if (style != desired) SetWindowLongW(window, GWL_STYLE, desired);
        SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        spdlog::info("Borderless window {}x{} at {},{}", w, h, x, y);
    }

    void OnResolutionChange()
    {
        int w = 0, h = 0;
        Target(w, h);
        requestedWidth = w;
        requestedHeight = h;
    }
}

namespace Patch
{
    struct JumpSite
    {
        const char* name;
        const char* pattern;
        std::ptrdiff_t offset;
    };

    constexpr JumpSite ForcedAspectSites[] = {
        { "projection", "F6 80 A8 02 00 00 40 0F 84 ?? ?? ?? ?? 8B 75 ?? D9 80 A4 04 00 00", 7 },
        { "player layout", "F6 81 A8 02 00 00 40 0F 84 ?? ?? ?? ?? 8B D6", 7 },
        { "player layout 2", "F6 82 A8 02 00 00 40 0F 84 ?? ?? ?? ?? 8B 4D", 7 },
        { "black bars", "F6 87 A8 02 00 00 40 0F 84 ?? ?? ?? ?? D9 46 3C", 7 },
        { "scene view rect", "F6 80 A8 02 00 00 40 74 ?? F3 0F 10 A8 A4 04 00 00", 7 },
        { "camera view", "F6 81 38 02 00 00 02 74 ?? D9 05", 7 },
        { "camera clear", "F6 80 38 02 00 00 02 74 ?? D9 80 40 02 00 00", 7 },
    };

    std::uint8_t* FindUnique(const char* name, const char* pattern)
    {
        auto hits = Memory::PatternScanAll(exeModule, pattern);
        if (hits.size() != 1) {
            spdlog::error("{}: pattern matched {} times", name, hits.size());
            return nullptr;
        }
        spdlog::info("{}: {:X}", name, uintptr_t(hits.front()));
        return hits.front();
    }

    bool Write(std::uint8_t* at, const std::vector<std::uint8_t>& bytes)
    {
        DWORD old = 0;
        if (!VirtualProtect(at, bytes.size(), PAGE_EXECUTE_READWRITE, &old)) return false;
        std::copy(bytes.begin(), bytes.end(), at);
        VirtualProtect(at, bytes.size(), old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, bytes.size());
        return true;
    }

    std::vector<std::uint8_t> AlwaysJump(const std::uint8_t* jcc)
    {
        if (jcc[0] == 0x74) return { 0xEB };
        if (jcc[0] == 0x0F && jcc[1] == 0x84) return { 0x90, 0xE9 };
        return {};
    }

    bool SkipForcedAspect()
    {
        std::vector<std::pair<std::uint8_t*, std::vector<std::uint8_t>>> plan;
        for (const auto& site : ForcedAspectSites) {
            auto hit = FindUnique(site.name, site.pattern);
            if (!hit) return false;
            auto jcc = hit + site.offset;
            auto bytes = AlwaysJump(jcc);
            if (bytes.empty()) {
                spdlog::error("{}: unexpected branch {:02X}", site.name, jcc[0]);
                return false;
            }
            plan.emplace_back(jcc, std::move(bytes));
        }
        for (auto& [at, bytes] : plan)
            if (!Write(at, bytes)) {
                spdlog::error("Could not write patch at {:X}", uintptr_t(at));
                return false;
            }
        return true;
    }
}

namespace Hooks
{
    SafetyHookMid resizeHook, styleHook, fovHook;
    constexpr std::ptrdiff_t ResizeStyleSite = 0xD3;
    constexpr std::uint8_t ResizeStyleBytes[] = { 0x8B, 0x45, 0x08, 0x8B, 0x55, 0x14 };
    constexpr std::ptrdiff_t ResizeFullscreenArg = 0x10, ResizeStyleSlot = 0x14;
    constexpr DWORD PopupStyle = WS_POPUP;
    std::atomic<bool> fovLogged{false};

    void InstallResize()
    {
        auto hit = Patch::FindUnique("viewport resize", "55 8B EC 83 EC 40 56 57 8B F1 33 FF 89 75 F4 C7 45 EC 01 00 00 00 39 BE");
        if (!hit) return;
        resizeHook = safetyhook::create_mid(hit, [](SafetyHookContext& ctx) {
            auto args = reinterpret_cast<int*>(ctx.esp + 4);
            int w = 0, h = 0;
            Display::Target(w, h);
            if (args[0] != w || args[1] != h) spdlog::info("Resolution {}x{} -> {}x{}", args[0], args[1], w, h);
            args[0] = w;
            args[1] = h;
            if (Current().borderless) args[2] = 0;
            Display::fullscreen = args[2] != 0;
            Display::OnResolutionChange();
        });
        auto site = hit + ResizeStyleSite;
        if (!std::equal(std::begin(ResizeStyleBytes), std::end(ResizeStyleBytes), site)) {
            spdlog::error("window style site not found");
            return;
        }
        styleHook = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
            if (!Current().borderless || *reinterpret_cast<int*>(ctx.ebp + ResizeFullscreenArg)) return;
            *reinterpret_cast<DWORD*>(ctx.ebp + ResizeStyleSlot) = PopupStyle;
        });
    }

    void InstallFov()
    {
        auto hit = Patch::FindUnique("projection fov", "F3 0F 11 04 24 E8 ?? ?? ?? ?? 8B 55 ?? 8B F0 8B 42 40");
        if (!hit) return;
        fovHook = safetyhook::create_mid(hit + 5, [](SafetyHookContext& ctx) {
            auto args = reinterpret_cast<float*>(ctx.esp);
            const float width = args[1], height = args[2];
            if (!(width > 0.0f && height > 0.0f)) return;
            const float scale = (std::max)(1.0f, (width / height) / NativeAspect) * Current().fov;
            const float before = args[0];
            args[0] = std::clamp(std::atan(std::tan(before) * scale), MinHalfFov, MaxHalfFov);
            if (!fovLogged.exchange(true)) spdlog::info("Projection {}x{} half FOV {:.4f} -> {:.4f}", width, height, before, args[0]);
        });
    }
}

namespace HudEdges
{
    constexpr std::ptrdiff_t MovieName = 0x00;
    constexpr std::ptrdiff_t MovieView = 0x34;
    constexpr std::ptrdiff_t DisplaySlot = 0x98 / 4;
    constexpr std::ptrdiff_t AfterDisplay = 0x0F;
    constexpr std::ptrdiff_t StageY0 = 0x20, StageY1 = 0x24, ViewTop = 0x34, ViewHeight = 0x38;
    constexpr std::ptrdiff_t DisplayParams = -0xBC;
    constexpr int Bands = 3;
    constexpr int MiddleBand = 1;
    constexpr const wchar_t* EdgeMovies[] = { L".HUD.", L"SideScrollingShooter" };

    constexpr std::ptrdiff_t RhiGlobal = 0x02, CommandEnd = 0x25;
    constexpr std::ptrdiff_t SetScissorSlot = 0x10C / 4;
    constexpr std::ptrdiff_t CommandX0 = 0x04, CommandY0 = 0x08, CommandX1 = 0x10, CommandY1 = 0x14;

    SafetyHookMid loopHook, loopEndHook, displayHook, scissorHook;
    thread_local int band = -1;
    void** rhi = nullptr;
    std::atomic<int> bandTop{0}, bandHeight{0};

    bool IsBandRect(int y0, int y1)
    {
        const int top = bandTop, height = bandHeight;
        if (height <= 0) return false;
        for (int b = 0; b < Bands; ++b)
            if (y0 == top + height * b / Bands && y1 == top + height * (b + 1) / Bands) return true;
        return false;
    }

    void OnViewportCommand(SafetyHookContext& ctx)
    {
        auto command = reinterpret_cast<const std::uint8_t*>(ctx.esi);
        const int x0 = *reinterpret_cast<const int*>(command + CommandX0), y0 = *reinterpret_cast<const int*>(command + CommandY0);
        const int x1 = *reinterpret_cast<const int*>(command + CommandX1), y1 = *reinterpret_cast<const int*>(command + CommandY1);
        if (!IsBandRect(y0, y1) || !*rhi) return;
        using SetScissorFn = void(__thiscall*)(void*, BOOL, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t);
        auto device = *rhi;
        reinterpret_cast<SetScissorFn>((*reinterpret_cast<void***>(device))[SetScissorSlot])(device, TRUE, x0, y0, x1, y1);
    }

    bool IsEdgeMovie(const wchar_t* name)
    {
        if (!name) return false;
        for (auto part : EdgeMovies)
            if (wcsstr(name, part)) return true;
        return false;
    }

    void Display(std::uintptr_t view)
    {
        using DisplayFn = void(__thiscall*)(std::uintptr_t);
        reinterpret_cast<DisplayFn>((*reinterpret_cast<void***>(view))[DisplaySlot])(view);
    }

    void OnMovie(SafetyHookContext& ctx)
    {
        band = -1;
        if (!Current().hudEdges) return;
        const int w = Display::requestedWidth, h = Display::requestedHeight;
        if (w <= 0 || h <= 0 || float(w) / h >= NativeAspect) return;
        auto movie = ctx.eax;
        if (!IsEdgeMovie(*reinterpret_cast<const wchar_t**>(movie + MovieName))) return;
        auto view = *reinterpret_cast<std::uintptr_t*>(movie + MovieView);
        for (int b = 0; b < Bands; ++b) {
            if (b == MiddleBand) continue;
            band = b;
            Display(view);
        }
        band = MiddleBand;
    }

    void OnBeginDisplay(SafetyHookContext& ctx)
    {
        if (band < 0) return;
        auto p = reinterpret_cast<std::uint8_t*>(ctx.ebp + DisplayParams);
        auto& y0 = *reinterpret_cast<float*>(p + StageY0);
        auto& y1 = *reinterpret_cast<float*>(p + StageY1);
        auto& top = *reinterpret_cast<int*>(p + ViewTop);
        auto& height = *reinterpret_cast<int*>(p + ViewHeight);
        if (height <= 0 || !(y1 > y0)) return;
        const float perPixel = (y1 - y0) / height;
        const float bar = -y0 / perPixel;
        if (bar < 1.0f) return;
        bandTop = top;
        bandHeight = height;
        const int from = top + height * band / Bands, to = top + height * (band + 1) / Bands;
        const float shift = bar * float(band - MiddleBand);
        const float base = y0;
        y0 = base + (from - top - shift) * perPixel;
        y1 = base + (to - top - shift) * perPixel;
        top = from;
        height = to - from;
    }

    void Install()
    {
        auto loop = Patch::FindUnique("movie display loop", "8B 40 34 8B 10 8B C8 8B 82 98 00 00 00 FF D0 46 3B 73 38");
        auto begin = Patch::FindUnique("begin display", "8D 45 E8 50 8D 8D 44 FF FF FF 51 E8 ?? ?? ?? ?? 8D 93 84 01 00 00");
        auto scissor = Patch::FindUnique("ui viewport command", "8B 0D ?? ?? ?? ?? 8B 11 8B 92 0C 01 00 00 50 A1 ?? ?? ?? ?? 50 A1 ?? ?? ?? ?? 50 A1 ?? ?? ?? ?? 50 6A 01 FF D2 B8 1C 00 00 00 5E C3");
        if (!loop || !begin || !scissor) {
            spdlog::error("HUD edges disabled");
            return;
        }
        rhi = *reinterpret_cast<void***>(scissor + RhiGlobal);
        scissorHook = safetyhook::create_mid(scissor + CommandEnd, OnViewportCommand);
        displayHook = safetyhook::create_mid(begin, OnBeginDisplay);
        loopEndHook = safetyhook::create_mid(loop + AfterDisplay, [](SafetyHookContext&) { band = -1; });
        loopHook = safetyhook::create_mid(loop, OnMovie);
    }
}

namespace Performance
{
    constexpr int FrameRateHeadroom = 2;

    struct FString
    {
        wchar_t* data;
        int num;
        int max;
    };

    SafetyHookInline getStringHook;

    std::wstring Override(const wchar_t* section, const wchar_t* key)
    {
        Settings s = Current();
        if (!_wcsicmp(section, L"Engine.Engine")) {
            if (!_wcsicmp(key, L"MaxSmoothedFrameRate") && s.frameRateLimit > 0) return std::to_wstring(s.frameRateLimit + FrameRateHeadroom);
            if (!_wcsicmp(key, L"bUseBackgroundLevelStreaming") && !s.backgroundStreaming) return L"0";
        } else if (!_wcsicmp(section, L"TextureStreaming")) {
            if (!_wcsicmp(key, L"LoadMapTimeLimit") && s.loadMapTimeLimit > 0.0f) return std::to_wstring(int(s.loadMapTimeLimit));
            if (s.instantMips && (!_wcsicmp(key, L"MinTimeToGuaranteeMinMipCount") || !_wcsicmp(key, L"MaxTimeToGuaranteeMinMipCount"))) return L"0";
        }
        return {};
    }

    BOOL __fastcall GetString(void* config, void*, const wchar_t* section, const wchar_t* key, FString* value, const wchar_t* file)
    {
        BOOL found = getStringHook.unsafe_thiscall<BOOL>(config, section, key, value, file);
        if (!found || !section || !key || !value) return found;
        std::wstring text = Override(section, key);
        if (text.empty()) return found;
        const int needed = int(text.size()) + 1;
        if (!value->data || value->max < needed) {
            spdlog::warn("Config {}.{}: no room for override", std::filesystem::path(section).string(), std::filesystem::path(key).string());
            return found;
        }
        std::copy(text.c_str(), text.c_str() + needed, value->data);
        value->num = needed;
        spdlog::info("Config {}.{} = {}", std::filesystem::path(section).string(), std::filesystem::path(key).string(), std::filesystem::path(text).string());
        return found;
    }

    void SkipIntro()
    {
        constexpr std::ptrdiff_t SwitchName = 2, SkipBranch = 0x18;
        constexpr wchar_t Switch[] = L"nostartupmovies";
        auto hit = Patch::FindUnique("startup movies", "56 68 ?? ?? ?? ?? 8B F1 E8 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 83 C4 08 85 C0 75 ?? 39 86");
        if (!hit) return;
        auto name = *reinterpret_cast<const wchar_t**>(hit + SwitchName);
        if (wcscmp(name, Switch) || hit[SkipBranch] != 0x75) {
            spdlog::error("startup movies: unexpected code");
            return;
        }
        if (Patch::Write(hit + SkipBranch, { 0xEB })) spdlog::info("Intro movies skipped");
    }

    void Install()
    {
        if (Current().skipIntro) SkipIntro();
        auto hit = Patch::FindUnique("config get string", "55 8B EC 8B 45 14 83 EC 18 56 57 33 FF 57 50 E8 ?? ?? ?? ?? 8B F0 3B F7 75 0A 5F 33 C0 5E 8B E5 5D C2 10 00");
        if (!hit) return;
        getStringHook = safetyhook::create_inline(hit, reinterpret_cast<void*>(&GetString));
    }
}

namespace Mod
{
    DWORD WINAPI Background(void*)
    {
        for (int poll = 0;; ++poll, Sleep(WindowPollMs)) {
            if (poll % ReloadEveryPolls == 0 && Config::ReloadIfChanged()) Display::OnResolutionChange();
            Display::ApplyBorderless();
        }
    }

    void Log()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        fixDir = std::filesystem::path(path).remove_filename();
        try {
            auto logger = spdlog::basic_logger_mt(ModName, (fixDir / (std::string(ModName) + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    bool IsGame()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        return _wcsicmp(std::filesystem::path(path).filename().c_str(), GameExe) == 0;
    }

    void Start()
    {
        Log();
        spdlog::info("{} {}.{}.{}", ModName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        Config::Load();
        Display::EnableDpiAwareness();
        Display::OnResolutionChange();
        Hooks::InstallResize();
        Performance::Install();
        if (Current().aspectRatio) {
            if (Patch::SkipForcedAspect()) {
                spdlog::info("16:9 lock removed");
                Hooks::InstallFov();
                HudEdges::Install();
            } else {
                spdlog::error("Unsupported game version: aspect ratio fix disabled");
            }
        }
        if (HANDLE t = CreateThread(nullptr, 0, Background, nullptr, 0, nullptr)) CloseHandle(t);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (Mod::IsGame()) Mod::Start();
    }
    return TRUE;
}
