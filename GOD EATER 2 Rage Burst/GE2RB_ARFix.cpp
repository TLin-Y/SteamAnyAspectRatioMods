#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <cmath>
#include <span>
#include <unordered_map>
#include <string_view>
#include <mutex>
#include <atomic>
#include <shlobj.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace
{
    constexpr double WideAspect = 16.0 / 9.0;
    constexpr float CanvasWidth = 480.0f;
    constexpr float CanvasHeight = 270.0f;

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

    void OpenLog()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        fixFolder = std::filesystem::path(path).remove_filename();
        try {
            auto logger = spdlog::basic_logger_mt("GE2RB", (fixFolder / "GE2RB_ARFix.log").string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    void ReadSettings()
    {
        std::ifstream file(fixFolder / "GE2RB_ARFix.ini");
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

        std::span<std::uint8_t> Game() { return Section(".xtext"); }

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
            auto hits = FindAll(Game(), pattern);
            if (hits.size() != 1) {
                spdlog::error("{}: {} matches, expected 1", what, hits.size());
                return nullptr;
            }
            spdlog::info("{}: exe+{:x}", what, hits[0] - exeBase);
            return hits[0];
        }

        std::uint8_t* CallTarget(std::uint8_t* call) { return call + 5 + *reinterpret_cast<std::int32_t*>(call + 1); }

        template <typename T> T* Absolute(std::uint8_t* operand) { return *reinterpret_cast<T**>(operand); }

        bool WaitForCode(const char* pattern)
        {
            for (int i = 0; i < 30000; ++i) {
                if (!FindAll(Game(), pattern).empty()) return true;
                Sleep(1);
            }
            return false;
        }
    }

    namespace Screen
    {
        int* width = nullptr;
        int* height = nullptr;

        float Aspect() { return (*width > 0 && *height > 0) ? float(*width) / float(*height) : float(WideAspect); }

        bool moviePlaying = false;
    }

    namespace Fit
    {
        float* aspect = nullptr;
        std::uint8_t** screenRect = nullptr;
        SafetyHookMid fit;

        void Match(int width, int height)
        {
            if (width <= 0 || height <= 0) return;
            float wanted = Screen::moviePlaying ? float(WideAspect) : float(width) / float(height);
            if (*aspect == wanted) return;
            DWORD old;
            VirtualProtect(aspect, sizeof(float), PAGE_READWRITE, &old);
            *aspect = wanted;
            VirtualProtect(aspect, sizeof(float), old, &old);
        }

        void Fitting(safetyhook::Context& ctx) { Match(int(ctx.ebx), int(ctx.esi)); }

        void FillScreen()
        {
            auto* rect = reinterpret_cast<int*>(*screenRect);
            if (!rect || rect[6] <= 0 || rect[7] <= 0) return;
            int width = rect[6], height = rect[7];
            Match(width, height);
            int shownWidth = width, shownHeight = height;
            if (Screen::moviePlaying) {
                if (double(width) / height < WideAspect) shownHeight = int(std::lround(width / WideAspect));
                else shownWidth = int(std::lround(height * WideAspect));
            }
            rect[0] = (width - shownWidth) / 2;
            rect[1] = (height - shownHeight) / 2;
            rect[2] = rect[0] + shownWidth - 1;
            rect[3] = rect[1] + shownHeight - 1;
        }

        bool Install()
        {
            auto site = Code::FindOne("Screen fit", "89 5F 18 89 77 1C F3 0F 10 0D ?? ?? ?? ?? F2 0F 58 04 C5");
            auto caller = Code::FindOne("Screen fit caller", "8B 0D ?? ?? ?? ?? 52 E8 ?? ?? ?? ?? 6A FA");
            if (!site || !caller) return false;
            if (Code::CallTarget(caller + 7) != site - 0x2D) { spdlog::error("Screen fit: caller does not call the fit"); return false; }
            aspect = Code::Absolute<float>(site + 10);
            screenRect = Code::Absolute<std::uint8_t*>(caller + 2);
            if (std::fabs(*aspect - WideAspect) > 0.001) { spdlog::error("Screen fit: unexpected aspect {}", *aspect); return false; }
            fit = safetyhook::create_mid(site + 6, &Fitting);
            FillScreen();
            return bool(fit);
        }
    }

    namespace Camera
    {
        float Widen(float fovY)
        {
            double halfTan = std::tan(fovY * 0.5);
            if (Screen::Aspect() < WideAspect) halfTan *= WideAspect / Screen::Aspect();
            halfTan *= settings.fovPercent / 100.0;
            return float(2.0 * std::atan(halfTan));
        }

        SafetyHookMid projection;

        void Project(safetyhook::Context& ctx)
        {
            auto* args = reinterpret_cast<float*>(ctx.ebx + 8);
            if (std::fabs(args[1] - WideAspect) > 0.01) return;
            Fit::Match(*Screen::width, *Screen::height);
            args[0] = Widen(args[0]);
            args[1] = Screen::Aspect();
        }

        std::vector<SafetyHookMid> sceneHooks;

        void SceneAspect(safetyhook::Context& ctx) { ctx.xmm0.f32[0] = Screen::Aspect(); }

        void SceneFov(safetyhook::Context& ctx) { ctx.xmm0.f32[0] = Widen(ctx.xmm0.f32[0]); }

        bool Install()
        {
            auto scenes = Code::FindAll(Code::Game(), "F3 0F 10 05 ?? ?? ?? ?? 51 8D 8D ?? FF FF FF F3 0F 11 04 24 E8 ?? ?? ?? ?? F3 0F 10 46 14 51");
            if (scenes.size() != 2) { spdlog::error("Scene cameras: {} matches, expected 2", scenes.size()); return false; }
            auto site = Code::FindOne("Camera projection", "F3 0F 10 43 0C F3 0F 11 44 24 04 F3 0F 10 43 08 F3 0F 11 04 24 E8 ?? ?? ?? ?? F3 0F 6F 85");
            if (!site) return false;
            projection = safetyhook::create_mid(site, &Project);
            for (auto scene : scenes) {
                spdlog::info("Scene camera: exe+{:x}", scene - exeBase);
                sceneHooks.push_back(safetyhook::create_mid(scene + 8, &SceneAspect));
                sceneHooks.push_back(safetyhook::create_mid(scene + 30, &SceneFov));
            }
            return projection && std::ranges::all_of(sceneHooks, [](auto& h) { return bool(h); });
        }
    }

    namespace Canvas
    {
        float* matrix = nullptr;
        SafetyHookMid built;

        void Fit()
        {
            float w = float(*Screen::width), h = float(*Screen::height);
            if (w <= 0.0f || h <= 0.0f) return;
            if (Screen::moviePlaying) {
                matrix[0] = w / CanvasWidth;
                matrix[5] = h / CanvasHeight;
                matrix[12] = 0.0f;
                matrix[13] = 0.0f;
                return;
            }
            float scale = std::min(w / CanvasWidth, h / CanvasHeight);
            matrix[0] = scale;
            matrix[5] = scale;
            matrix[12] = std::round((w - CanvasWidth * scale) * 0.5f);
            matrix[13] = std::round((h - CanvasHeight * scale) * 0.5f);
        }

        void Built(safetyhook::Context&) { Fit(); }

        bool Install()
        {
            auto scaleSite = Code::FindOne("Canvas scale", "A1 ?? ?? ?? ?? B9 ?? ?? ?? ?? C7 85 D8 FF FF FF 00 00 80 3F C7 85 DC FF FF FF 00 00 80 3F");
            auto orthoSite = Code::FindOne("Canvas ortho", "E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8D 8D EC FF FF FF");
            if (!scaleSite || !orthoSite) return false;
            Screen::width = Code::Absolute<int>(scaleSite + 1);
            Screen::height = Screen::width + 1;
            matrix = Code::Absolute<float>(scaleSite + 6);
            spdlog::info("Screen size at exe+{:x}, canvas matrix at exe+{:x}", reinterpret_cast<std::uint8_t*>(Screen::width) - exeBase, reinterpret_cast<std::uint8_t*>(matrix) - exeBase);
            built = safetyhook::create_mid(orthoSite + 5, &Built);
            if (matrix[0] != 0.0f) Fit();
            return bool(built);
        }
    }

    namespace PixelLayout
    {
        SafetyHookMid local;

        bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f * std::max(1.0f, std::fabs(b)); }

        void Built(safetyhook::Context& ctx)
        {
            float w = float(*Screen::width), h = float(*Screen::height);
            float sx = w / CanvasWidth, sy = h / CanvasHeight;
            if (Near(sx, sy)) return;
            auto* scale = reinterpret_cast<float*>(ctx.esi + 0xd0);
            if (!Near(scale[0], sx) || !Near(scale[1], sy)) return;
            auto* m = reinterpret_cast<float*>(ctx.ebp - 0x40);
            float s = std::min(sx, sy);
            for (int i = 0; i < 3; ++i) { m[i] *= s / sx; m[4 + i] *= s / sy; }
            m[12] = m[12] * s / sx + std::round((w - CanvasWidth * s) * 0.5f);
            m[13] = m[13] * s / sy + std::round((h - CanvasHeight * s) * 0.5f);
        }

        bool Install()
        {
            auto site = Code::FindOne("Pixel layout", "8D 8E B0 00 00 00 50 8B 01 8B 80 C0 00 00 00 FF D0 50 8D 8D C0 FF FF FF E8 ?? ?? ?? ?? 8B 07");
            if (!site) return false;
            local = safetyhook::create_mid(site + 29, &Built);
            return bool(local);
        }
    }

    namespace FlatCamera
    {
        std::vector<SafetyHookMid> hooks;

        void Aspect(safetyhook::Context& ctx) { *reinterpret_cast<float*>(ctx.esp) = Screen::Aspect(); }

        void Width(safetyhook::Context& ctx)
        {
            if (Canvas::matrix[0] > 0.0f) *reinterpret_cast<float*>(ctx.esp) = float(*Screen::width) / Canvas::matrix[0];
        }

        bool Install()
        {
            auto aspects = Code::FindAll(Code::Game(), "C7 04 24 39 8E E3 3F E8");
            if (aspects.size() != 2) { spdlog::error("Flat cameras: {} matches, expected 2", aspects.size()); return false; }
            for (auto aspect : aspects) {
                auto widths = Code::FindAll({aspect, 0x80}, "C7 04 24 00 00 F0 43 E8");
                if (widths.size() != 1) { spdlog::error("Flat camera exe+{:x}: no width", aspect - exeBase); return false; }
                hooks.push_back(safetyhook::create_mid(aspect + 7, &Aspect));
                hooks.push_back(safetyhook::create_mid(widths[0] + 7, &Width));
            }
            return std::ranges::all_of(hooks, [](auto& h) { return bool(h); });
        }
    }

    namespace WorldLabel
    {
        SafetyHookMid projected;

        void Projected(safetyhook::Context& ctx)
        {
            float w = float(*Screen::width), h = float(*Screen::height);
            float s = Canvas::matrix[0];
            if (w <= 0.0f || h <= 0.0f || s <= 0.0f) return;
            auto* out = reinterpret_cast<float*>(ctx.esi);
            out[0] = (out[0] * w / CanvasWidth - Canvas::matrix[12]) / s;
            out[1] = (out[1] * h / CanvasHeight - Canvas::matrix[13]) / s;
        }

        bool Install()
        {
            auto site = Code::FindOne("World to canvas", "F3 0F 11 46 08 F3 0F 11 4E 04 5E 5D C3");
            if (!site) return false;
            projected = safetyhook::create_mid(site + 10, &Projected);
            return bool(projected);
        }
    }

    namespace NodePosition
    {
        SafetyHookMid converted;

        void Converted(safetyhook::Context& ctx)
        {
            float scale = Canvas::matrix[0];
            if (scale <= 0.0f || Screen::moviePlaying) return;
            auto* pixel = reinterpret_cast<float*>(ctx.ebp - 0x10);
            auto* layout = reinterpret_cast<float*>(ctx.ecx);
            layout[0] = (pixel[0] - Canvas::matrix[12]) / scale;
            layout[1] = (pixel[1] - Canvas::matrix[13]) / scale;
        }

        bool Install()
        {
            auto start = Code::FindOne("Node position", "F3 0F 59 0D ?? ?? ?? ?? F2 0F 58 04 C5 ?? ?? ?? ?? 66 0F 5A C0 F3 0F 5E C8 F3 0F 11 09");
            auto end = Code::FindOne("Node position end", "F3 0F 11 49 08 89 EC 5D 89 DC 5B C3");
            if (!start || !end || end < start || end - start > 0xA0) return false;
            converted = safetyhook::create_mid(end + 5, &Converted);
            return bool(converted);
        }
    }

    namespace Mouse
    {
        SafetyHookMid mapped;

        float ToCanvas(float normalized, int first, int last, float offset, float size)
        {
            float pixel = first + normalized * float(last - first + 1);
            return std::clamp((pixel - offset) / Canvas::matrix[0] / size, 0.0f, 1.0f);
        }

        void Mapped(safetyhook::Context& ctx)
        {
            auto* rect = reinterpret_cast<int*>(ctx.esi);
            auto* position = reinterpret_cast<float*>(ctx.esi + 0x10);
            if (Canvas::matrix[0] <= 0.0f || Screen::moviePlaying) return;
            position[0] = ToCanvas(position[0], rect[0], rect[2], Canvas::matrix[12], CanvasWidth);
            position[1] = ToCanvas(position[1], rect[1], rect[3], Canvas::matrix[13], CanvasHeight);
        }

        bool Install()
        {
            auto site = Code::FindOne("Mouse position", "F3 0F 11 4E 14 F3 0F 10 46 14 F3 0F 59 05");
            if (!site) return false;
            mapped = safetyhook::create_mid(site + 5, &Mapped);
            return bool(mapped);
        }
    }

    namespace Movie
    {
        struct MediaControl
        {
            void* vtable;
            long GetState(long timeout, long* state)
            {
                using Fn = long(__stdcall*)(MediaControl*, long, long*);
                return reinterpret_cast<Fn*>(vtable)[10](this, timeout, state);
            }
        };

        constexpr std::ptrdiff_t PlayerControl = 8;
        constexpr long Stopped = 0;

        SafetyHookMid open;
        SafetyHookMid present;
        std::uint8_t* player = nullptr;
        std::uint8_t* letterboxed = nullptr;

        void Opened(safetyhook::Context& ctx) { player = reinterpret_cast<std::uint8_t*>(ctx.ecx); }

        bool Playing()
        {
            if (!player) return false;
            auto* control = *reinterpret_cast<MediaControl**>(player + PlayerControl);
            long state = Stopped;
            return control && control->GetState(0, &state) >= 0 && state != Stopped;
        }

        void Presenting(safetyhook::Context&)
        {
            bool playing = Playing();
            if (playing == Screen::moviePlaying) return;
            Screen::moviePlaying = playing;
            *letterboxed = 1;
            Fit::FillScreen();
            Canvas::Fit();
        }

        bool Install()
        {
            auto closeFunction = Code::FindOne("Movie close", "56 89 CE 8B 06 FF 50 20 8B 4E 14 85 C9 74 0D 8B 01 51 FF 50 08 C7 46 14 00 00 00 00");
            auto blit = Code::FindOne("Screen present", "55 89 E5 83 EC 28 80 3D ?? ?? ?? ?? 00 0F 84");
            if (!closeFunction || !blit) return false;
            auto image = std::span(exeBase, reinterpret_cast<PIMAGE_NT_HEADERS>(exeBase + reinterpret_cast<PIMAGE_DOS_HEADER>(exeBase)->e_lfanew)->OptionalHeader.SizeOfImage);
            std::uint8_t* openFunction = nullptr;
            for (size_t i = 4; i + 4 <= image.size(); i += 4) {
                if (*reinterpret_cast<std::uint8_t**>(&image[i]) != closeFunction) continue;
                if (openFunction) { spdlog::error("Movie: player vtable not unique"); return false; }
                openFunction = *reinterpret_cast<std::uint8_t**>(&image[i - 4]);
            }
            if (!openFunction || memcmp(openFunction, "\x55\x89\xE5\x6A\xFF", 5) != 0) { spdlog::error("Movie: open not found"); return false; }
            spdlog::info("Movie open: exe+{:x}", openFunction - exeBase);
            letterboxed = Code::Absolute<std::uint8_t>(blit + 8);
            open = safetyhook::create_mid(openFunction, &Opened);
            present = safetyhook::create_mid(blit, &Presenting);
            return open && present;
        }
    }

    namespace Display
    {
        struct Size { int width; int height; } target{};

        void EnableDpiAwareness()
        {
            using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
            auto user32 = GetModuleHandleW(L"user32.dll");
            auto setContext = user32 ? reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
            if (!setContext || !setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
        }

        void ChooseTarget()
        {
            if (settings.width > 0 && settings.height > 0) target = {settings.width, settings.height};
            else target = {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
            spdlog::info("Target {}x{}", target.width, target.height);
        }

        void WriteGameConfig()
        {
            wchar_t* local = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return;
            auto folder = std::filesystem::path(local) / L"BANDAI NAMCO GAMES" / L"GOD EATER 2 RAGE BURST";
            CoTaskMemFree(local);
            std::error_code error;
            std::filesystem::create_directories(folder, error);
            auto config = (folder / L"config.ini").wstring();
            WritePrivateProfileStringW(L"GFX", L"Resolution_Width", std::to_wstring(target.width).c_str(), config.c_str());
            WritePrivateProfileStringW(L"GFX", L"Resolution_Height", std::to_wstring(target.height).c_str(), config.c_str());
            WritePrivateProfileStringW(L"GFX", L"Fullscreen", L"0", config.c_str());
        }

        RECT MonitorArea(HWND window)
        {
            MONITORINFO info{sizeof(info)};
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
            return info.rcMonitor;
        }

        RECT Placement(HWND window)
        {
            RECT monitor = MonitorArea(window);
            int mw = monitor.right - monitor.left, mh = monitor.bottom - monitor.top;
            double scale = std::min({1.0, double(mw) / target.width, double(mh) / target.height});
            int w = int(std::lround(target.width * scale)), h = int(std::lround(target.height * scale));
            int x = monitor.left + (mw - w) / 2, y = monitor.top + (mh - h) / 2;
            return {x, y, x + w, y + h};
        }

        constexpr DWORD Frame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME;
        constexpr DWORD EdgeStyles = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE;

        HWND gameWindow = nullptr;
        SafetyHookInline createA, createW, setLong, setPos;

        bool IsGameWindow(DWORD style, HWND parent) { return !parent && !(style & WS_CHILD) && (style & WS_CAPTION) == WS_CAPTION; }

        void Borderless(HWND window)
        {
            RECT place = Placement(window);
            setLong.stdcall<LONG>(window, GWL_STYLE, LONG((GetWindowLongW(window, GWL_STYLE) & ~Frame) | WS_POPUP));
            setLong.stdcall<LONG>(window, GWL_EXSTYLE, LONG(GetWindowLongW(window, GWL_EXSTYLE) & ~EdgeStyles));
            setPos.stdcall<BOOL>(window, HWND_TOP, place.left, place.top, place.right - place.left, place.bottom - place.top, SWP_FRAMECHANGED | SWP_NOACTIVATE);
        }

        HWND WINAPI CreateA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
        {
            bool game = !gameWindow && IsGameWindow(style, parent);
            HWND window = createA.stdcall<HWND>(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
            if (game && window) { gameWindow = window; Borderless(window); }
            return window;
        }

        HWND WINAPI CreateW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
        {
            bool game = !gameWindow && IsGameWindow(style, parent);
            HWND window = createW.stdcall<HWND>(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
            if (game && window) { gameWindow = window; Borderless(window); }
            return window;
        }

        LONG WINAPI SetLong(HWND window, int index, LONG value)
        {
            if (window == gameWindow && index == GWL_STYLE) value = LONG((DWORD(value) & ~Frame) | WS_POPUP);
            if (window == gameWindow && index == GWL_EXSTYLE) value = LONG(DWORD(value) & ~EdgeStyles);
            return setLong.stdcall<LONG>(window, index, value);
        }

        BOOL WINAPI SetPos(HWND window, HWND after, int x, int y, int w, int h, UINT flags)
        {
            if (window == gameWindow && !(flags & SWP_NOSIZE && flags & SWP_NOMOVE)) {
                RECT place = Placement(window);
                x = place.left; y = place.top; w = place.right - place.left; h = place.bottom - place.top;
                flags &= ~(SWP_NOSIZE | SWP_NOMOVE);
            }
            return setPos.stdcall<BOOL>(window, after, x, y, w, h, flags);
        }

        struct PresentParameters
        {
            UINT width, height, format, count, multisample;
            DWORD quality, swapEffect;
            HWND window;
            BOOL windowed, depthStencil;
            UINT depthFormat;
            DWORD flags;
            UINT refreshRate, interval;
        };

        constexpr int CreateDeviceSlot = 16;
        constexpr int ResetSlot = 16;

        SafetyHookInline create9, createDevice, reset;

        void KeepWindowed(PresentParameters* parameters)
        {
            if (!parameters) return;
            parameters->windowed = TRUE;
            parameters->refreshRate = 0;
        }

        void* Slot(void* object, int slot) { return (*reinterpret_cast<void***>(object))[slot]; }

        long WINAPI Reset(void* device, PresentParameters* parameters)
        {
            KeepWindowed(parameters);
            return reset.stdcall<long>(device, parameters);
        }

        long WINAPI CreateDevice(void* d3d, UINT adapter, DWORD type, HWND focus, DWORD behavior, PresentParameters* parameters, void** device)
        {
            KeepWindowed(parameters);
            long result = createDevice.stdcall<long>(d3d, adapter, type, focus, behavior, parameters, device);
            if (result >= 0 && device && *device && !reset) reset = safetyhook::create_inline(Slot(*device, ResetSlot), &Reset);
            return result;
        }

        void* WINAPI Create9(UINT version)
        {
            void* d3d = create9.stdcall<void*>(version);
            if (d3d && !createDevice) createDevice = safetyhook::create_inline(Slot(d3d, CreateDeviceSlot), &CreateDevice);
            return d3d;
        }

        void Install()
        {
            if (auto d3d9 = LoadLibraryW(L"d3d9.dll")) create9 = safetyhook::create_inline(GetProcAddress(d3d9, "Direct3DCreate9"), &Create9);
            spdlog::info("Windowed hook {}", create9 ? "ok" : "FAILED");
            auto user32 = LoadLibraryW(L"user32.dll");
            createA = safetyhook::create_inline(GetProcAddress(user32, "CreateWindowExA"), &CreateA);
            createW = safetyhook::create_inline(GetProcAddress(user32, "CreateWindowExW"), &CreateW);
            setLong = safetyhook::create_inline(GetProcAddress(user32, "SetWindowLongA"), &SetLong);
            setPos = safetyhook::create_inline(GetProcAddress(user32, "SetWindowPos"), &SetPos);
            spdlog::info("Borderless hooks {}", createA && createW && setLong && setPos ? "ok" : "FAILED");
        }
    }

    namespace Modes
    {
        SafetyHookMid chosen;

        void Chosen(safetyhook::Context& ctx)
        {
            ctx.edx = std::uint32_t(Display::target.width);
            ctx.ebx = std::uint32_t(Display::target.height);
        }

        bool Install()
        {
            auto site = Code::FindOne("Display mode", "8B 95 CC FF FF FF 8B 9D D0 FF FF FF 89 15 ?? ?? ?? ?? 89 15 ?? ?? ?? ?? 89 1D");
            if (!site) return false;
            chosen = safetyhook::create_mid(site + 12, &Chosen);
            return bool(chosen);
        }
    }

    namespace HudAnchor
    {
        enum LayoutKind { OtherLayout, IndicatorLayout, FieldLayout };

        constexpr std::ptrdiff_t RadarEndSlack = 0x40;
        constexpr std::ptrdiff_t RadarMaxSize = 0x4000;
        constexpr ULONGLONG MissionTimeout = 500;

        SafetyHookMid sprite;
        SafetyHookMid node;
        std::uintptr_t radarCode[2]{};
        std::unordered_map<std::uintptr_t, int> layouts;
        std::mutex layoutsLock;
        std::atomic<ULONGLONG> missionSeen{0};
        std::atomic<ULONGLONG> radarSeen{0};
        constexpr ULONGLONG RadarTimeout = 200;
        thread_local float shifted[16];

        std::uintptr_t Read(std::uintptr_t address)
        {
            return IsBadReadPtr(reinterpret_cast<void*>(address), sizeof(std::uintptr_t)) ? 0 : *reinterpret_cast<std::uintptr_t*>(address);
        }

        int Classify(std::uintptr_t root)
        {
            auto child = Read(root);
            auto table = child ? Read(Read(child + 0x84)) : 0;
            auto name = table ? Read(table + 0x10) : 0;
            if (!name || IsBadReadPtr(reinterpret_cast<void*>(name), 16)) return OtherLayout;
            std::string_view text(reinterpret_cast<const char*>(name), strnlen(reinterpret_cast<const char*>(name), 64));
            if (text.starts_with("ssa_Indicator")) return IndicatorLayout;
            if (text.starts_with("Field_")) return FieldLayout;
            return OtherLayout;
        }

        int LayoutOf(std::uintptr_t root)
        {
            auto key = root ^ (*reinterpret_cast<std::uintptr_t*>(root + 0x10) << 1);
            std::scoped_lock lock(layoutsLock);
            auto it = layouts.find(key);
            if (it == layouts.end()) it = layouts.emplace(key, Classify(root)).first;
            return it->second;
        }

        void MarkMission() { missionSeen = GetTickCount64(); }

        bool InMission() { return GetTickCount64() - missionSeen < MissionTimeout; }

        bool Offsets(float& dx, float& dy)
        {
            float scale = Canvas::matrix[0];
            if (Screen::moviePlaying || scale <= 0.0f || settings.hudLayout == Centered) return false;
            if (settings.hudLayout == EdgesUnlessWide && Screen::Aspect() >= WideAspect - 0.01) return false;
            dx = Canvas::matrix[12] / scale;
            dy = Canvas::matrix[13] / scale;
            return dx >= 0.5f || dy >= 0.5f;
        }

        void Shift(float* m, float dx, float dy)
        {
            m[12] += m[12] < CanvasWidth * 0.5f ? -dx : dx;
            m[13] += m[13] < CanvasHeight * 0.5f ? -dy : dy;
        }

        void SpriteBuilt(safetyhook::Context& ctx)
        {
            auto* stack = reinterpret_cast<std::uintptr_t*>(ctx.esp);
            if (stack[0] < radarCode[0] || stack[0] >= radarCode[1]) return;
            MarkMission();
            radarSeen = GetTickCount64();
            float dx, dy;
            if (!Offsets(dx, dy)) return;
            memcpy(shifted, reinterpret_cast<float*>(stack[2]), sizeof(shifted));
            shifted[12] += dx;
            shifted[13] -= dy;
            stack[2] = reinterpret_cast<std::uintptr_t>(shifted);
        }

        void NodePlaced(safetyhook::Context& ctx)
        {
            auto parent = ctx.ebx;
            if (!parent || *reinterpret_cast<std::uintptr_t*>(parent + 0x14)) return;
            int kind = LayoutOf(parent);
            if (kind == OtherLayout) return;
            if (kind == FieldLayout) MarkMission();
            else if (!InMission()) return;
            float dx, dy;
            if (Offsets(dx, dy)) Shift(reinterpret_cast<float*>(ctx.edi + 0x120), dx, dy);
        }

        SafetyHookMid flatShift;

        void FlatShifted(safetyhook::Context& ctx)
        {
            float dx, dy;
            if (GetTickCount64() - radarSeen > RadarTimeout || !Offsets(dx, dy)) return;
            ctx.xmm0.f32[0] += dx;
            ctx.xmm0.f32[1] -= dy;
        }

        bool Install()
        {
            auto flat = Code::FindOne("Flat camera shift", "0F 28 05 ?? ?? ?? ?? 8D 85 E0 FF FF FF 50 8D 8D A0 FF FF FF 0F 29 85 E0 FF FF FF E8");
            if (flat) flatShift = safetyhook::create_mid(flat + 7, &FlatShifted);
            auto wrapper = Code::FindOne("Sprite wrapper", "55 89 E5 E8 ?? ?? ?? ?? 84 C0 74 04 31 C0 5D C3 5D E9");
            auto placed = Code::FindOne("Node world", "8D 87 50 01 00 00 50 8D 87 10 01 00 00 50 8D 85 7C FF FF FF 50 E8 ?? ?? ?? ?? 83 C4 44");
            auto radarStart = Code::FindOne("Radar start", "55 89 E5 81 EC 9C 00 00 00 A1 ?? ?? ?? ?? 31 E8 89 85 FC FF FF FF 56 8B 35 ?? ?? ?? ?? 89 8D 80 FF FF FF 89 B5 88 FF FF FF 85 F6");
            auto radarEnd = Code::FindOne("Radar end", "6A 00 6A 00 E8 ?? ?? ?? ?? 6A 01 6A 07 6A 01 E8 ?? ?? ?? ?? 6A 01 6A 00 6A 00 6A 00 6A 02 6A 01 E8 ?? ?? ?? ?? 83 C4 38");
            if (!wrapper || !placed || !radarStart || !radarEnd) return false;
            if (radarEnd <= radarStart || radarEnd - radarStart > RadarMaxSize || radarEnd[-5] != 0xE8 || Code::CallTarget(radarEnd - 5) != wrapper) {
                spdlog::error("Radar code range not recognised");
                return false;
            }
            radarCode[0] = std::uintptr_t(radarStart);
            radarCode[1] = std::uintptr_t(radarEnd + RadarEndSlack);
            sprite = safetyhook::create_mid(Code::CallTarget(wrapper + 17), &SpriteBuilt);
            node = safetyhook::create_mid(placed + 26, &NodePlaced);
            return sprite && node;
        }
    }


    void Install()
    {
        const char* decryptedCode = "A1 ?? ?? ?? ?? B9 ?? ?? ?? ?? C7 85 D8 FF FF FF 00 00 80 3F C7 85 DC FF FF FF 00 00 80 3F";
        if (!Code::WaitForCode(decryptedCode)) { spdlog::error("Game code not found"); return; }
        auto report = [](const char* what, bool ok) { spdlog::info("{} {}", what, ok ? "ok" : "FAILED"); return ok; };
        report("Display mode", Modes::Install());
        if (!report("Canvas", Canvas::Install())) return;
        bool fit = report("Screen fit", Fit::Install());
        report("Camera", Camera::Install());
        report("Mouse", Mouse::Install());
        report("Pixel layout", PixelLayout::Install());
        report("Node position", NodePosition::Install());
        report("World labels", WorldLabel::Install());
        report("Flat cameras", FlatCamera::Install());
        report("HUD anchor", HudAnchor::Install());
        report("Movie", fit && Movie::Install());
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        return _wcsicmp(std::filesystem::path(path).filename().c_str(), L"GE2RB.exe") == 0;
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
    Display::EnableDpiAwareness();
    Display::ChooseTarget();
    Display::WriteGameConfig();
    Display::Install();

    if (HANDLE thread = CreateThread(nullptr, 0, [](LPVOID) -> DWORD { Install(); return 0; }, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
