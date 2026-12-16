#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>

namespace
{
    constexpr double WideAspect = 16.0 / 9.0;
    constexpr int CanvasWidth = 1920;
    constexpr int CanvasHeight = 1080;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    auto* exeBase = reinterpret_cast<std::uint8_t*>(exeModule);
    std::filesystem::path fixFolder;

    struct Settings
    {
        int width = 0;
        int height = 0;
        double fovPercent = 100.0;
        int hudLayout = 2;
    } settings;

    enum HudLayout { Edges = 0, Centered = 1, EdgesUnlessWide = 2 };

    struct Size
    {
        int width;
        int height;
        double Aspect() const { return double(width) / double(height); }
    } target{};

    void OpenLog()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        fixFolder = std::filesystem::path(path).remove_filename();
        try {
            auto logger = spdlog::basic_logger_mt("GE3", (fixFolder / "ge3_ARFix.log").string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    void ReadSettings()
    {
        std::ifstream file(fixFolder / "ge3_ARFix.ini");
        if (!file) { spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        inipp::get_value(ini.sections["FOV"], "Percent", settings.fovPercent);
        if (settings.fovPercent < 50.0 || settings.fovPercent > 200.0) settings.fovPercent = 100.0;
        inipp::get_value(ini.sections["HUD"], "Layout", settings.hudLayout);
        if (settings.hudLayout < Edges || settings.hudLayout > EdgesUnlessWide) settings.hudLayout = EdgesUnlessWide;
    }

    void EnableDpiAwareness()
    {
        using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto user32 = GetModuleHandleW(L"user32.dll");
        auto setContext = user32 ? reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (!setContext || !setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    }

    void ChooseTarget()
    {
        if (settings.width > 0 && settings.height > 0)
            target = {settings.width, settings.height};
        else
            target = {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        spdlog::info("Target {}x{}", target.width, target.height);
    }

    namespace Code
    {
        std::span<std::uint8_t> Section(const char* name)
        {
            auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(exeBase);
            auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(exeBase + dos->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (strncmp(reinterpret_cast<const char*>(section->Name), name, 8) == 0)
                    return {exeBase + section->VirtualAddress, section->Misc.VirtualSize};
            return {};
        }

        std::vector<std::uint8_t*> FindAll(std::span<std::uint8_t> range, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            std::vector<std::uint8_t*> hits;
            if (range.size() < bytes.size()) return hits;
            for (size_t i = 0; i + bytes.size() <= range.size(); ++i) {
                size_t j = 0;
                while (j < bytes.size() && (bytes[j] < 0 || range[i + j] == bytes[j])) ++j;
                if (j == bytes.size()) hits.push_back(range.data() + i);
            }
            return hits;
        }

        std::uint8_t* FindOne(const char* what, const char* pattern)
        {
            auto hits = FindAll(Section(".text"), pattern);
            if (hits.size() != 1) {
                spdlog::error("{}: {} matches, expected 1", what, hits.size());
                return nullptr;
            }
            spdlog::info("{}: exe+{:x}", what, hits[0] - exeBase);
            return hits[0];
        }

        std::uint8_t* CallTarget(std::uint8_t* call)
        {
            return call + 5 + *reinterpret_cast<std::int32_t*>(call + 1);
        }

        std::uint8_t* RipTarget(std::uint8_t* instruction, int dispOffset, int length)
        {
            return instruction + length + *reinterpret_cast<std::int32_t*>(instruction + dispOffset);
        }

        std::uint8_t* FunctionStart(std::uint8_t* inside)
        {
            DWORD64 imageBase = 0;
            auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(inside), &imageBase, nullptr);
            if (!entry) return nullptr;
            for (;;) {
                auto info = reinterpret_cast<std::uint8_t*>(imageBase + entry->UnwindInfoAddress);
                if (!(info[0] >> 3 & UNW_FLAG_CHAININFO)) break;
                int codes = (info[2] + 1) & ~1;
                entry = reinterpret_cast<PRUNTIME_FUNCTION>(info + 4 + codes * 2);
            }
            return reinterpret_cast<std::uint8_t*>(imageBase + entry->BeginAddress);
        }

        bool WaitForCode(const char* pattern)
        {
            for (int i = 0; i < 600; ++i) {
                if (!FindAll(Section(".text"), pattern).empty()) return true;
                Sleep(50);
            }
            return false;
        }
    }

    namespace StartupScreen
    {
        struct Params
        {
            int bufferWidth;
            int bufferHeight;
            float bufferScaleX;
            float bufferScaleY;
            int canvasWidth;
            int canvasHeight;
            int fitMode;
            int unknown3c;
            int unknown40;
            int windowWidth;
            int windowHeight;
        };

        bool Patch()
        {
            auto hits = Code::FindAll(Code::Section(".data"),
                "80 07 00 00 38 04 00 00 00 00 80 3F 00 00 80 3F 80 07 00 00 38 04 00 00 01 00 00 00 01 00 00 00 1C 00 00 00 80 07 00 00 38 04 00 00");
            if (hits.size() != 1) { spdlog::error("Startup screen params: {} matches, expected 1", hits.size()); return false; }
            auto* params = reinterpret_cast<Params*>(hits[0]);
            params->bufferWidth = params->windowWidth = target.width;
            params->bufferHeight = params->windowHeight = target.height;
            params->fitMode = 0;
            spdlog::info("Startup screen params: exe+{:x}", hits[0] - exeBase);
            return true;
        }
    }

    namespace DisplayApply
    {
        constexpr std::ptrdiff_t WindowWidth = 0xC8;
        constexpr std::ptrdiff_t WindowHeight = 0xCC;
        constexpr std::ptrdiff_t BufferWidth = 0xD0;
        constexpr std::ptrdiff_t BufferHeight = 0xD4;
        constexpr std::ptrdiff_t WindowMode = 0xE0;
        constexpr std::ptrdiff_t WindowHandle = 0xF0;
        constexpr int Windowed = 0;

        const char* Pattern = "4C 8B DC 55 53 49 8D 6B A1 48 81 EC C8 00 00 00 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 2F 80 B9 EC 00 00 00 00";

        SafetyHookInline apply;

        int& Field(std::uint8_t* device, std::ptrdiff_t offset) { return *reinterpret_cast<int*>(device + offset); }

        RECT MonitorArea(HWND window)
        {
            MONITORINFO info{sizeof(info)};
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
            return info.rcMonitor;
        }

        Size WindowSize(const RECT& monitor)
        {
            int mw = monitor.right - monitor.left, mh = monitor.bottom - monitor.top;
            double scale = std::min({1.0, double(mw) / target.width, double(mh) / target.height});
            return {int(std::lround(target.width * scale)), int(std::lround(target.height * scale))};
        }

        void MakeBorderless(HWND window)
        {
            if (!window) return;
            RECT monitor = MonitorArea(window);
            Size size = WindowSize(monitor);
            SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE));
            int x = monitor.left + (monitor.right - monitor.left - size.width) / 2;
            int y = monitor.top + (monitor.bottom - monitor.top - size.height) / 2;
            SetWindowPos(window, HWND_TOP, x, y, size.width, size.height, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        }

        void Apply(std::uint8_t* device)
        {
            auto window = *reinterpret_cast<HWND*>(device + WindowHandle);
            Size size = window ? WindowSize(MonitorArea(window)) : target;
            Field(device, WindowMode) = Windowed;
            Field(device, WindowWidth) = size.width;
            Field(device, WindowHeight) = size.height;
            Field(device, BufferWidth) = target.width;
            Field(device, BufferHeight) = target.height;
            apply.call(device);
            MakeBorderless(window);
        }

        bool Install()
        {
            auto site = Code::FindOne("Display apply", Pattern);
            if (!site) return false;
            auto body = std::span(site, 0x200);
            if (Code::FindAll(body, "8B 93 D0 00 00 00").empty() || Code::FindAll(body, "44 8B 83 D4 00 00 00").empty() || Code::FindAll(body, "8B BB E0 00 00 00").empty() || Code::FindAll(body, "48 8B 8B F0 00 00 00").empty()) {
                spdlog::error("Display apply: settings layout changed");
                return false;
            }
            apply = safetyhook::create_inline(site, &Apply);
            return bool(apply);
        }
    }

    namespace Camera
    {
        SafetyHookInline perspective;
        SafetyHookInline frustum;

        float Widen(float fovY, float aspect)
        {
            if (std::fabs(aspect - target.Aspect()) > 0.01) return fovY;
            double halfTan = std::tan(fovY * 0.5);
            if (aspect < WideAspect) halfTan *= WideAspect / aspect;
            halfTan *= settings.fovPercent / 100.0;
            return float(2.0 * std::atan(halfTan));
        }

        void* __fastcall Perspective(void* out, float fovY, float aspect, float zNear, float zFar)
        {
            return perspective.call<void*>(out, Widen(fovY, aspect), aspect, zNear, zFar);
        }

        void* __fastcall Frustum(void* out, float fovY, float aspect, float zNear, float zFar, void* view)
        {
            return frustum.call<void*>(out, Widen(fovY, aspect), aspect, zNear, zFar, view);
        }

        constexpr std::ptrdiff_t CameraAspect = 0x6C;
        SafetyHookMid authoredFov;

        void AuthoredFovAt16x9(safetyhook::Context& ctx)
        {
            float aspect = *reinterpret_cast<float*>(ctx.rdi + CameraAspect);
            if (aspect > 0.0f) ctx.xmm0.f32[0] *= float(aspect / WideAspect);
        }

        bool Install()
        {
            auto perspectiveCall = Code::FindOne("Camera projection", "F3 0F 10 56 6C F3 0F 10 4E 68 F3 0F 11 44 24 20 E8");
            auto frustumCall = Code::FindOne("Camera frustum", "F3 0F 10 56 6C F3 0F 10 4E 68 48 89 5C 24 28 F3 0F 11 44 24 20 E8");
            auto authored = Code::FindOne("Authored camera FOV", "E8 ?? ?? ?? ?? F3 0F 5E 47 6C E8 ?? ?? ?? ?? F3 0F 58 C0");
            if (!perspectiveCall || !frustumCall || !authored) return false;
            perspective = safetyhook::create_inline(Code::CallTarget(perspectiveCall + 16), &Perspective);
            frustum = safetyhook::create_inline(Code::CallTarget(frustumCall + 21), &Frustum);
            authoredFov = safetyhook::create_mid(authored + 5, &AuthoredFovAt16x9);
            return perspective && frustum && authoredFov;
        }
    }

    namespace Hud
    {
        SafetyHookMid anchor;

        void Anchor(safetyhook::Context& ctx)
        {
            ctx.xmm6.f32[0] = 0.0f;
            if (settings.hudLayout == Centered) ctx.xmm1.f32[0] = 0.0f;
        }

        bool Install()
        {
            if (settings.hudLayout == Edges) return true;
            auto site = Code::FindOne("HUD anchor", "E8 ?? ?? ?? ?? F3 0F 10 70 60 E8 ?? ?? ?? ?? F3 0F 10 48 64 8B 86 ?? ?? ?? ?? A8 01");
            if (!site) return false;
            anchor = safetyhook::create_mid(site + 20, &Anchor);
            return bool(anchor);
        }
    }

    namespace Movie
    {
        using ScreenGetter = std::uint8_t* (*)();
        using FullScreenFill = void(__fastcall*)(void* drawer, std::uint32_t* texture, std::uint32_t* color, std::uint16_t* blend, std::uint8_t* options);

        constexpr std::ptrdiff_t CanvasOffsetX = 0x60;
        constexpr std::ptrdiff_t CanvasOffsetY = 0x64;
        constexpr std::uint32_t OpaqueBlack = 0xFF000000;

        ScreenGetter screen = nullptr;
        FullScreenFill fill = nullptr;
        void** drawer = nullptr;
        SafetyHookMid draw;

        void Letterbox(safetyhook::Context&)
        {
            auto* s = screen();
            if (!s || !*drawer) return;
            if (*reinterpret_cast<float*>(s + CanvasOffsetX) == 0.0f && *reinterpret_cast<float*>(s + CanvasOffsetY) == 0.0f) return;
            std::uint32_t texture = 0;
            std::uint32_t color = OpaqueBlack;
            std::uint16_t blend = 0;
            alignas(16) std::uint8_t options[0x20]{};
            fill(*drawer, &texture, &color, &blend, options);
        }

        struct Patch { const char* what; const char* pattern; const char* replacement; };

        bool KeepCanvasRect(std::uint8_t* function)
        {
            const Patch patches[] = {
                {"Movie left", "F3 0F 10 40 60 0F 57 05", "\x0F\x57\xC0\x90\x90"},
                {"Movie top", "F3 0F 10 40 64 0F 57 05", "\x0F\x57\xC0\x90\x90"},
                {"Movie width", "F3 0F 10 48 60 F3 0F 58 C9", "\x0F\x57\xC9\x90\x90"},
                {"Movie height", "F3 0F 10 70 64 F3 0F 11 7D ?? F3 0F 58 F6", "\x0F\x57\xF6\x90\x90"},
            };
            auto body = std::span(function, 0x100);
            std::vector<std::uint8_t*> sites;
            for (auto& p : patches) {
                auto hits = Code::FindAll(body, p.pattern);
                if (hits.size() != 1) { spdlog::error("{}: {} matches, expected 1", p.what, hits.size()); return false; }
                sites.push_back(hits[0]);
            }
            for (size_t i = 0; i < sites.size(); ++i) Memory::PatchBytes(sites[i], patches[i].replacement, 5);
            return true;
        }

        bool Install()
        {
            auto movieSite = Code::FindOne("Movie draw", "E8 ?? ?? ?? ?? F3 0F 10 40 60 0F 57 05 ?? ?? ?? ?? F3 0F 11 45 ?? E8 ?? ?? ?? ?? F3 0F 10 40 64 0F 57 05 ?? ?? ?? ?? F3 0F 11 45");
            auto fillSite = Code::FindOne("Full-screen fill", "E8 ?? ?? ?? ?? F3 0F 10 40 60 0F 57 05 ?? ?? ?? ?? F3 0F 11 44 24 ?? E8 ?? ?? ?? ?? F3 0F 10 40 64 0F 57 05 ?? ?? ?? ?? F3 0F 11 44 24");
            if (!movieSite || !fillSite) return false;
            screen = reinterpret_cast<ScreenGetter>(Code::CallTarget(movieSite));
            auto fillFunction = Code::FunctionStart(fillSite);
            if (!fillFunction) { spdlog::error("Movie: fill function bounds not found"); return false; }
            fill = reinterpret_cast<FullScreenFill>(fillFunction);
            for (auto call : Code::FindAll(Code::Section(".text"), "48 8B 0D ?? ?? ?? ?? E8")) {
                if (Code::CallTarget(call + 7) != fillFunction) continue;
                auto global = reinterpret_cast<void**>(Code::RipTarget(call, 3, 7));
                if (drawer && drawer != global) { spdlog::error("Movie: fill callers disagree on the drawer"); return false; }
                drawer = global;
            }
            if (!drawer) { spdlog::error("Movie: drawer not found"); return false; }
            if (!KeepCanvasRect(movieSite)) return false;
            draw = safetyhook::create_mid(movieSite, &Letterbox);
            spdlog::info("Movie: fill exe+{:x}", fillFunction - exeBase);
            return bool(draw);
        }
    }

    void Install()
    {
        if (!Code::WaitForCode(DisplayApply::Pattern)) { spdlog::error("Game code not found"); return; }
        bool display = DisplayApply::Install();
        bool camera = Camera::Install();
        bool movie = Movie::Install();
        bool hud = Hud::Install();
        spdlog::info("Display {}, camera {}, movie {}, HUD {}", display ? "ok" : "FAILED", camera ? "ok" : "FAILED", movie ? "ok" : "FAILED", hud ? "ok" : "FAILED");
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        return _wcsicmp(std::filesystem::path(path).filename().c_str(), L"ge3.exe") == 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);
    if (!IsGameProcess()) return TRUE;
    OpenLog();
    spdlog::info("{} v{}", sFixName, sFixVersion);
    ReadSettings();
    EnableDpiAwareness();
    ChooseTarget();
    StartupScreen::Patch();
    if (HANDLE thread = CreateThread(nullptr, 0, [](LPVOID) -> DWORD { Install(); return 0; }, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
