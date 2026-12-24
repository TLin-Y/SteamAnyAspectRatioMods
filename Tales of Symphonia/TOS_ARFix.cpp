#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <ranges>
#include <span>
#include <array>
#include <atomic>
#include <bit>
#include <limits>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr float WideAspect = 16.0f / 9.0f;
    constexpr int CanvasWidth = 1280;
    constexpr int CanvasHeight = 720;
    constexpr float CanvasHalfWidth = CanvasWidth / 2.0f;
    constexpr float CanvasHalfHeight = CanvasHeight / 2.0f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    auto* exeBase = reinterpret_cast<std::uint8_t*>(exeModule);
    std::filesystem::path fixFolder;
    std::atomic<ULONGLONG> lastMovieQuad = 0;

    enum HudLayout { Edges = 0, Centered = 1, EdgesUnlessWide = 2 };

    struct Settings
    {
        int width = 1280;
        int height = 800;
        float fov = 1.0f;
        int hudLayout = EdgesUnlessWide;
        int softFilter = 0;
        int bloom = 1;
        int skipIntro = 1;
        int fps = 60;
        int fastSpeed = 2;
    } settings;

    void OpenLog()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        fixFolder = std::filesystem::path(path).remove_filename();
        try {
            spdlog::set_default_logger(spdlog::basic_logger_mt("TOS", (fixFolder / "TOS_ARFix.log").string(), true));
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    std::filesystem::path IniPath() { return fixFolder / "TOS_ARFix.ini"; }

    Settings ReadSettings()
    {
        Settings read;
        std::ifstream file(IniPath());
        if (!file) { spdlog::warn("INI not found, using defaults"); return read; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", read.width);
        inipp::get_value(ini.sections["Resolution"], "Height", read.height);
        inipp::get_value(ini.sections["FOV"], "Multiplier", read.fov);
        inipp::get_value(ini.sections["HUD"], "Layout", read.hudLayout);
        inipp::get_value(ini.sections["Image"], "SoftFilter", read.softFilter);
        inipp::get_value(ini.sections["Image"], "Bloom", read.bloom);
        inipp::get_value(ini.sections["Intro"], "Skip", read.skipIntro);
        inipp::get_value(ini.sections["Frame Rate"], "FPS", read.fps);
        inipp::get_value(ini.sections["Game Speed"], "Fast", read.fastSpeed);
        if (!(read.fov >= 0.5f && read.fov <= 2.0f)) read.fov = 1.0f;
        if (read.hudLayout < Edges || read.hudLayout > EdgesUnlessWide) read.hudLayout = EdgesUnlessWide;
        read.fps = std::clamp(read.fps, 30, 240);
        read.fastSpeed = std::clamp(read.fastSpeed, 2, 4);
        if (read.width <= 0 || read.height <= 0) std::tie(read.width, read.height) = Util::GetPhysicalDesktopDimensions();
        spdlog::info("{}x{}, FOV {}, HUD layout {}, soft filter {}, bloom {}, skip intro {}, {} fps, F9 speed {}x",
            read.width, read.height, read.fov, read.hudLayout, read.softFilter, read.bloom, read.skipIntro, read.fps, read.fastSpeed);
        return read;
    }

    void ReloadChangedSettings()
    {
        static std::filesystem::file_time_type seen{};
        static ULONGLONG nextCheck = 0;
        if (GetTickCount64() < nextCheck) return;
        nextCheck = GetTickCount64() + 1000;
        std::error_code error;
        auto written = std::filesystem::last_write_time(IniPath(), error);
        if (error || written == seen) return;
        bool firstCheck = seen == std::filesystem::file_time_type{};
        seen = written;
        if (firstCheck) return;
        auto changed = ReadSettings();
        changed.width = settings.width;
        changed.height = settings.height;
        settings = changed;
    }

    float Aspect() { return float(settings.width) / float(settings.height); }
    float WiderThanCanvas() { return std::max(1.0f, Aspect() / WideAspect); }
    float TallerThanCanvas() { return std::max(1.0f, WideAspect / Aspect()); }

    namespace Code
    {
        std::span<std::uint8_t> Text()
        {
            auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(exeBase + reinterpret_cast<PIMAGE_DOS_HEADER>(exeBase)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            return {exeBase + section->VirtualAddress, section->Misc.VirtualSize};
        }

        std::uint8_t* FindOne(const char* name, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            auto text = Text();
            std::uint8_t* found = nullptr;
            int matches = 0;
            for (size_t i = 0; i + bytes.size() <= text.size(); ++i) {
                size_t j = 0;
                while (j < bytes.size() && (bytes[j] < 0 || text[i + j] == bytes[j])) ++j;
                if (j == bytes.size()) { found = text.data() + i; ++matches; }
            }
            if (matches != 1) { spdlog::error("{}: {} matches, expected 1", name, matches); return nullptr; }
            spdlog::info("{}: exe+{:x}", name, found - exeBase);
            return found;
        }

        template <typename T> T* Operand(std::uint8_t* at) { return *reinterpret_cast<T**>(at); }

        std::vector<SafetyHookMid> hooks;

        bool Hook(std::uint8_t* at, safetyhook::MidHookFn callback)
        {
            hooks.push_back(safetyhook::create_mid(at, callback));
            if (!hooks.back()) spdlog::error("Hook at exe+{:x} failed", at - exeBase);
            return bool(hooks.back());
        }

        template <typename T> T& Stack(safetyhook::Context& ctx, int offset) { return *reinterpret_cast<T*>(ctx.esp + offset); }
        template <typename T> T& Local(safetyhook::Context& ctx, int offset) { return *reinterpret_cast<T*>(ctx.ebp + offset); }
    }

    namespace Window
    {
        HWND game = nullptr;
        SafetyHookInline create, setLong, setPos;

        RECT Placement(HWND window)
        {
            MONITORINFO info{sizeof(info)};
            GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
            auto monitor = info.rcMonitor;
            int monitorWidth = monitor.right - monitor.left, monitorHeight = monitor.bottom - monitor.top;
            double scale = std::min({1.0, double(monitorWidth) / settings.width, double(monitorHeight) / settings.height});
            int width = int(std::lround(settings.width * scale)), height = int(std::lround(settings.height * scale));
            constexpr int ScreenSizeSlack = 4;
            if (monitorWidth - width <= ScreenSizeSlack && monitorHeight - height <= ScreenSizeSlack) return monitor;
            int x = monitor.left + (monitorWidth - width) / 2, y = monitor.top + (monitorHeight - height) / 2;
            return {x, y, x + width, y + height};
        }

        BOOL WINAPI SetPos(HWND window, HWND after, int x, int y, int width, int height, UINT flags)
        {
            if (window == game) {
                auto place = Placement(window);
                x = place.left;
                y = place.top;
                width = place.right - place.left;
                height = place.bottom - place.top;
                flags &= ~(SWP_NOSIZE | SWP_NOMOVE);
            }
            return setPos.stdcall<BOOL>(window, after, x, y, width, height, flags);
        }

        LONG WINAPI SetLong(HWND window, int index, LONG value)
        {
            if (window == game && index == GWL_STYLE) value = LONG(WS_POPUP | (DWORD(value) & WS_VISIBLE));
            return setLong.stdcall<LONG>(window, index, value);
        }

        HWND WINAPI Create(DWORD exStyle, LPCSTR className, LPCSTR title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
        {
            HWND window = create.stdcall<HWND>(exStyle, className, title, style, x, y, width, height, parent, menu, instance, param);
            if (!game && window && !parent && (style & WS_CAPTION) == WS_CAPTION) {
                game = window;
                SetWindowLongA(window, GWL_STYLE, LONG(style));
                SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOZORDER);
            }
            return window;
        }

        bool Install()
        {
            auto user32 = GetModuleHandleW(L"user32.dll");
            create = safetyhook::create_inline(GetProcAddress(user32, "CreateWindowExA"), &Create);
            setLong = safetyhook::create_inline(GetProcAddress(user32, "SetWindowLongA"), &SetLong);
            setPos = safetyhook::create_inline(GetProcAddress(user32, "SetWindowPos"), &SetPos);
            return create && setLong && setPos;
        }
    }

    namespace Screen
    {
        int* width = nullptr;
        int* height = nullptr;
        int* backBufferWidth = nullptr;
        int* backBufferHeight = nullptr;
        int* textureWidth = nullptr;
        int* antialiasing = nullptr;
        int activeAntialiasing = 0;
        D3DPRESENT_PARAMETERS* present = nullptr;
        std::uint8_t* windowed = nullptr;

        void ForceSize()
        {
            *width = settings.width;
            *height = settings.height;
            textureWidth[0] = settings.width;
            textureWidth[1] = settings.height;
            *windowed = 1;
        }

        void SizeChosen(safetyhook::Context& ctx)
        {
            ForceSize();
            ctx.edx = settings.width;
        }

        void CreateTargets(safetyhook::Context&)
        {
            ForceSize();
            *backBufferWidth = settings.width;
            *backBufferHeight = settings.height;
            present->BackBufferWidth = settings.width;
            present->BackBufferHeight = settings.height;
            present->Windowed = TRUE;
            activeAntialiasing = *antialiasing;
        }

        void FillWindow(safetyhook::Context& ctx)
        {
            ctx.edi = settings.width;
            ctx.ebx = settings.height;
            Code::Local<int>(ctx, -0x14) = 0;
            Code::Local<int>(ctx, -0x18) = 0;
        }

        void RequestFullResolution(safetyhook::Context& ctx)
        {
            ctx.edi = CanvasWidth;
            ctx.ebx = CanvasHeight;
        }

        void RequestFullDepth(safetyhook::Context& ctx)
        {
            ctx.ecx = CanvasWidth;
            ctx.eax = CanvasHeight;
        }

        void RequestFullLayers(safetyhook::Context&)
        {
            *width = CanvasWidth;
            *height = CanvasHeight;
        }

        void LayersRequested(safetyhook::Context&) { ForceSize(); }

        void ClipToCanvas(safetyhook::Context& ctx)
        {
            auto* canvas = &Code::Local<int>(ctx, 8);
            auto* pixels = &Code::Local<LONG>(ctx, -0x14);
            float scale = std::min(settings.width / float(CanvasWidth), settings.height / float(CanvasHeight));
            auto map = [&](int at, int canvasSize, int size) {
                if (at <= 0) return 0L;
                if (at >= canvasSize) return long(size);
                return std::lround((size - canvasSize * scale) / 2 + at * scale);
            };
            pixels[0] = map(canvas[0], CanvasWidth, settings.width);
            pixels[1] = map(canvas[1], CanvasHeight, settings.height);
            pixels[2] = map(canvas[2], CanvasWidth, settings.width);
            pixels[3] = map(canvas[3], CanvasHeight, settings.height);
        }

        void AskForWindowed(safetyhook::Context& ctx) { ctx.ebx = (ctx.ebx & ~0xFFu) | 1; }

        std::uint8_t* resetDevice = nullptr;

        void KeepSizeOverSavedOptions(safetyhook::Context& ctx)
        {
            AskForWindowed(ctx);
            if (*antialiasing != activeAntialiasing) ctx.eip = reinterpret_cast<std::uintptr_t>(resetDevice);
            Code::Local<int>(ctx, -0xB4) = settings.width;
            Code::Local<int>(ctx, -0xB8) = settings.height;
        }

        void KeepSizeOverMenu(safetyhook::Context& ctx)
        {
            AskForWindowed(ctx);
            ctx.esi = settings.width;
            ctx.edi = settings.height;
        }

        std::uint8_t* smallTarget = nullptr;

        void Clip(safetyhook::Context& ctx) { if (!*smallTarget) ClipToCanvas(ctx); }

        bool Install()
        {
            auto chosen = Code::FindOne("Window size", "8B 15 ?? ?? ?? ?? 38 1D ?? ?? ?? ?? 75 12 38 1D ?? ?? ?? ?? 75 0A 8B 3D ?? ?? ?? ?? 8B F2 EB 07 BE 40 00 00 00 8B FE 8B 0D ?? ?? ?? ?? 6A 38 53 68 ?? ?? ?? ?? 89 3D ?? ?? ?? ?? 89 35 ?? ?? ?? ?? 89 15 ?? ?? ?? ?? 89 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 0F B6 15");
            auto targets = Code::FindOne("Render targets", "A1 ?? ?? ?? ?? DB 05 ?? ?? ?? ?? 85 C0 79 06 D8 05 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? D9 5D E4 DB 05");
            auto fit = Code::FindOne("16:9 fit", "56 6A 10 68 C4 00 00 00 E8 ?? ?? ?? ?? 83 C4 0C 89 45 E4 89 75 FC 3B C6");
            auto scene = Code::FindOne("Scene target", "81 FF 00 05 00 00 72 05 BF 00 05 00 00 81 FB D0 02 00 00 72 05 BB D0 02 00 00");
            auto clip = Code::FindOne("Clip rectangle", "89 45 F8 A1 ?? ?? ?? ?? 8B 08 8D 55 EC 52 50 8B 81 2C 01 00 00");
            auto targetFlag = Code::FindOne("Small target flag", "D9 E8 80 3D ?? ?? ?? ?? 00 D9 55 E0 D9 5D E8 75");
            auto savedOptions = Code::FindOne("Saved options", "38 1D ?? ?? ?? ?? 75 20 8B 8D 4C FF FF FF 39 0D ?? ?? ?? ?? 75 12 8B 95 48 FF FF FF 39 15");
            auto optionsMenu = Code::FindOne("Options menu", "38 1D ?? ?? ?? ?? 75 14 39 35 ?? ?? ?? ?? 75 0C 39 3D");
            auto depth = Code::FindOne("Depth target", "6A 4B 6A 02 50 51 8D 7D FC E8");
            auto layers = Code::FindOne("Screen layers", "E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 33 C9 51 B8 ?? ?? ?? ?? 50 A1 ?? ?? ?? ?? 50 B8");
            if (!depth || !layers || !savedOptions || !optionsMenu || !chosen || !targets || !fit || !scene || !clip || !targetFlag) return false;
            width = Code::Operand<int>(chosen + 2);
            height = Code::Operand<int>(chosen + 24);
            present = Code::Operand<D3DPRESENT_PARAMETERS>(chosen + 49);
            backBufferHeight = Code::Operand<int>(chosen + 55);
            backBufferWidth = Code::Operand<int>(chosen + 61);
            textureWidth = Code::Operand<int>(chosen + 67);
            antialiasing = textureWidth + 2;
            constexpr int ResetOffset = 0x28;
            resetDevice = savedOptions + ResetOffset;
            windowed = Code::Operand<std::uint8_t>(chosen + 85);
            smallTarget = Code::Operand<std::uint8_t>(targetFlag + 4);
            constexpr int EntryBeforePattern = 0x28;
            auto entry = targets - EntryBeforePattern;
            if (entry[0] != 0x55 || entry[1] != 0x8B || entry[2] != 0xEC) { spdlog::error("Render targets: unexpected entry"); return false; }
            return Code::Hook(chosen + 6, &SizeChosen) && Code::Hook(entry, &CreateTargets) && Code::Hook(fit, &FillWindow)
                && Code::Hook(scene + 26, &RequestFullResolution) && Code::Hook(clip + 3, &Clip)
                && Code::Hook(savedOptions, &KeepSizeOverSavedOptions) && Code::Hook(optionsMenu, &KeepSizeOverMenu)
                && Code::Hook(depth, &RequestFullDepth) && Code::Hook(layers + 5, &RequestFullLayers) && Code::Hook(layers + 10, &LayersRequested);
        }
    }

    namespace GameMode
    {
        enum { Title = 1, SelectLoad = 2, SelectCustom = 3, TitleStart = 15, Record = 16, SoundTest = 17 };

        std::uint8_t* current = nullptr;

        int Current() { return *current & 0x7F; }

        bool InTitleMenus()
        {
            switch (Current()) {
                case Title: case SelectLoad: case SelectCustom: case TitleStart: case Record: case SoundTest: return true;
                default: return false;
            }
        }

        bool Install()
        {
            auto request = Code::FindOne("Game mode", "D9 05 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? D9 5C 24 04 66 A3");
            if (request) current = Code::Operand<std::uint8_t>(request + 8);
            return request;
        }
    }

    namespace Camera
    {
        constexpr float SceneNearPlane = 100.0f;

        float FovMultiplier() { return GameMode::Current() == GameMode::Title ? 1.0f : settings.fov; }

        bool sceneCameraUsed = false;

        void Perspective(safetyhook::Context& ctx)
        {
            sceneCameraUsed = true;
            auto& fov = Code::Stack<float>(ctx, 4);
            auto& aspect = Code::Stack<float>(ctx, 8);
            auto nearPlane = Code::Stack<float>(ctx, 12);
            if (std::fabs(aspect - WideAspect) > 0.01f) return;
            float halfTan = std::tan(fov * 0.5f) * TallerThanCanvas();
            if (nearPlane == SceneNearPlane) halfTan *= FovMultiplier();
            fov = 2.0f * std::atan(halfTan);
            aspect = Aspect();
        }

        float* worldMapProjection = nullptr;

        void WorldMap(safetyhook::Context&)
        {
            float& scaleX = worldMapProjection[0];
            float& scaleY = worldMapProjection[5];
            scaleY /= TallerThanCanvas() * settings.fov;
            scaleX = scaleY / Aspect();
        }

        bool Install()
        {
            auto perspective = Code::FindOne("Perspective", "55 8B EC 83 EC 38 D9 45 08 89 45 F8 89 45 FC D9 5D D0 D9 45 0C 8D 45 D0");
            auto worldMap = Code::FindOne("World map projection", "D9 1D ?? ?? ?? ?? D9 1D ?? ?? ?? ?? 66 39 3D ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? 8B 86 C0 F8 09 00");
            if (!perspective || !worldMap) return false;
            constexpr int FirstWrittenElement = 14;
            worldMapProjection = Code::Operand<float>(worldMap + 2) - FirstWrittenElement;
            return Code::Hook(perspective, &Perspective) && Code::Hook(worldMap + 12, &WorldMap);
        }
    }

    namespace Canvas
    {
        std::uint8_t* movieDraw = nullptr;
        float shiftX = 0.0f;
        float shiftUp = 0.0f;

        void Projection(safetyhook::Context& ctx)
        {
            auto* bounds = &Code::Stack<float>(ctx, 4);
            if (bounds[0] != -CanvasHalfWidth || bounds[1] != CanvasHalfWidth || std::fabs(bounds[2]) != CanvasHalfHeight) return;
            bounds[0] *= WiderThanCanvas();
            bounds[1] *= WiderThanCanvas();
            bounds[2] *= TallerThanCanvas();
            bounds[3] *= TallerThanCanvas();
        }

        struct Point { float x, y, z; };

        void Quad(safetyhook::Context& ctx)
        {
            constexpr int PointsOffset = 0x34;
            std::span<Point, 4> points(reinterpret_cast<Point*>(ctx.ecx + PointsOffset), 4);
            for (auto& point : points) { point.x += shiftX; point.y += shiftUp; }
            if (Code::Stack<std::uint8_t*>(ctx, 0) == movieDraw) {
                lastMovieQuad = GetTickCount64();
                return;
            }
            auto [left, right] = std::ranges::minmax(points | std::views::transform(&Point::x));
            auto [bottom, top] = std::ranges::minmax(points | std::views::transform(&Point::y));
            bool rectangle = std::ranges::all_of(points, [&](auto& point) {
                return (point.x == left || point.x == right) && (point.y == bottom || point.y == top);
            });
            if (!rectangle || left > -CanvasHalfWidth || right < CanvasHalfWidth) return;
            bool wholeCanvas = bottom <= -CanvasHalfHeight && top >= CanvasHalfHeight;
            for (auto& point : points) {
                point.x *= WiderThanCanvas();
                if (wholeCanvas) point.y *= TallerThanCanvas();
            }
        }

        std::vector<std::uint8_t*> visibilityTests;

        bool IsVisibilityTest(std::uint8_t* call)
        {
            constexpr int SearchLength = 0x80;
            constexpr float CharacterMargin = -128.0f, ObjectMargin = -320.0f;
            for (auto* at = call; at < call + SearchLength; ++at) {
                if (at[0] != 0xD9 || at[1] != 0x05) continue;
                auto* constant = Code::Operand<std::uint8_t>(at + 2);
                auto imageSize = reinterpret_cast<PIMAGE_NT_HEADERS>(exeBase + reinterpret_cast<PIMAGE_DOS_HEADER>(exeBase)->e_lfanew)->OptionalHeader.SizeOfImage;
                if (constant < exeBase || constant + sizeof(float) > exeBase + imageSize) continue;
                float value = *reinterpret_cast<float*>(constant);
                if (value == CharacterMargin || value == ObjectMargin) return true;
            }
            return false;
        }

        void FindVisibilityTests(std::uint8_t* worldToCanvas)
        {
            constexpr int CallLength = 5;
            auto text = Code::Text();
            for (size_t i = 0; i + 0x100 < text.size(); ++i) {
                auto* at = text.data() + i;
                if (*at == 0xE8 && Memory::GetRelativeAddr(at + 1) == worldToCanvas && IsVisibilityTest(at + CallLength))
                    visibilityTests.push_back(at + CallLength);
            }
            spdlog::info("Visibility tests: {}", visibilityTests.size());
        }

        void WorldToCanvas(safetyhook::Context& ctx)
        {
            if (std::ranges::contains(visibilityTests, Code::Local<std::uint8_t*>(ctx, 4))) return;
            auto* position = reinterpret_cast<float*>(ctx.ebx);
            position[0] = CanvasHalfWidth + (position[0] - CanvasHalfWidth) * WiderThanCanvas();
            position[1] = CanvasHalfHeight + (position[1] - CanvasHalfHeight) * TallerThanCanvas();
        }

        bool Install()
        {
            auto projection = Code::FindOne("Canvas projection", "55 8B EC 83 EC 50 D9 45 08 89 45 F8 D9 5D B8 89 45 FC D9 45 0C 8D 55 D0");
            auto movie = Code::FindOne("Movie quad", "C7 85 40 FF FF FF 00 00 00 00 C7 85 58 FF FF FF 0D 00 00 00 E8");
            auto world = Code::FindOne("World to canvas", "D9 44 24 24 D9 1B D9 44 24 28 D9 5B 04 D9 44 24 2C D9 5B 08 5B 8B E5 5D C3");
            if (!projection || !movie || !world) return false;
            constexpr int CallOffset = 20;
            auto quad = Memory::GetRelativeAddr(movie + CallOffset + 1);
            movieDraw = movie + CallOffset + 5;
            constexpr int EntryBeforePattern = 0x103;
            FindVisibilityTests(world - EntryBeforePattern);
            return Code::Hook(projection, &Projection) && Code::Hook(quad, &Quad) && Code::Hook(world + 17, &WorldToCanvas);
        }
    }

    namespace BattleHud
    {
        float SideBand() { return settings.hudLayout == Edges ? CanvasHalfWidth * (WiderThanCanvas() - 1.0f) : 0.0f; }
        float TopBand() { return settings.hudLayout == Centered ? 0.0f : CanvasHalfHeight * (TallerThanCanvas() - 1.0f); }

        void Party(safetyhook::Context&) { Canvas::shiftX = -SideBand(); Canvas::shiftUp = -TopBand(); }
        void Enemies(safetyhook::Context&) { Canvas::shiftX = SideBand(); }
        void Banner(safetyhook::Context&) { Canvas::shiftX = 0.0f; }
        void EnemyNames(safetyhook::Context&) { Canvas::shiftUp = TopBand(); }
        void Finished(safetyhook::Context&) { Canvas::shiftUp = 0.0f; }

        bool Install()
        {
            auto party = Code::FindOne("Battle party HUD", "8B 15 ?? ?? ?? ?? 81 7A 40 78 68 15 00 7C 20 8A 86 B9 90 00 00");
            auto enemies = Code::FindOne("Battle enemy HUD", "F6 86 CC 93 00 00 08 75 1E 8B 45");
            auto banner = Code::FindOne("Battle banner", "33 DB 66 39 9F D4 86 00 00 0F 84");
            auto names = Code::FindOne("Battle enemy names", "A1 ?? ?? ?? ?? C7 80 08 B2 15 00 15 00 00 0D C7 80 28 B2 15 00 90 02 00 00 C7 80 D0 A7 15 00 01 00 00 00 F6 86 CC 93 00 00 10");
            auto finished = Code::FindOne("Battle HUD end", "8B 88 40 93 00 00 51 E8 ?? ?? ?? ?? 83 C4 04 57 E8 ?? ?? ?? ?? 8B 4D F8");
            if (!party || !enemies || !banner || !names || !finished) return false;
            return Code::Hook(party, &Party) && Code::Hook(enemies, &Enemies) && Code::Hook(banner, &Banner)
                && Code::Hook(names, &EnemyNames) && Code::Hook(finished + 15, &Finished);
        }
    }

    namespace PostEffects
    {
        enum Slot { SoftFilter = 0x00, Bloom = 0x34 };
        constexpr std::uint32_t ZeroFlag = 0x40;

        void SkipDisabled(safetyhook::Context& ctx)
        {
            if ((ctx.eax == SoftFilter && !settings.softFilter) || (ctx.eax == Bloom && !settings.bloom)) ctx.eflags |= ZeroFlag;
        }

        void KeepRadius(float* radius)
        {
            radius[0] /= WiderThanCanvas();
            radius[1] /= TallerThanCanvas();
        }

        void Blur(safetyhook::Context& ctx) { KeepRadius(&Code::Stack<float>(ctx, 0x14)); }
        void Shrink(safetyhook::Context& ctx) { KeepRadius(&Code::Stack<float>(ctx, 0x0C)); }

        bool Install()
        {
            auto slots = Code::FindOne("Post effects", "80 BC 08 A4 00 00 00 00 8D 9C 08 A4 00 00 00 0F 84");
            auto blur = Code::FindOne("Blur", "55 8B EC 51 8B 48 04 56 8B 30 57 51 E8 ?? ?? ?? ?? 8B 4D 08 83 C4 04 6A 00 E8 ?? ?? ?? ?? D9 45 1C");
            auto shrink = Code::FindOne("Blur source", "55 8B EC 51 8B 48 04 56 8B 30 57 51 E8 ?? ?? ?? ?? 8B 4D 08 83 C4 04 6A 00 E8 ?? ?? ?? ?? D9 45 14");
            if (!slots || !blur || !shrink) return false;
            return Code::Hook(slots + 15, &SkipDisabled) && Code::Hook(blur, &Blur) && Code::Hook(shrink, &Shrink);
        }
    }

    namespace FrameRate
    {
        constexpr int TicksPerSecond = 60;
        constexpr int MostFramesPerList = 8;
        constexpr int MatrixRows = 12;
        constexpr float CameraCutDistance = 250.0f;
        constexpr float CameraCutTurn = 0.97f;
        constexpr float ObjectJump = 300.0f;
        constexpr float VertexJump = 150.0f;
        constexpr float QuadJump = 48.0f;
        constexpr int CacheLifetime = 64;

        enum DeviceSlot { PresentSlot = 17, SetTextureSlot = 65, DrawPrimitiveSlot = 81, DrawIndexedSlot = 82, SetDeclarationSlot = 87, SetShaderSlot = 92, SetConstantsSlot = 94, SetStreamSlot = 100 };
        enum BufferSlot { LockSlot = 11, UnlockSlot = 12 };
        enum Row { WorldViewProjection = 0, WorldView = 4, World = 8, Translation = 3 };

        using Vector = std::array<float, 4>;
        using Matrices = std::array<Vector, MatrixRows>;

        struct DrawKey
        {
            std::uintptr_t shader, source;
            UINT offset, first, start, count;
            bool operator==(const DrawKey&) const = default;
        };

        struct DrawKeyHash
        {
            size_t operator()(const DrawKey& key) const
            {
                size_t hash = 0;
                for (auto part : {key.shader, key.source, std::uintptr_t(key.offset), std::uintptr_t(key.first), std::uintptr_t(key.start), std::uintptr_t(key.count)})
                    hash = hash * 16777619u ^ part;
                return hash;
            }
        };

        using DrawLog = std::unordered_map<DrawKey, std::vector<Matrices>, DrawKeyHash>;

        struct QuadVertex { float x, y, z; DWORD color; float u, v; };
        using Quad = std::array<QuadVertex, 4>;
        using QuadUv = std::array<float, 8>;

        struct QuadUvHash
        {
            size_t operator()(const QuadUv& uv) const
            {
                size_t hash = 0;
                for (auto value : uv) hash = hash * 16777619u ^ std::bit_cast<std::uint32_t>(value);
                return hash;
            }
        };

        using QuadLog = std::unordered_map<QuadUv, std::vector<Quad>, QuadUvHash>;

        struct Mesh
        {
            std::vector<float> previous, current;
            void* target = nullptr;
            bool skinned = false;
            int lastList = 0;
        };

        struct ShaderReads { bool view = false, world = false; };

        struct Chunk { Chunk* next; std::uint8_t* end; };

        IDirect3DDevice9** device = nullptr;
        Chunk** frameList = nullptr;
        int* presentTicks = nullptr;
        UINT* presentInterval = nullptr;
        std::uintptr_t nestedRunner = 0, nestedList = 0;

        void* original[128]{};
        void* originalLock = nullptr;
        void* originalUnlock = nullptr;

        DWORD renderThread = 0;
        int listNumber = 0;
        bool inBetween = false;
        bool showFinal = true;
        double owedFrames = 0;
        bool fast = false;

        int Speed() { return fast ? settings.fastSpeed : 1; }

        void ToggleSpeedOnF9()
        {
            static bool held = false;
            bool down = (GetAsyncKeyState(VK_F9) & 0x8000) && GetForegroundWindow() == Window::game;
            if (down && !held) {
                fast = !fast;
                spdlog::info("Game speed {}x", Speed());
            }
            held = down;
        }
        float weight = 1.0f;
        LONGLONG frequency = 1, listDue = 0, presentDue = 0;

        Matrices constants{};
        IDirect3DVertexShader9* shader = nullptr;
        IDirect3DVertexDeclaration9* declaration = nullptr;
        IDirect3DBaseTexture9* texture = nullptr;
        IDirect3DVertexBuffer9* stream = nullptr;
        UINT streamOffset = 0, streamStride = 0;
        ShaderReads reads;
        bool cameraCut = false;

        DrawLog previousDraws, currentDraws;
        std::unordered_map<DrawKey, int, DrawKeyHash> drawsSeen;
        QuadLog previousQuads, currentQuads;
        Quad quad{};
        void* quadTarget = nullptr;
        std::unordered_map<IDirect3DVertexBuffer9*, Mesh> meshes;
        std::unordered_map<IDirect3DVertexBuffer9*, bool> ringBuffers;
        std::unordered_map<IDirect3DVertexDeclaration9*, bool> skinningDeclarations;
        std::unordered_map<IDirect3DVertexShader9*, ShaderReads> shaderReads;

        bool OnRenderThread() { return GetCurrentThreadId() == renderThread; }

        template <int Slot, typename... Args> HRESULT Original(IDirect3DDevice9* target, Args... args)
        {
            return reinterpret_cast<HRESULT(WINAPI*)(IDirect3DDevice9*, Args...)>(original[Slot])(target, args...);
        }

        void Replace(void** table, int slot, void* replacement, void*& kept)
        {
            if (kept) return;
            DWORD protection;
            VirtualProtect(&table[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &protection);
            kept = table[slot];
            table[slot] = replacement;
            VirtualProtect(&table[slot], sizeof(void*), protection, &protection);
        }

        LONGLONG Now()
        {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            return now.QuadPart;
        }

        void WaitUntil(LONGLONG due)
        {
            const LONGLONG sleepMargin = frequency / 500;
            for (LONGLONG left = due - Now(); left > 0; left = due - Now()) {
                if (left > sleepMargin) Sleep(1);
                else YieldProcessor();
            }
        }

        ShaderReads Reads(IDirect3DVertexShader9* vertexShader)
        {
            if (!vertexShader) return {};
            if (auto known = shaderReads.find(vertexShader); known != shaderReads.end()) return known->second;
            constexpr DWORD End = 0xFFFF, CommentToken = 0xFFFE;
            constexpr DWORD DefineFloat = 0x51, DefineInteger = 0x30, DefineBool = 0x2F;
            constexpr unsigned ConstantRegister = 2;
            UINT size = 0;
            vertexShader->GetFunction(nullptr, &size);
            std::vector<DWORD> tokens(size / sizeof(DWORD) + 1, End);
            vertexShader->GetFunction(tokens.data(), &size);
            ShaderReads found;
            for (size_t i = 1; i < tokens.size() && tokens[i] != End;) {
                DWORD opcode = tokens[i] & 0xFFFF;
                if (opcode == CommentToken) { i += 1 + ((tokens[i] >> 16) & 0x7FFF); continue; }
                unsigned length = (tokens[i] >> 24) & 0xF;
                if (opcode != DefineFloat && opcode != DefineInteger && opcode != DefineBool) {
                    for (unsigned k = 1; k <= length && i + k < tokens.size(); ++k) {
                        DWORD parameter = tokens[i + k];
                        unsigned type = ((parameter >> 28) & 7) | ((parameter >> 8) & 0x18), index = parameter & 0x7FF;
                        if (type != ConstantRegister) continue;
                        found.view |= index >= WorldView && index < World;
                        found.world |= index >= World && index < MatrixRows;
                    }
                }
                i += 1 + length;
            }
            return shaderReads[vertexShader] = found;
        }

        bool IsFlat(const Matrices& m) { return m[0][3] == 0 && m[1][3] == 0 && m[2][3] == 0 && m[3][3] == 1; }

        bool Camera(const Matrices& m, float eye[3], float forward[3])
        {
            const Vector* world = &m[World];
            const Vector* worldView = &m[WorldView];
            for (int row = 0; row < 3; ++row) if (world[row][3] != 0 || worldView[row][3] != 0) return false;
            if (world[3][3] != 1 || worldView[3][3] != 1) return false;
            float a = world[0][0], b = world[0][1], c = world[0][2];
            float d = world[1][0], e = world[1][1], f = world[1][2];
            float g = world[2][0], h = world[2][1], i = world[2][2];
            float determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
            if (std::fabs(determinant) < 1e-9f) return false;
            float inverse[3][3] = {
                {(e * i - f * h) / determinant, (c * h - b * i) / determinant, (b * f - c * e) / determinant},
                {(f * g - d * i) / determinant, (a * i - c * g) / determinant, (c * d - a * f) / determinant},
                {(d * h - e * g) / determinant, (b * g - a * h) / determinant, (a * e - b * d) / determinant}};
            float view[3][3]{};
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    for (int k = 0; k < 3; ++k) view[row][column] += inverse[row][k] * worldView[k][column];
            float shift[3];
            for (int column = 0; column < 3; ++column) {
                shift[column] = worldView[Translation][column];
                for (int k = 0; k < 3; ++k) shift[column] -= world[Translation][k] * view[k][column];
            }
            for (int row = 0; row < 3; ++row) {
                eye[row] = -(shift[0] * view[row][0] + shift[1] * view[row][1] + shift[2] * view[row][2]);
                forward[row] = view[row][2];
            }
            return true;
        }

        bool CameraCut(const Matrices& before, const Matrices& after)
        {
            float eyeBefore[3], forwardBefore[3], eyeAfter[3], forwardAfter[3];
            if (!reads.view || !reads.world || !Camera(before, eyeBefore, forwardBefore) || !Camera(after, eyeAfter, forwardAfter)) return cameraCut;
            float moved = std::hypot(eyeAfter[0] - eyeBefore[0], eyeAfter[1] - eyeBefore[1], eyeAfter[2] - eyeBefore[2]);
            float facing = forwardBefore[0] * forwardAfter[0] + forwardBefore[1] * forwardAfter[1] + forwardBefore[2] * forwardAfter[2];
            return cameraCut = moved > CameraCutDistance || facing < CameraCutTurn;
        }

        bool ObjectJumped(const Matrices& before, const Matrices& after)
        {
            const Vector& from = before[World + Translation];
            const Vector& to = after[World + Translation];
            return reads.world && from[3] == 1 && to[3] == 1 && std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]) > ObjectJump;
        }

        const Matrices* Match(const std::vector<Matrices>& candidates, int occurrence)
        {
            const Matrices* match = occurrence < int(candidates.size()) ? &candidates[occurrence] : nullptr;
            if (candidates.size() == 1 && match) return match;
            float closest = std::numeric_limits<float>::max();
            for (auto& candidate : candidates) {
                float distance = 0;
                for (int row = WorldViewProjection; row < WorldView; ++row)
                    for (int column = 0; column < 4; ++column) distance += std::fabs(candidate[row][column] - constants[row][column]);
                if (distance < closest) { closest = distance; match = &candidate; }
            }
            return match;
        }

        void NoteSkinning()
        {
            auto mesh = meshes.find(stream);
            if (mesh == meshes.end()) return;
            auto known = skinningDeclarations.find(declaration);
            if (known == skinningDeclarations.end()) {
                bool position = false, normal = false;
                if (declaration) {
                    D3DVERTEXELEMENT9 elements[MAXD3DDECLLENGTH + 1];
                    UINT count = MAXD3DDECLLENGTH + 1;
                    declaration->GetDeclaration(elements, &count);
                    for (UINT i = 0; i + 1 < count; ++i) {
                        if (elements[i].Stream != 0 || elements[i].Type != D3DDECLTYPE_FLOAT3) continue;
                        position |= elements[i].Usage == D3DDECLUSAGE_POSITION;
                        normal |= elements[i].Usage == D3DDECLUSAGE_NORMAL;
                    }
                }
                known = skinningDeclarations.emplace(declaration, position && normal).first;
            }
            mesh->second.skinned = known->second && streamStride == sizeof(float) * 6;
        }

        DrawKey KeyFor(UINT first, UINT start, UINT count)
        {
            if (ringBuffers.contains(stream)) return {std::uintptr_t(shader), std::uintptr_t(texture), streamStride, 0, 0, count};
            return {std::uintptr_t(shader), std::uintptr_t(stream), streamOffset, first, start, count};
        }

        template <typename Draw> HRESULT Blend(IDirect3DDevice9* target, DrawKey key, Draw draw)
        {
            if (!OnRenderThread()) return draw();
            NoteSkinning();
            if (!inBetween) { currentDraws[key].push_back(constants); return draw(); }
            int occurrence = drawsSeen[key]++;
            auto before = previousDraws.find(key);
            if (before == previousDraws.end()) return draw();
            auto* match = Match(before->second, occurrence);
            if (!match || IsFlat(*match) || IsFlat(constants) || CameraCut(*match, constants) || ObjectJumped(*match, constants)) return draw();
            Matrices blended;
            for (int row = 0; row < MatrixRows; ++row)
                for (int column = 0; column < 4; ++column) blended[row][column] = std::lerp((*match)[row][column], constants[row][column], weight);
            Original<SetConstantsSlot, UINT, const float*, UINT>(target, 0, blended[0].data(), MatrixRows);
            auto result = draw();
            Original<SetConstantsSlot, UINT, const float*, UINT>(target, 0, constants[0].data(), MatrixRows);
            return result;
        }

        HRESULT WINAPI SetConstants(IDirect3DDevice9* target, UINT first, const float* values, UINT count)
        {
            if (OnRenderThread())
                for (UINT i = 0; i < count && first + i < MatrixRows; ++i) std::memcpy(constants[first + i].data(), values + i * 4, sizeof(Vector));
            return Original<SetConstantsSlot>(target, first, values, count);
        }

        HRESULT WINAPI SetShader(IDirect3DDevice9* target, IDirect3DVertexShader9* vertexShader)
        {
            if (OnRenderThread()) { shader = vertexShader; reads = Reads(vertexShader); }
            return Original<SetShaderSlot>(target, vertexShader);
        }

        HRESULT WINAPI SetDeclaration(IDirect3DDevice9* target, IDirect3DVertexDeclaration9* vertexDeclaration)
        {
            if (OnRenderThread()) declaration = vertexDeclaration;
            return Original<SetDeclarationSlot>(target, vertexDeclaration);
        }

        HRESULT WINAPI SetTexture(IDirect3DDevice9* target, DWORD stage, IDirect3DBaseTexture9* stageTexture)
        {
            if (stage == 0 && OnRenderThread()) texture = stageTexture;
            return Original<SetTextureSlot>(target, stage, stageTexture);
        }

        HRESULT WINAPI SetStream(IDirect3DDevice9* target, UINT index, IDirect3DVertexBuffer9* buffer, UINT offset, UINT stride)
        {
            if (index == 0 && OnRenderThread()) { stream = buffer; streamOffset = offset; streamStride = stride; }
            return Original<SetStreamSlot>(target, index, buffer, offset, stride);
        }

        HRESULT WINAPI DrawPrimitive(IDirect3DDevice9* target, D3DPRIMITIVETYPE type, UINT start, UINT count)
        {
            return Blend(target, KeyFor(0, start, count), [&] { return Original<DrawPrimitiveSlot>(target, type, start, count); });
        }

        HRESULT WINAPI DrawIndexed(IDirect3DDevice9* target, D3DPRIMITIVETYPE type, INT first, UINT lowest, UINT vertices, UINT start, UINT count)
        {
            return Blend(target, KeyFor(UINT(first), start, count), [&] { return Original<DrawIndexedSlot>(target, type, first, lowest, vertices, start, count); });
        }

        QuadUv UvOf(const Quad& q) { return {q[0].u, q[0].v, q[1].u, q[1].v, q[2].u, q[2].v, q[3].u, q[3].v}; }

        void WriteQuad()
        {
            Quad written = quad;
            if (!inBetween) currentQuads[UvOf(quad)].push_back(quad);
            else if (auto before = previousQuads.find(UvOf(quad)); before != previousQuads.end()) {
                const Quad* match = nullptr;
                float closest = QuadJump;
                for (auto& candidate : before->second) {
                    float distance = 0;
                    for (int i = 0; i < 4; ++i)
                        distance = std::max({distance, std::fabs(candidate[i].x - quad[i].x), std::fabs(candidate[i].y - quad[i].y), std::fabs(candidate[i].z - quad[i].z)});
                    if (distance < closest) { closest = distance; match = &candidate; }
                }
                if (match)
                    for (int i = 0; i < 4; ++i) {
                        written[i].x = std::lerp((*match)[i].x, quad[i].x, weight);
                        written[i].y = std::lerp((*match)[i].y, quad[i].y, weight);
                        written[i].z = std::lerp((*match)[i].z, quad[i].z, weight);
                    }
            }
            std::memcpy(quadTarget, &written, sizeof(written));
            quadTarget = nullptr;
        }

        void WriteMesh(Mesh& mesh)
        {
            auto* out = static_cast<float*>(mesh.target);
            mesh.target = nullptr;
            bool blend = inBetween && !mesh.current.empty() && mesh.previous.size() == mesh.current.size();
            constexpr size_t VertexFloats = 6, SampleEvery = VertexFloats * 16;
            for (size_t i = 0; blend && i + 3 <= mesh.current.size(); i += SampleEvery) {
                float moved = std::fabs(mesh.current[i] - mesh.previous[i]) + std::fabs(mesh.current[i + 1] - mesh.previous[i + 1]) + std::fabs(mesh.current[i + 2] - mesh.previous[i + 2]);
                blend = moved < VertexJump;
            }
            if (blend) for (size_t i = 0; i < mesh.current.size(); ++i) out[i] = std::lerp(mesh.previous[i], mesh.current[i], weight);
            else std::memcpy(out, mesh.current.data(), mesh.current.size() * sizeof(float));
            if (!inBetween) mesh.previous.swap(mesh.current);
        }

        HRESULT WINAPI Lock(IDirect3DVertexBuffer9* buffer, UINT offset, UINT size, void** data, DWORD flags)
        {
            auto result = reinterpret_cast<HRESULT(WINAPI*)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD)>(originalLock)(buffer, offset, size, data, flags);
            if (FAILED(result) || !OnRenderThread()) return result;
            if (flags & D3DLOCK_NOOVERWRITE) ringBuffers[buffer] = true;
            if (size == sizeof(Quad) && ringBuffers.contains(buffer)) {
                quadTarget = *data;
                *data = &quad;
                return result;
            }
            if (!(flags & D3DLOCK_DISCARD) || offset != 0) return result;
            if (size == 0) {
                D3DVERTEXBUFFER_DESC description;
                buffer->GetDesc(&description);
                size = description.Size;
            }
            auto& mesh = meshes[buffer];
            mesh.lastList = listNumber;
            if (!mesh.skinned) return result;
            mesh.target = *data;
            mesh.current.resize(size / sizeof(float));
            *data = mesh.current.data();
            return result;
        }

        HRESULT WINAPI Unlock(IDirect3DVertexBuffer9* buffer)
        {
            if (OnRenderThread()) {
                if (quadTarget) WriteQuad();
                else if (auto mesh = meshes.find(buffer); mesh != meshes.end() && mesh->second.target) WriteMesh(mesh->second);
            }
            return reinterpret_cast<HRESULT(WINAPI*)(IDirect3DVertexBuffer9*)>(originalUnlock)(buffer);
        }

        HRESULT WINAPI Present(IDirect3DDevice9* target, const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty)
        {
            if (OnRenderThread()) {
                WaitUntil(presentDue);
                if (!inBetween) {
                    previousDraws.swap(currentDraws);
                    previousQuads.swap(currentQuads);
                    currentDraws.clear();
                    currentQuads.clear();
                    if (!showFinal) return D3D_OK;
                }
            }
            return Original<PresentSlot>(target, source, destination, window, dirty);
        }

        void HookDevice()
        {
            auto** table = *reinterpret_cast<void***>(*device);
            Replace(table, PresentSlot, &Present, original[PresentSlot]);
            Replace(table, SetTextureSlot, &SetTexture, original[SetTextureSlot]);
            Replace(table, DrawPrimitiveSlot, &DrawPrimitive, original[DrawPrimitiveSlot]);
            Replace(table, DrawIndexedSlot, &DrawIndexed, original[DrawIndexedSlot]);
            Replace(table, SetDeclarationSlot, &SetDeclaration, original[SetDeclarationSlot]);
            Replace(table, SetShaderSlot, &SetShader, original[SetShaderSlot]);
            Replace(table, SetConstantsSlot, &SetConstants, original[SetConstantsSlot]);
            Replace(table, SetStreamSlot, &SetStream, original[SetStreamSlot]);
            if (originalLock) return;
            IDirect3DVertexBuffer9* probe = nullptr;
            if (FAILED((*device)->CreateVertexBuffer(sizeof(Quad), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &probe, nullptr))) return;
            auto** bufferTable = *reinterpret_cast<void***>(probe);
            Replace(bufferTable, LockSlot, &Lock, originalLock);
            Replace(bufferTable, UnlockSlot, &Unlock, originalUnlock);
            probe->Release();
        }

        void Forget()
        {
            if (listNumber % CacheLifetime) return;
            shaderReads.clear();
            skinningDeclarations.clear();
            std::erase_if(meshes, [](auto& entry) { return listNumber - entry.second.lastList > CacheLifetime; });
            if (ringBuffers.size() > 256) ringBuffers.clear();
        }

        void Replay(Chunk* chunk)
        {
            constexpr int ChunkHeader = 16, NestedCommandSize = 16, NestedListOffset = 0x34;
            using Command = int(__cdecl*)(void*);
            for (; chunk; chunk = chunk->next) {
                for (auto* at = reinterpret_cast<std::uint8_t*>(chunk) + ChunkHeader; at < chunk->end;) {
                    auto* words = reinterpret_cast<std::uintptr_t*>(at);
                    if (words[0] == nestedRunner && words[2] == nestedList) {
                        Replay(*reinterpret_cast<Chunk**>(words[1] + words[3] + NestedListOffset));
                        at += NestedCommandSize;
                    }
                    else at += reinterpret_cast<Command>(words[0])(at);
                }
            }
        }

        void ListReady(safetyhook::Context&)
        {
            renderThread = GetCurrentThreadId();
            ++listNumber;
            ToggleSpeedOnF9();
            HookDevice();
            Forget();
            int ticks = std::max(1, *presentTicks);
            LONGLONG period = frequency * ticks / (TicksPerSecond * Speed());
            double shown = double(settings.fps) * ticks / (TicksPerSecond * Speed());
            constexpr ULONGLONG MovieHoldMs = 200;
            bool moviePlaying = GetTickCount64() - lastMovieQuad < MovieHoldMs;
            int frames = moviePlaying ? 1 : std::clamp(int(std::lround(shown)), 1, MostFramesPerList);
            owedFrames = shown < 1 ? owedFrames + shown : 1;
            showFinal = owedFrames >= 0.999;
            if (showFinal) owedFrames -= 1;
            LONGLONG now = Now();
            listDue += period;
            if (listDue < now || listDue > now + period * 2) listDue = now;
            auto* list = *frameList;
            for (int frame = 1; frame < frames; ++frame) {
                LONGLONG due = listDue - period + period * frame / frames;
                if (Now() > due + period / frames / 2) continue;
                presentDue = due;
                weight = float(frame) / frames;
                inBetween = true;
                drawsSeen.clear();
                Replay(list);
            }
            inBetween = false;
            presentDue = listDue;
        }

        void SkipPresentWait() {}

        void LogicPace(safetyhook::Context& ctx)
        {
            constexpr int DivisorOnStack = 8;
            Code::Stack<int>(ctx, DivisorOnStack) = TicksPerSecond * Speed();
        }

        void ImmediatePresent(safetyhook::Context&) { *presentInterval = D3DPRESENT_INTERVAL_IMMEDIATE; }

        SafetyHookInline presentWait;

        bool Install()
        {
            auto run = Code::FindOne("Frame list", "BF ?? ?? ?? ?? E8 ?? ?? ?? ?? BF ?? ?? ?? ?? E8 ?? ?? ?? ?? EB D4 6A 01");
            auto runner = Code::FindOne("Nested list command", "55 8B EC 8B 45 08 8B 48 0C 03 48 04 8B 40 08 FF D0 B8 10 00 00 00 5D C3");
            auto nested = Code::FindOne("Nested list", "57 8D 79 34 E8 ?? ?? ?? ?? 5F C3");
            auto wait = Code::FindOne("Present wait", "55 8B EC 83 E4 F8 83 EC 14 80 3D ?? ?? ?? ?? 00 53 56 57 0F 84 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 02");
            auto interval = Code::FindOne("Present interval", "B8 01 00 00 00 0F 95 C1 A3 ?? ?? ?? ?? A3 ?? ?? ?? ?? A3 ?? ?? ?? ?? A1");
            auto logicWait = Code::FindOne("Logic wait", "6A 00 52 E8 ?? ?? ?? ?? 6A 00 6A 3C 52 50 E8");
            auto logicReady = Code::FindOne("Logic ready", "56 50 E8 ?? ?? ?? ?? 56 6A 3C 52 50 E8");
            if (!run || !runner || !nested || !wait || !interval || !logicWait || !logicReady) return false;
            constexpr int DeviceOffset = 0xBD;
            if (interval[DeviceOffset] != 0x68 || Code::Operand<UINT>(interval + 14) != &Screen::present->PresentationInterval) {
                spdlog::error("Present interval: unexpected code");
                return false;
            }
            device = Code::Operand<IDirect3DDevice9*>(interval + DeviceOffset + 1);
            presentInterval = &Screen::present->PresentationInterval;
            frameList = Code::Operand<Chunk*>(run + 11);
            presentTicks = Code::Operand<int>(wait + 27);
            nestedRunner = reinterpret_cast<std::uintptr_t>(runner);
            nestedList = reinterpret_cast<std::uintptr_t>(nested);
            LARGE_INTEGER rate;
            QueryPerformanceFrequency(&rate);
            frequency = rate.QuadPart;
            presentWait = safetyhook::create_inline(wait, &SkipPresentWait);
            return presentWait && Code::Hook(interval + 23, &ImmediatePresent) && Code::Hook(run + 10, &ListReady)
                && Code::Hook(logicWait + 14, &LogicPace) && Code::Hook(logicReady + 12, &LogicPace);
        }
    }

    namespace TitleScene
    {
        constexpr float PaintedAspect = 2.0f;

        IDirect3DDevice9** device = nullptr;

        bool shown = false;

        void Track()
        {
            constexpr int SettledFrames = 3;
            static int sceneFrames = 0;
            if (GameMode::Current() == GameMode::Title) shown = true;
            sceneFrames = Camera::sceneCameraUsed && !GameMode::InTitleMenus() ? sceneFrames + 1 : 0;
            Camera::sceneCameraUsed = false;
            if (sceneFrames >= SettledFrames) shown = false;
        }

        void HideSides()
        {
            int side = (settings.width - int(settings.height * PaintedAspect)) / 2;
            IDirect3DSurface9* backBuffer = nullptr;
            if (!shown || side <= 0 || FAILED((*device)->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer))) return;
            RECT left{0, 0, side, settings.height}, right{settings.width - side, 0, settings.width, settings.height};
            (*device)->ColorFill(backBuffer, &left, D3DCOLOR_XRGB(0, 0, 0));
            (*device)->ColorFill(backBuffer, &right, D3DCOLOR_XRGB(0, 0, 0));
            backBuffer->Release();
        }

        void Present(safetyhook::Context&)
        {
            ReloadChangedSettings();
            if (!FrameRate::inBetween) Track();
            HideSides();
        }

        bool Install()
        {
            auto present = Code::FindOne("Present", "00 00 00 00 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8D 45 F8 50 FF 15 ?? ?? ?? ?? 8B 4D F8 A1 ?? ?? ?? ?? 8B 55 FC 6A 00 6A 00 6A 00");
            if (!present) return false;
            device = Code::Operand<IDirect3DDevice9*>(present + 28);
            return Code::Hook(present + 14, &Present);
        }
    }

    namespace Intro
    {
        enum LogoStep { FirstLogo = 3, Done = 15 };

        int* logoStep = nullptr;
        int* movieEnded = nullptr;
        bool openingPending = true;

        void SkipLogos(safetyhook::Context&) { if (*logoStep >= FirstLogo && *logoStep < Done) *logoStep = Done; }

        void SkipOpening(safetyhook::Context& ctx)
        {
            constexpr std::uint32_t Playing = 5;
            if (!openingPending || ctx.eax != Playing) return;
            openingPending = false;
            *movieEnded = 1;
        }

        bool Install()
        {
            auto logos = Code::FindOne("Boot logos", "A1 ?? ?? ?? ?? 83 EC 08 53 56 BE 01 00 00 00 01 35 ?? ?? ?? ?? 48 83 F8 0E");
            auto movie = Code::FindOne("Movie", "38 1D ?? ?? ?? ?? 74 16 A1 ?? ?? ?? ?? A9 00 00 00 08 75 04 A8 10 74 06 89 35 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 51 E8 ?? ?? ?? ?? 48 83 C4 04 83 F8 04");
            if (!logos || !movie) return false;
            constexpr int PlayerStatusOffset = 42;
            logoStep = Code::Operand<int>(logos + 1);
            movieEnded = Code::Operand<int>(movie + 26);
            return Code::Hook(logos, &SkipLogos) && Code::Hook(movie + PlayerStatusOffset, &SkipOpening);
        }
    }

    void Install()
    {
        auto report = [](const char* feature, bool installed) {
            if (installed) spdlog::info("{} ready", feature);
            else spdlog::error("{} not available in this game version", feature);
        };
        if (settings.skipIntro) report("Intro skip", Intro::Install());
        if (!GameMode::Install() || !Screen::Install() || !Camera::Install() || !Canvas::Install()) {
            spdlog::error("Unsupported game version, the aspect ratio fix is off");
            Code::hooks.clear();
            return;
        }
        report("Window", Window::Install());
        report("Battle HUD", BattleHud::Install());
        report("Picture settings", PostEffects::Install());
        report("Title scene", TitleScene::Install());
        report("Frame rate", FrameRate::Install());
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (_wcsicmp(std::filesystem::path(path).filename().c_str(), L"TOS.exe") != 0) return TRUE;
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    OpenLog();
    spdlog::info("{} v{}.{}.{}", FIX_NAME, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
    settings = ReadSettings();
    Install();
    return TRUE;
}
