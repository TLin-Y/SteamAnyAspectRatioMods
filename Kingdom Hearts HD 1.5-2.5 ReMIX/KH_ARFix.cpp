#include "stdafx.h"
#include "helper.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float designAspect = 16.0f / 9.0f;
    constexpr float aspectTolerance = 0.005f;

    constexpr std::array<const wchar_t*, 5> supportedGames{
        L"KINGDOM HEARTS FINAL MIX.exe",
        L"KINGDOM HEARTS Re_Chain of Memories.exe",
        L"KINGDOM HEARTS II FINAL MIX.exe",
        L"KINGDOM HEARTS Birth by Sleep FINAL MIX.exe",
        L"KINGDOM HEARTS Dream Drop Distance.exe",
    };

    enum class HudLayout { Centered = 0, Edges = 1, CenteredOnUltrawide = 2 };

    struct Size
    {
        float width;
        float height;
    };

    struct Settings
    {
        int width = 1280;
        int height = 800;
        bool removeBars = true;
        bool adjustHud = true;
        bool skipIntro = true;
        bool steadyFrames = false;
        bool smoothCutscenes = true;
        bool replaceKeybladeMasters = true;
        float fieldOfView = 1.0f;
        float narrowScreenZoom = 0.5f;
        HudLayout layout = HudLayout::CenteredOnUltrawide;
    };

    Settings settings;
    std::shared_ptr<spdlog::logger> logFile;
    std::filesystem::path modFolder;
}

namespace Startup
{
    void ReadSettings();
}

namespace Host
{
    std::filesystem::path PathOf(HMODULE module)
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        return path;
    }

    bool IsRunning(const wchar_t* game)
    {
        static const std::wstring running = PathOf(nullptr).filename().wstring();
        return _wcsicmp(running.c_str(), game) == 0;
    }

    bool IsSupportedGame()
    {
        return std::ranges::any_of(supportedGames, IsRunning);
    }

    std::vector<std::uint8_t*> FindInCode(const char* text)
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        const auto pattern = Memory::PatternToBytes(text);
        const auto matches = [](std::uint8_t actual, int expected) { return expected < 0 || actual == expected; };
        std::vector<std::uint8_t*> found;
        auto section = IMAGE_FIRST_SECTION(headers);
        for (int index = 0; index < headers->FileHeader.NumberOfSections; ++index, ++section)
        {
            if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE))
                continue;
            const auto end = base + section->VirtualAddress + section->Misc.VirtualSize;
            auto at = base + section->VirtualAddress;
            while ((at = std::search(at, end, pattern.begin(), pattern.end(), matches)) != end)
                found.push_back(at++);
        }
        return found;
    }

    std::uint8_t* FindOnly(const char* feature, const char* pattern)
    {
        const auto found = FindInCode(pattern);
        if (found.size() != 1)
        {
            logFile->error("{}: {} matches, feature disabled", feature, found.size());
            return nullptr;
        }
        logFile->info("{}: game+0x{:X}", feature, found.front() - reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr)));
        return found.front();
    }
}

namespace Window
{
    constexpr wchar_t formClass[] = L"WindowsForms10.Window";
    constexpr wchar_t titlePrefix[] = L"KINGDOM HEARTS";
    constexpr LONG_PTR frameStyle = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_MAXIMIZE;
    constexpr LONG_PTR frameExtendedStyle = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_STATICEDGE;
    constexpr char renderSizePattern[] = "40 53 48 83 EC 30 48 8B 02 48 8B D9 8B D0 48 89 44 24 40";
    constexpr std::size_t sizeLoadedOffset = 9;
    constexpr char setDisplayModePattern[] =
        "48 8B C4 55 57 41 54 41 56 41 57 48 8D 6C 24 A0 48 81 EC 60 01 00 00 48 C7 44 24 30 FE FF FF FF "
        "48 89 58 10 48 89 70 18 48 8B 05 ?? ?? ?? ?? 48 33 C4 48 89 45 50 45 8B F0";
    constexpr std::uint32_t windowed = 0;
    constexpr std::uint32_t exclusiveFullScreen = 1;
    constexpr DWORD searchIntervalMilliseconds = 10;
    constexpr DWORD reloadIntervalMilliseconds = 1000;
    constexpr UINT keepOrderAndFocus = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;

    std::atomic<int> wantedWidth{ 0 };
    std::atomic<int> wantedHeight{ 0 };
    std::atomic<HWND> gameWindow{ nullptr };
    std::atomic<Size> currentSize{};
    WNDPROC gameProcedure = nullptr;
    SafetyHookMid renderSizeHook;
    SafetyHookMid displayModeHook;

    RECT Placement(HWND window)
    {
        MONITORINFO monitor{ .cbSize = sizeof(monitor) };
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &monitor);
        const RECT& screen = monitor.rcMonitor;
        const int screenWidth = screen.right - screen.left;
        const int screenHeight = screen.bottom - screen.top;
        int width = wantedWidth > 0 && wantedHeight > 0 ? wantedWidth.load() : screenWidth;
        int height = wantedWidth > 0 && wantedHeight > 0 ? wantedHeight.load() : screenHeight;
        const double shrink = std::min({ 1.0, static_cast<double>(screenWidth) / width, static_cast<double>(screenHeight) / height });
        width = static_cast<int>(std::lround(width * shrink));
        height = static_cast<int>(std::lround(height * shrink));
        const int left = screen.left + (screenWidth - width) / 2;
        const int top = screen.top + (screenHeight - height) / 2;
        return { left, top, left + width, top + height };
    }

    void RememberSize(const RECT& placement)
    {
        currentSize = Size{ static_cast<float>(placement.right - placement.left), static_cast<float>(placement.bottom - placement.top) };
    }

    LRESULT CALLBACK KeepPlacement(HWND window, UINT message, WPARAM wide, LPARAM data)
    {
        if (message == WM_WINDOWPOSCHANGING && !IsIconic(window))
        {
            auto* position = reinterpret_cast<WINDOWPOS*>(data);
            const RECT placement = Placement(window);
            RememberSize(placement);
            const LRESULT result = CallWindowProcW(gameProcedure, window, message, wide, data);
            position->x = placement.left;
            position->y = placement.top;
            position->cx = placement.right - placement.left;
            position->cy = placement.bottom - placement.top;
            position->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
            return result;
        }
        if (message == WM_STYLECHANGING)
        {
            auto* style = reinterpret_cast<STYLESTRUCT*>(data);
            style->styleNew &= ~static_cast<DWORD>(static_cast<int>(wide) == GWL_STYLE ? frameStyle : frameExtendedStyle);
        }
        if (message == WM_NCCALCSIZE && wide)
            return 0;
        return CallWindowProcW(gameProcedure, window, message, wide, data);
    }

    HWND FindGameWindow()
    {
        HWND found = nullptr;
        EnumWindows([](HWND window, LPARAM result) -> BOOL {
            DWORD process = 0;
            wchar_t name[128]{};
            wchar_t title[128]{};
            GetWindowThreadProcessId(window, &process);
            if (process != GetCurrentProcessId() || !IsWindowVisible(window))
                return TRUE;
            GetClassNameW(window, name, static_cast<int>(std::size(name)));
            GetWindowTextW(window, title, static_cast<int>(std::size(title)));
            if (!std::wstring_view(name).starts_with(formClass) || !std::wstring_view(title).starts_with(titlePrefix))
                return TRUE;
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&found));
        return found;
    }

    void Refresh(HWND window)
    {
        SetWindowPos(window, nullptr, 0, 0, 0, 0, keepOrderAndFocus | SWP_FRAMECHANGED);
        RECT client{};
        GetClientRect(window, &client);
        logFile->info("Window {}x{}, INI {}x{}", client.right, client.bottom, wantedWidth.load(), wantedHeight.load());
    }

    void Follow(int width, int height)
    {
        wantedWidth = width;
        wantedHeight = height;
        RememberSize(Placement(gameWindow));
    }

    DWORD WINAPI Watch(void*)
    {
        HWND window = nullptr;
        while (!(window = FindGameWindow()))
            Sleep(searchIntervalMilliseconds);
        gameWindow = window;
        gameProcedure = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
        SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(KeepPlacement));
        SetWindowLongPtrW(window, GWL_STYLE, GetWindowLongPtrW(window, GWL_STYLE) & ~frameStyle);
        SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~frameExtendedStyle);
        Refresh(window);
        const auto file = modFolder / FIX_NAME ".ini";
        std::error_code error;
        auto lastWrite = std::filesystem::last_write_time(file, error);
        while (IsWindow(window))
        {
            Sleep(reloadIntervalMilliseconds);
            RememberSize(Placement(window));
            const auto write = std::filesystem::last_write_time(file, error);
            if (error || write == lastWrite)
                continue;
            lastWrite = write;
            Startup::ReadSettings();
            Follow(settings.width, settings.height);
            Refresh(window);
        }
        return 0;
    }

    Size CurrentSize()
    {
        return currentSize;
    }

    void UseWindowSize(SafetyHookContext& context)
    {
        const RECT placement = Placement(gameWindow);
        const POINT size{ placement.right - placement.left, placement.bottom - placement.top };
        std::memcpy(&context.rax, &size, sizeof(size));
        std::memcpy(reinterpret_cast<void*>(context.rdx), &size, sizeof(size));
    }

    void StayWindowed(SafetyHookContext& context)
    {
        if (static_cast<std::uint32_t>(context.r8) == exclusiveFullScreen)
            context.r8 = windowed;
    }

    void Install()
    {
        Follow(settings.width, settings.height);
        if (const auto site = Host::FindOnly("Display mode", setDisplayModePattern))
            displayModeHook = safetyhook::create_mid(site, StayWindowed);
        if (const auto site = Host::FindOnly("Render size", renderSizePattern))
        {
            renderSizeHook = safetyhook::create_mid(site + sizeLoadedOffset, UseWindowSize);
            logFile->info("Render size hook: {}", static_cast<bool>(renderSizeHook));
        }
        if (const HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
}

namespace BlackBars
{
    constexpr char fittedSizePattern[] =
        "F3 0F 59 41 20 48 8B C3 F3 0F 59 49 24 F3 0F 11 03 F3 0F 11 4B 04";

    SafetyHookMid hook;

    void UseWholeWindow(SafetyHookContext& context)
    {
        const auto window = *reinterpret_cast<const Size*>(context.rbx);
        context.xmm0.f32[0] = window.width;
        context.xmm1.f32[0] = window.height;
    }

    void Install()
    {
        if (const auto site = Host::FindOnly("Black bars", fittedSizePattern))
        {
            hook = safetyhook::create_mid(site, UseWholeWindow);
            logFile->info("Black bars hook: {}", static_cast<bool>(hook));
        }
    }
}

namespace Canvas
{
    struct View
    {
        float zoom = 1.0f;
        std::int32_t mode = 0;
        float shiftRight = 0.0f;
        float shiftDown = 0.0f;
    };

    constexpr char setViewPattern[] =
        "48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 E8 ?? ?? ?? ?? 4C 8B C3 48 8B D7 48 8D 48 08 E8";

    using SetViewFunction = View* (*)(View* previous, const View* next);
    SetViewFunction setView = nullptr;

    bool Locate()
    {
        if (!setView)
            setView = reinterpret_cast<SetViewFunction>(Host::FindOnly("Canvas view", setViewPattern));
        return setView != nullptr;
    }

    View Show(const View& next)
    {
        View previous;
        setView(&previous, &next);
        return previous;
    }

    float GapBelow()
    {
        const Size window = Window::CurrentSize();
        return std::max(0.0f, (window.height * designAspect / window.width - 1.0f) / 2.0f);
    }

    float GapBeside()
    {
        const Size window = Window::CurrentSize();
        return std::max(0.0f, (window.width / (window.height * designAspect) - 1.0f) / 2.0f);
    }
}

namespace View
{
    constexpr char projectionPattern[] =
        "40 53 48 83 EC 60 0F 29 74 24 50 48 8B D9 0F 29 7C 24 40 0F 28 F2 44 0F 29 44 24 30 0F 28 F9";
    constexpr float smallestMultiplier = 0.5f;
    constexpr float largestMultiplier = 2.0f;
    constexpr float widestHalfAngle = 1.4f;

    SafetyHookMid hook;

    bool CameraIsFar()
    {
        static const bool isFar = Host::IsRunning(L"KINGDOM HEARTS II FINAL MIX.exe");
        return isFar && settings.removeBars;
    }

    float ScaleFor(float designZoom)
    {
        if (!(designZoom > 0.0f))
            return 1.0f;
        const float closeness = CameraIsFar() ? std::pow(1.0f + 2.0f * Canvas::GapBelow(), settings.narrowScreenZoom) : 1.0f;
        if (settings.fieldOfView == 1.0f)
            return closeness;
        const float halfAngle = std::atan(1.0f / designZoom);
        const float wanted = std::min(halfAngle * settings.fieldOfView, std::max(halfAngle, widestHalfAngle));
        return closeness * std::tan(halfAngle) / std::tan(wanted);
    }

    void Widen(SafetyHookContext& context)
    {
        const float verticalZoom = std::abs(context.xmm1.f32[0] * context.xmm3.f32[0]);
        context.xmm1.f32[0] *= ScaleFor(verticalZoom * (1.0f + 2.0f * Canvas::GapBelow()));
    }

    void Install()
    {
        if (const auto site = Host::FindOnly("FOV", projectionPattern))
        {
            hook = safetyhook::create_mid(site, Widen);
            logFile->info("FOV hook: {}, multiplier {}", static_cast<bool>(hook), settings.fieldOfView);
        }
    }
}

namespace Culling
{
    struct Matrix
    {
        std::array<float, 16> cells;

        float LengthOf(std::size_t column) const
        {
            return std::hypot(cells[column], cells[column + 4], cells[column + 8]);
        }

        void Scale(std::size_t column, float factor)
        {
            for (std::size_t row = 0; row < 4; ++row)
                cells[column + row * 4] *= factor;
        }
    };

    constexpr std::size_t horizontal = 0;
    constexpr std::size_t vertical = 1;
    constexpr std::size_t depth = 3;
    constexpr char finalMixPattern[] = "48 89 5C 24 20 55 48 83 EC 50 8B 05 ?? ?? ?? ?? 48 8B DA 48 8B E9 83 F8 05";
    constexpr char cornersPattern[] =
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 54 41 56 41 57 48 83 EC 50 33 ED 0F 29 74 24 40 F3 0F 10 35 ?? ?? ?? ?? 4C 8B F2";
    constexpr char boxPattern[] =
        "48 8B C4 48 89 58 18 48 89 70 20 55 57 41 54 41 56 41 57 48 8D 68 A1 48 81 EC E0 00 00 00 0F 29 70 C8";

    constexpr char roomPattern[] = "41 C7 45 1C 00 00 80 3F E8 ?? ?? ?? ?? 48 8B CF E8";
    constexpr std::size_t roomMatrixReadyOffset = 13;
    constexpr std::size_t roomMatrixOffset = 0x20;

    std::array<SafetyHookInline, 2> testHooks;
    SafetyHookMid roomHook;

    void CoverWindow(Matrix& matrix)
    {
        const float distance = matrix.LengthOf(depth);
        if (!(distance > 0.0f))
            return;
        const float zoom = View::ScaleFor(matrix.LengthOf(vertical) / distance);
        matrix.Scale(horizontal, zoom / (1.0f + 2.0f * Canvas::GapBeside()));
        matrix.Scale(vertical, zoom / (1.0f + 2.0f * Canvas::GapBelow()));
    }

    template <std::size_t index>
    int IsVisible(const Matrix* matrix, const void* bounds)
    {
        alignas(16) Matrix wide = *matrix;
        CoverWindow(wide);
        return testHooks[index].call<int>(&wide, bounds);
    }

    template <std::size_t index>
    void Hook(const char* feature, const char* pattern)
    {
        if (const auto site = Host::FindOnly(feature, pattern))
            testHooks[index] = safetyhook::create_inline(site, IsVisible<index>);
    }

    void CoverWindowInRoom(SafetyHookContext& context)
    {
        CoverWindow(*reinterpret_cast<Matrix*>(context.r13 + roomMatrixOffset));
    }

    void Install()
    {
        if (Host::IsRunning(L"KINGDOM HEARTS FINAL MIX.exe"))
        {
            Hook<0>("Culling", finalMixPattern);
            if (const auto site = Host::FindOnly("Room culling", roomPattern))
            {
                roomHook = safetyhook::create_mid(site + roomMatrixReadyOffset, CoverWindowInRoom);
                logFile->info("Room culling hook: {}", static_cast<bool>(roomHook));
            }
        }
        else if (Host::IsRunning(L"KINGDOM HEARTS II FINAL MIX.exe"))
        {
            Hook<0>("Culling corners", cornersPattern);
            Hook<1>("Culling box", boxPattern);
        }
    }
}

namespace FullScreenArt
{
    struct Point
    {
        float x;
        float y;
    };

    struct Frame
    {
        const wchar_t* game;
        Size canvas;
        Point center;
        Size size;
        bool parksArtOutside;
        float narrowestAspect = designAspect;
    };

    constexpr std::array<Frame, 6> frames{ {
        { L"KINGDOM HEARTS FINAL MIX.exe", { 512.0f, 384.0f }, { 2048.0f, 2048.0f }, { 512.0f * designAspect / 1.4f, 384.0f }, false, 1.4f },
        { L"KINGDOM HEARTS Re_Chain of Memories.exe", { 512.0f, 384.0f }, { 2048.0f, 2048.0f }, { 2048.0f / 3.0f, 384.0f }, false },
        { L"KINGDOM HEARTS II FINAL MIX.exe", { 512.0f, 416.0f }, { 2048.0f, 2048.0f }, { 2048.0f / 3.0f, 416.0f }, false },
        { L"KINGDOM HEARTS Birth by Sleep FINAL MIX.exe", { 480.0f, 272.0f }, { 240.0f, 136.0f }, { 480.0f, 270.0f }, false },
        { L"KINGDOM HEARTS Dream Drop Distance.exe", { 960.0f, 540.0f }, { 0.0f, 0.0f }, { 960.0f, 540.0f }, true },
        { L"KINGDOM HEARTS Dream Drop Distance.exe", { 400.0f, 240.0f }, { 0.0f, 0.0f }, { 240.0f * designAspect, 240.0f }, true },
    } };

    constexpr char placeCanvasPattern[] = "48 83 EC 28 0F 10 41 48 4C 8B C9 4C 8B D2";
    constexpr std::size_t canvasSizeOffset = 0x30;
    constexpr char snapQuadPattern[] =
        "48 8B C4 48 89 58 20 55 56 57 41 56 41 57 48 81 EC C0 00 00 00 0F 29 70 C8 4D 8B F1";
    constexpr char plainQuadPattern[] = "83 7C 24 38 00 4D 8B D0 41 8B 00 44 8B DA 48 8B 54 24 30 89 41 10";
    constexpr char flatQuadPattern[] = "83 7C 24 28 00 41 8B 00 89 01 F3 41 0F 10 00 75 2A F3 0F 11 41 28 41 8B";
    constexpr char flatSnapQuadPattern[] =
        "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 48 81 EC 80 00 00 00 0F 29 70 E8 49 8B F1 0F 29";
#define PRIMITIVE_ENTRY \
    "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 41 8B D8 8B FA 8B F1 E8 ?? ?? ?? ?? 48 8B C8 44 8B CB 44 8B C7 8B D6 " \
    "48 8B 5C 24 30 48 8B 74 24 38 48 83 C4 20 5F E9 ?? ?? ?? ?? CC CC CC CC CC CC "
    constexpr char beginPrimitivePattern[] = PRIMITIVE_ENTRY "40 53 48 83";
    constexpr std::array<const char*, 2> endPrimitivePatterns{
        PRIMITIVE_ENTRY "48 89 5C 24 10 48 89 6C 24 18 48 89 7C 24 20 41 56",
        PRIMITIVE_ENTRY "48 89 74 24 10 57 48 83 EC 20 48 8B F1 48 8B 89",
    };
#undef PRIMITIVE_ENTRY
    constexpr std::size_t plainColorVertexSize = 0x14;
    constexpr char flatStripPattern[] = "FF C6 66 89 43 08 49 FF C7 48 83 C3 14 49 8B C4 4C 3B 7D B7 0F 8C";
    constexpr std::size_t stripFinishedOffset = 26;
    constexpr std::size_t stripStride = 0x14;
    constexpr std::size_t stripCursorLead = 8;
    constexpr std::ptrdiff_t stripCountOffset = -0x49;
    constexpr std::int64_t rectangleCorners = 4;
    constexpr std::size_t secondCornerOffset = 0x30;
    constexpr float touch = 2.0f;
    constexpr float shapeTolerance = 0.5f;
    constexpr float classicAspect = 4.0f / 3.0f;

    struct Box
    {
        Point low{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
        Point high{ std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest() };

        bool IsEmpty() const { return low.x > high.x; }

        void Include(Point point)
        {
            low = { std::min(low.x, point.x), std::min(low.y, point.y) };
            high = { std::max(high.x, point.x), std::max(high.y, point.y) };
        }
    };

    const std::uint8_t* display = nullptr;
    const Frame* frame = nullptr;
    Box drawnBox;
    Box firstDrawnBox;
    bool drawsWorldMarker = false;
    bool drawsWipe = false;
    Point drawingOffset{};
    SafetyHookMid placeCanvasHook;
    SafetyHookMid snapQuadHook;
    SafetyHookMid plainQuadHook;
    SafetyHookMid flatQuadHook;
    SafetyHookMid flatSnapQuadHook;
    std::array<SafetyHookMid, 2> flatStripHooks;
    SafetyHookInline beginHook;
    SafetyHookInline endHook;
    std::uint8_t* vertices = nullptr;
    std::size_t vertexSize = 0;
    bool spritesReachEdges = false;

    float NarrowestAspect()
    {
        return settings.layout == HudLayout::Centered ? designAspect : frame->narrowestAspect;
    }

    void FollowCanvas(SafetyHookContext& context)
    {
        display = reinterpret_cast<const std::uint8_t*>(context.rcx);
    }

    bool FindFrame()
    {
        if (!display)
            return false;
        const Size canvas = *reinterpret_cast<const Size*>(display + canvasSizeOffset);
        const auto known = std::ranges::find_if(frames, [canvas](const Frame& entry) {
            return entry.canvas.width == canvas.width && entry.canvas.height == canvas.height && Host::IsRunning(entry.game);
        });
        frame = known == frames.end() ? nullptr : std::to_address(known);
        return frame != nullptr;
    }

    void PullToWindow(float& low, float& high, float center, float length, float gap)
    {
        const float start = center - length / 2.0f;
        const float end = center + length / 2.0f;
        const float reach = gap * length;
        if (low <= start + touch)
            low = std::min(low, start - reach);
        if (high >= end - touch)
            high = std::max(high, end + reach);
    }

    float VisibleWidth()
    {
        const Size window = Window::CurrentSize();
        const float aspect = std::clamp(window.width / window.height, NarrowestAspect(), designAspect);
        return frame->size.width * aspect / designAspect;
    }

    float GapBelow()
    {
        const Size window = Window::CurrentSize();
        return std::max(0.0f, (window.height * NarrowestAspect() / window.width - 1.0f) / 2.0f);
    }

    bool SpansWidth(float left, float right)
    {
        const float reach = VisibleWidth() / 2.0f - touch;
        return left <= frame->center.x - reach && right >= frame->center.x + reach;
    }

    bool HasOffset()
    {
        return drawingOffset.x != 0.0f || drawingOffset.y != 0.0f;
    }

    bool IsParkedArt(float left, float right)
    {
        const bool showsParkedArt = frame->parksArtOutside && !drawsWorldMarker && Canvas::GapBeside() > 0.0f
            && settings.layout != HudLayout::Edges;
        return showsParkedArt && (right <= frame->center.x - frame->size.width / 2.0f || left >= frame->center.x + frame->size.width / 2.0f);
    }

    void ReachWindowEdges(Point& first, Point& second, bool isPicture)
    {
        if (HasOffset() || drawsWipe)
            return;
        if (!FindFrame())
            return;
        drawnBox.Include(first);
        drawnBox.Include(second);
        if (firstDrawnBox.IsEmpty())
        {
            firstDrawnBox.Include(first);
            firstDrawnBox.Include(second);
        }
        auto& left = first.x <= second.x ? first.x : second.x;
        auto& right = first.x <= second.x ? second.x : first.x;
        auto& top = first.y <= second.y ? first.y : second.y;
        auto& bottom = first.y <= second.y ? second.y : first.y;
        if (IsParkedArt(left, right))
        {
            second = first;
            return;
        }
        const auto hasShape = [&](float aspect) { return std::abs((right - left) / aspect - (bottom - top)) < shapeTolerance; };
        const Size window = Window::CurrentSize();
        const bool coversWindow = std::abs(right - left - window.width) < shapeTolerance && std::abs(bottom - top - window.height) < shapeTolerance;
        if (!SpansWidth(left, right) || (isPicture && (hasShape(designAspect) || hasShape(classicAspect) || coversWindow)))
            return;
        PullToWindow(left, right, frame->center.x, VisibleWidth(), Canvas::GapBeside());
        PullToWindow(top, bottom, frame->center.y, frame->size.height, GapBelow());
    }

    void ReachWithPicture(SafetyHookContext& context)
    {
        ReachWindowEdges(*reinterpret_cast<Point*>(context.r9), **reinterpret_cast<Point**>(context.rsp + secondCornerOffset), true);
    }

    void ReachWithColor(SafetyHookContext& context)
    {
        ReachWindowEdges(*reinterpret_cast<Point*>(context.r8), *reinterpret_cast<Point*>(context.r9), false);
    }

    void ReachWithCorners(std::uint8_t* corners, std::size_t stride, bool isPicture)
    {
        const auto corner = [corners, stride](std::int64_t index) -> Point& { return *reinterpret_cast<Point*>(corners + index * stride); };
        Box drawn;
        for (std::int64_t index = 0; index < rectangleCorners; ++index)
            drawn.Include(corner(index));
        Point low = drawn.low;
        Point high = drawn.high;
        ReachWindowEdges(low, high, isPicture);
        for (std::int64_t index = 0; index < rectangleCorners; ++index)
        {
            Point& point = corner(index);
            if (point.x == drawn.low.x)
                point.x = low.x;
            else if (point.x == drawn.high.x)
                point.x = high.x;
            if (point.y == drawn.low.y)
                point.y = low.y;
            else if (point.y == drawn.high.y)
                point.y = high.y;
        }
    }

    void ReachWithStrip(SafetyHookContext& context)
    {
        const auto count = *reinterpret_cast<const std::int64_t*>(context.rbp + stripCountOffset);
        auto* const corners = reinterpret_cast<std::uint8_t*>(context.rbx - stripCursorLead - count * stripStride);
        if (count == rectangleCorners)
            ReachWithCorners(corners, stripStride, false);
    }

    std::uint8_t* BeginPrimitive(int count, int stride, int options)
    {
        vertices = beginHook.call<std::uint8_t*>(count, stride, options);
        vertexSize = static_cast<std::size_t>(stride);
        return vertices;
    }

    void HideParkedPrimitive(int count)
    {
        if (!FindFrame() || !frame->parksArtOutside)
            return;
        const auto vertex = [](int index) -> Point& { return *reinterpret_cast<Point*>(vertices + index * vertexSize); };
        Box drawn;
        for (int index = 0; index < count; ++index)
            drawn.Include(vertex(index));
        if (!drawn.IsEmpty() && IsParkedArt(drawn.low.x, drawn.high.x))
            for (int index = 1; index < count; ++index)
                vertex(index) = vertex(0);
    }

    void SurroundWithWipe(std::uint8_t* corners)
    {
        const auto corner = [corners](std::int64_t index) -> Point& { return *reinterpret_cast<Point*>(corners + index * vertexSize); };
        Box piece;
        for (std::int64_t index = 0; index < rectangleCorners; ++index)
            piece.Include(corner(index));
        const Point middle{ (piece.low.x + piece.high.x) / 2.0f, (piece.low.y + piece.high.y) / 2.0f };
        const Point reach{ VisibleWidth() * (0.5f + Canvas::GapBeside()), frame->size.height * (0.5f + GapBelow()) };
        const Point center = frame->center;
        const bool isBeside = piece.high.x <= center.x || piece.low.x >= center.x;
        const bool isAboveOrBelow = piece.high.y <= center.y || piece.low.y >= center.y;
        if (!isBeside && !isAboveOrBelow)
            return;
        Box wide = piece;
        if (piece.low.x < center.x)
            wide.low.x = std::min(piece.low.x, center.x - reach.x);
        if (piece.high.x > center.x)
            wide.high.x = std::max(piece.high.x, center.x + reach.x);
        if (piece.low.y < center.y)
            wide.low.y = std::min(piece.low.y, center.y - reach.y);
        if (piece.high.y > center.y)
            wide.high.y = std::max(piece.high.y, center.y + reach.y);
        for (std::int64_t index = 0; index < rectangleCorners; ++index)
        {
            Point& point = corner(index);
            point = { point.x < middle.x ? wide.low.x : wide.high.x, point.y < middle.y ? wide.low.y : wide.high.y };
        }
    }

    struct PictureVertex
    {
        Point position;
        float depth;
        std::uint32_t color;
        Point texture;
        std::uint32_t extra;
    };

    bool ShowsScreenCopy(std::span<const PictureVertex> shape)
    {
        constexpr Point middle{ 0.5f, 0.5f };
        constexpr float smallestCopy = 0.7f;
        constexpr float largestCopy = 1.4f;
        constexpr float proportionTolerance = 0.05f;
        Point drawn{};
        Point shown{};
        for (const PictureVertex& vertex : shape)
        {
            drawn = { std::max(drawn.x, std::abs(vertex.position.x - frame->center.x)), std::max(drawn.y, std::abs(vertex.position.y - frame->center.y)) };
            shown = { std::max(shown.x, std::abs(vertex.texture.x - middle.x)), std::max(shown.y, std::abs(vertex.texture.y - middle.y)) };
        }
        if (shown.x == 0.0f || shown.y == 0.0f)
            return false;
        const float across = drawn.x / shown.x / frame->size.width;
        const float down = drawn.y / shown.y / frame->size.height;
        return across > smallestCopy && across < largestCopy && std::abs(across - down) < proportionTolerance;
    }

    Point SpreadFrom(Point center, Point point)
    {
        const Point spread{ 1.0f + 2.0f * Canvas::GapBeside(), 1.0f + 2.0f * Canvas::GapBelow() };
        return { center.x + (point.x - center.x) * spread.x, center.y + (point.y - center.y) * spread.y };
    }

    bool ShowsMiddleOfWindow(std::span<const PictureVertex> shape, Point windowCenter)
    {
        constexpr float pixelTolerance = 2.0f;
        const auto [left, right] = std::ranges::minmax(shape | std::views::transform([](const PictureVertex& vertex) { return vertex.position.x; }));
        return right - left >= frame->size.width && std::ranges::any_of(shape, [windowCenter](const PictureVertex& vertex) {
            return vertex.position.x == frame->center.x && vertex.position.y == frame->center.y &&
                std::abs(vertex.texture.x - windowCenter.x) <= pixelTolerance && std::abs(vertex.texture.y - windowCenter.y) <= pixelTolerance;
        });
    }

    void SpreadScreenCopy(int count)
    {
        if (vertexSize != sizeof(PictureVertex) || count <= rectangleCorners || !FindFrame())
            return;
        const std::span shape(reinterpret_cast<PictureVertex*>(vertices), static_cast<std::size_t>(count));
        const Size window = Window::CurrentSize();
        const Point windowCenter{ window.width / 2.0f, window.height / 2.0f };
        const bool showsMiddle = ShowsMiddleOfWindow(shape, windowCenter);
        if (!showsMiddle && !(frame->parksArtOutside && ShowsScreenCopy(shape)))
            return;
        for (PictureVertex& vertex : shape)
        {
            vertex.position = SpreadFrom(frame->center, vertex.position);
            if (showsMiddle)
                vertex.texture = SpreadFrom(windowCenter, vertex.texture);
        }
    }

    void* EndPrimitive(int count, int kind, int options)
    {
        if (vertices)
            SpreadScreenCopy(count);
        if (vertices && drawsWipe && count % rectangleCorners == 0 && FindFrame())
            for (std::int64_t index = 0; index < count; index += rectangleCorners)
                SurroundWithWipe(vertices + index * vertexSize);
        if (vertices)
            HideParkedPrimitive(count);
        if (vertices && HasOffset())
            for (int index = 0; index < count; ++index)
            {
                Point& point = *reinterpret_cast<Point*>(vertices + index * vertexSize);
                point = { point.x + drawingOffset.x, point.y + drawingOffset.y };
            }
        else if (vertices && count == rectangleCorners && (spritesReachEdges || vertexSize == plainColorVertexSize))
            ReachWithCorners(vertices, vertexSize, vertexSize != plainColorVertexSize);
        vertices = nullptr;
        return endHook.call<void*>(count, kind, options);
    }

    void HookPrimitives()
    {
        const auto begins = Host::FindInCode(beginPrimitivePattern);
        std::vector<std::uint8_t*> ends;
        for (const char* const pattern : endPrimitivePatterns)
            std::ranges::copy(Host::FindInCode(pattern), std::back_inserter(ends));
        if (begins.size() != 1 || ends.size() != 1)
        {
            logFile->error("Primitives: {} begins, {} ends, feature disabled", begins.size(), ends.size());
            return;
        }
        beginHook = safetyhook::create_inline(begins.front(), BeginPrimitive);
        endHook = safetyhook::create_inline(ends.front(), EndPrimitive);
        logFile->info("Primitive hooks: {} {}", static_cast<bool>(beginHook), static_cast<bool>(endHook));
    }

    void Install()
    {
        const auto site = Host::FindOnly("Canvas placement", placeCanvasPattern);
        if (!site || std::ranges::none_of(frames, [](const Frame& entry) { return Host::IsRunning(entry.game); }))
            return;
        placeCanvasHook = safetyhook::create_mid(site, FollowCanvas);
        if (const auto site = Host::FindOnly("Full-screen art, snapped", snapQuadPattern))
            snapQuadHook = safetyhook::create_mid(site, ReachWithPicture);
        if (const auto site = Host::FindOnly("Full-screen art, plain", plainQuadPattern))
            plainQuadHook = safetyhook::create_mid(site, ReachWithPicture);
        if (const auto site = Host::FindOnly("Full-screen art, flat", flatQuadPattern))
            flatQuadHook = safetyhook::create_mid(site, ReachWithColor);
        if (const auto site = Host::FindOnly("Full-screen art, flat snapped", flatSnapQuadPattern))
            flatSnapQuadHook = safetyhook::create_mid(site, ReachWithColor);
        spritesReachEdges = Host::IsRunning(L"KINGDOM HEARTS Re_Chain of Memories.exe");
        HookPrimitives();
        const auto strips = Host::FindInCode(flatStripPattern);
        for (std::size_t index = 0; index < std::min(strips.size(), flatStripHooks.size()); ++index)
            flatStripHooks[index] = safetyhook::create_mid(strips[index] + stripFinishedOffset, ReachWithStrip);
        logFile->info("Full-screen art hooks: {} {} {}, {} strips", static_cast<bool>(snapQuadHook), static_cast<bool>(plainQuadHook),
            static_cast<bool>(flatQuadHook), std::ranges::count_if(flatStripHooks, [](const auto& hook) { return static_cast<bool>(hook); }));
    }
}

namespace WorldMarkers
{
    using FullScreenArt::Point;

    constexpr char birthBySleepPattern[] = "40 53 48 83 EC 40 48 8B C2 0F 29 74 24 30 48 8B D9 48 8D 54 24 20 48 8B C8 E8";
    constexpr char dreamDropPattern[] = "40 53 48 81 EC C0 00 00 00 0F B7 05 ?? ?? ?? ?? 4C 8D 44 24 30 F3 0F 10 02 83 E0 0F";
    constexpr Point birthBySleepCenter{ 240.0f, 136.0f };
    constexpr Point dreamDropCenter{ 0.0f, 0.0f };

    SafetyHookInline birthBySleepHook;
    SafetyHookInline dreamDropHook;

    void FollowScreenShape(Point& marker, Point center)
    {
        marker.x = center.x + (marker.x - center.x) * (1.0f + 2.0f * Canvas::GapBeside());
        marker.y = center.y + (marker.y - center.y) * (1.0f + 2.0f * Canvas::GapBelow());
    }

    int ProjectInBirthBySleep(Point* marker, const void* camera, const void* world)
    {
        const int visible = birthBySleepHook.call<int>(marker, camera, world);
        FollowScreenShape(*marker, birthBySleepCenter);
        return visible;
    }

    bool ProjectInDreamDrop(Point* marker, const void* world)
    {
        const bool visible = dreamDropHook.call<bool>(marker, world);
        FollowScreenShape(*marker, dreamDropCenter);
        return visible;
    }

    void Install()
    {
        if (Host::IsRunning(L"KINGDOM HEARTS Birth by Sleep FINAL MIX.exe"))
        {
            if (const auto site = Host::FindOnly("World markers", birthBySleepPattern))
                birthBySleepHook = safetyhook::create_inline(site, ProjectInBirthBySleep);
        }
        else if (Host::IsRunning(L"KINGDOM HEARTS Dream Drop Distance.exe"))
        {
            if (const auto site = Host::FindOnly("World markers", dreamDropPattern))
                dreamDropHook = safetyhook::create_inline(site, ProjectInDreamDrop);
        }
    }
}

namespace ScreenWipe
{
    constexpr char finishPattern[] = "48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 33 C0 48 8D 0D ?? ?? ?? ?? 48 89 05 ?? ?? ?? ?? 48 83 C4 20 5B E9 ?? ?? ?? ??";
    constexpr std::size_t wipeDisplacementOffset = 17;
    constexpr std::size_t drawDisplacementOffset = 34;

    const std::uint8_t* wipe = nullptr;
    SafetyHookInline drawHook;

    std::uint8_t* TargetOf(std::uint8_t* displacement)
    {
        std::int32_t distance = 0;
        std::memcpy(&distance, displacement, sizeof(distance));
        return displacement + sizeof(distance) + distance;
    }

    void* Draw(const std::uint8_t* sequence)
    {
        FullScreenArt::drawsWipe = sequence == wipe;
        void* const result = drawHook.call<void*>(sequence);
        FullScreenArt::drawsWipe = false;
        return result;
    }

    void Install()
    {
        if (!Host::IsRunning(L"KINGDOM HEARTS II FINAL MIX.exe"))
            return;
        if (const auto site = Host::FindOnly("Screen wipe", finishPattern))
        {
            wipe = TargetOf(site + wipeDisplacementOffset);
            drawHook = safetyhook::create_inline(TargetOf(site + drawDisplacementOffset), Draw);
            logFile->info("Screen wipe hook: {}", static_cast<bool>(drawHook));
        }
    }
}

namespace HudGap
{
    float Beside()
    {
        return settings.layout == HudLayout::Edges ? Canvas::GapBeside() : 0.0f;
    }

    float Below()
    {
        return settings.layout == HudLayout::Centered ? 0.0f : Canvas::GapBelow();
    }
}

namespace LayoutHud
{
    struct Library
    {
        const wchar_t* game;
        const char* drawSequencePattern;
        const char* drawGroupPattern;
        std::size_t idOffset;
        std::size_t flagsOffset;
        std::size_t sheetOffset;
        std::size_t partsOffset;
        std::size_t letterSize;
        std::size_t positionOffset;
        Size canvas;
    };

    struct Placement
    {
        const std::uint8_t* layout;
        std::uint32_t id;
        int side;
        int edge;
    };

    constexpr std::array<Library, 2> libraries{ {
        { L"KINGDOM HEARTS Birth by Sleep FINAL MIX.exe",
          "48 89 74 24 10 57 48 83 EC 30 F6 81 87 00 00 00 10 0F B7 F2 48 8B F9 0F 84",
          "40 55 53 41 56 48 8D 6C 24 D0 48 81 EC 30 01 00 00 F6 81 87 00 00 00 10",
          0x18, 0x87, 0x90, 0x98, sizeof(char), 0, { 480.0f, 270.0f } },
        { L"KINGDOM HEARTS Dream Drop Distance.exe",
          "48 89 5C 24 08 57 48 83 EC 40 F6 81 F3 00 00 00 10",
          "48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 56 41 57 48 8D 6C 24 B9 48 81 EC C0 00 00 00 F6 81 F3 00 00 00 10",
          0x50, 0xF3, 0xF8, 0x108, sizeof(wchar_t), 0x84, { 960.0f, 540.0f } },
    } };
    constexpr std::uint8_t followsWorldPosition = 0x10;
    constexpr std::size_t sheetNameOffset = 8;
    constexpr float middleShare = 0.15f;
    constexpr std::array<std::string_view, 13> fieldSheets{
        "bc0", "gauge_", "gage_", "info_0", "info_up_", "itemget_", "m_gage_", "s_gage", "dl_0", "msn_", "map_", "world_map", "ride_0",
    };

    const Library* library = nullptr;
    SafetyHookInline drawSequenceHook;
    SafetyHookInline drawGroupHook;
    std::array<Placement, 64> placements{};
    std::size_t nextPlacement = 0;

    template <typename Value>
    Value Read(const std::uint8_t* object, std::size_t offset)
    {
        Value value;
        std::memcpy(&value, object + offset, sizeof(value));
        return value;
    }

    bool StartsWith(const std::uint8_t* name, std::string_view start)
    {
        for (std::size_t index = 0; index < start.size(); ++index)
            if (name[index * library->letterSize] != static_cast<std::uint8_t>(start[index]))
                return false;
        return true;
    }

    bool IsFieldHud(const std::uint8_t* part)
    {
        const auto sheet = part ? Read<const std::uint8_t*>(part, library->sheetOffset) : nullptr;
        return sheet && std::ranges::any_of(fieldSheets, [sheet](std::string_view start) { return StartsWith(sheet + sheetNameOffset, start); });
    }

    int NearestEdge(float low, float high, float center, float length)
    {
        const float offset = ((low + high) / 2.0f - center) / length;
        return offset < -middleShare ? -1 : offset > middleShare ? 1 : 0;
    }

    void Remember(const std::uint8_t* layout, const FullScreenArt::Box& box)
    {
        if (!FullScreenArt::frame)
            return;
        const auto& frame = *FullScreenArt::frame;
        placements[nextPlacement++ % placements.size()] = { layout, Read<std::uint32_t>(layout, library->idOffset),
            NearestEdge(box.low.x, box.high.x, frame.center.x, frame.size.width),
            NearestEdge(box.low.y, box.high.y, frame.center.y, frame.size.height) };
    }

    void* DrawFieldHud(SafetyHookInline& draw, const std::uint8_t* layout, std::uintptr_t pass, std::uintptr_t options)
    {
        const auto id = Read<std::uint32_t>(layout, library->idOffset);
        const auto known = std::ranges::find_if(placements, [layout, id](const Placement& entry) {
            return entry.layout == layout && entry.id == id;
        });
        if (known == placements.end())
        {
            FullScreenArt::drawnBox = {};
            void* const result = draw.call<void*>(layout, pass, options);
            if (!FullScreenArt::drawnBox.IsEmpty())
                Remember(layout, FullScreenArt::drawnBox);
            return result;
        }
        const Canvas::View view{ .shiftRight = known->side * HudGap::Beside(), .shiftDown = known->edge * HudGap::Below() };
        if (library->positionOffset)
        {
            auto& position = *reinterpret_cast<FullScreenArt::Point*>(const_cast<std::uint8_t*>(layout) + library->positionOffset);
            const auto designed = position;
            position.x += view.shiftRight * library->canvas.width;
            position.y += view.shiftDown * library->canvas.height;
            void* const result = draw.call<void*>(layout, pass, options);
            position = designed;
            return result;
        }
        const Canvas::View previous = Canvas::Show(view);
        void* const result = draw.call<void*>(layout, pass, options);
        Canvas::Show(previous);
        return result;
    }

    void* DrawAnchored(SafetyHookInline& draw, const std::uint8_t* layout, const std::uint8_t* part, std::uintptr_t pass, std::uintptr_t options)
    {
        if (layout[library->flagsOffset] & followsWorldPosition)
        {
            FullScreenArt::drawsWorldMarker = true;
            void* const result = draw.call<void*>(layout, pass, options);
            FullScreenArt::drawsWorldMarker = false;
            return result;
        }
        if (!IsFieldHud(part))
            return draw.call<void*>(layout, pass, options);
        return DrawFieldHud(draw, layout, pass, options);
    }

    void* DrawSequence(const std::uint8_t* layout, std::uintptr_t pass, std::uintptr_t options)
    {
        return DrawAnchored(drawSequenceHook, layout, layout, pass, options);
    }

    void* DrawGroup(const std::uint8_t* layout, std::uintptr_t pass, std::uintptr_t options)
    {
        return DrawAnchored(drawGroupHook, layout, Read<const std::uint8_t*>(layout, library->partsOffset), pass, options);
    }

    void Install()
    {
        const auto known = std::ranges::find_if(libraries, [](const Library& entry) { return Host::IsRunning(entry.game); });
        if (known == libraries.end() || !Canvas::Locate())
            return;
        library = std::to_address(known);
        if (const auto site = Host::FindOnly("HUD sequences", library->drawSequencePattern))
            drawSequenceHook = safetyhook::create_inline(site, DrawSequence);
        if (const auto site = Host::FindOnly("HUD groups", library->drawGroupPattern))
            drawGroupHook = safetyhook::create_inline(site, DrawGroup);
        logFile->info("HUD layout hooks: {} {}", static_cast<bool>(drawSequenceHook), static_cast<bool>(drawGroupHook));
    }
}

namespace MiniMap
{
    struct Clip
    {
        std::int32_t left;
        std::int32_t top;
        std::int32_t width;
        std::int32_t height;
    };

    constexpr wchar_t game[] = L"KINGDOM HEARTS Dream Drop Distance.exe";
    constexpr char drawClipPattern[] =
        "83 79 50 00 48 8B D9 74 ?? F3 0F 10 0D ?? ?? ?? ?? 0F 57 DB F3 0F 10 05 ?? ?? ?? ?? 0F 57 D2 E8";
    constexpr char clipPattern[] =
        "F3 0F 5C F0 0F 57 C0 F3 48 0F 2A C0 F3 0F 2C D6 F3 0F 5C F8 F3 0F 2C CF E8";
    constexpr std::size_t clipLoadedOffset = 24;
    constexpr std::size_t clipOffset = 0x58;
    constexpr Clip designedClip{ 332, -245, 128, 128 };
    constexpr Size canvas{ 960.0f, 540.0f };

    SafetyHookMid drawClipHook;
    SafetyHookMid clipHook;

    bool IsMiniMap(std::uintptr_t drawing)
    {
        return std::memcmp(reinterpret_cast<const void*>(drawing + clipOffset), &designedClip, sizeof(designedClip)) == 0;
    }

    void ChooseOffset(SafetyHookContext& context)
    {
        FullScreenArt::drawingOffset = {};
        if (!IsMiniMap(context.rcx))
            return;
        FullScreenArt::drawingOffset = { std::round(HudGap::Beside() * canvas.width), -std::round(HudGap::Below() * canvas.height) };
    }

    void MoveClip(SafetyHookContext& context)
    {
        context.rcx = static_cast<std::uint32_t>(context.rcx + static_cast<std::int32_t>(FullScreenArt::drawingOffset.x));
        context.rdx = static_cast<std::uint32_t>(context.rdx + static_cast<std::int32_t>(FullScreenArt::drawingOffset.y));
    }

    void Install()
    {
        if (!Host::IsRunning(game))
            return;
        const auto drawClip = Host::FindOnly("Minimap drawing", drawClipPattern);
        const auto clip = Host::FindOnly("Minimap clip", clipPattern);
        if (!drawClip || !clip)
            return;
        drawClipHook = safetyhook::create_mid(drawClip, ChooseOffset);
        clipHook = safetyhook::create_mid(clip + clipLoadedOffset, MoveClip);
        logFile->info("Minimap hooks: {} {}", static_cast<bool>(drawClipHook), static_cast<bool>(clipHook));
    }
}

namespace LayerHud
{
    constexpr int subpixels = 16;
    constexpr int canvasHeight = 384;
    constexpr int classicWidth = 512;

    struct Part
    {
        void** functions;
        Part* next;
    };

    struct Layer
    {
        Part* first;
        Part* last;
    };

    struct Corner
    {
        int x;
        int y;
    };

    struct Shift
    {
        int right = 0;
        int down = 0;
    };

    struct Bounds
    {
        int left;
        int top;
        int right;
        int bottom;

        bool Touches(const Bounds& other) const
        {
            return left <= other.right && other.left <= right && top <= other.bottom && other.top <= bottom;
        }

        bool SpansCanvas() const
        {
            return right - left >= (classicWidth - 1) * subpixels || bottom - top >= (canvasHeight - 1) * subpixels;
        }

        int CenterX() const { return (left + right) / 2; }
        int CenterY() const { return (top + bottom) / 2; }

        void Include(const Bounds& other)
        {
            left = std::min(left, other.left);
            top = std::min(top, other.top);
            right = std::max(right, other.right);
            bottom = std::max(bottom, other.bottom);
        }
    };

    enum class Kind { Sprite, Clip, Text, Model };

    using Matrix = std::array<std::array<float, 4>, 4>;

    struct ReshapedModel
    {
        Part* part;
        const Matrix* designed;
        Matrix reshaped;
    };

    struct Element
    {
        Part* part;
        Kind kind;
        Bounds bounds;
        std::size_t widget;
        Shift shift;
        bool followsEarlierLayer;

        bool IsAttached() const { return (kind == Kind::Text || kind == Kind::Model) && !followsEarlierLayer; }
    };

    constexpr wchar_t game[] = L"KINGDOM HEARTS Re_Chain of Memories.exe";
    constexpr char drawLayerPattern[] = "40 53 55 56 48 83 EC 20 48 8B 32 48 8B E9 E8 ?? ?? ?? ?? 8B D8 48 85 F6 0F 84 DC 00 00 00";
    constexpr char drawSpritePattern[] = "48 89 6C 24 20 56 48 83 EC 40 48 8B 71 28 48 8B E9 48 85 F6 0F 84 BC 02 00 00 8B 4E 10";
    constexpr char drawClipPattern[] =
        "40 53 48 83 EC 30 48 8B D9 48 C7 44 24 28 0E 00 00 00 48 B8 00 80 00 00 00 80 00 10 48 8D 4C 24 20 BA 01 00 27 41";
    constexpr char drawTextPattern[] = "48 8B 41 58 48 85 C0 74 09 80 38 00 0F 85 ?? ?? ?? ?? C3 CC";
    constexpr char drawModelPattern[] =
        "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B 7B 78 8B 4F 14 E8 ?? ?? ?? ?? 48 85 C0 74 38";
    constexpr char drawModelOverlayPattern[] = "40 53 48 83 EC 20 48 8B D9 E8 ?? ?? ?? ?? 48 8B 43 20 F6 40 30 02 74 ?? 48 8B CB E8";
    constexpr char usesInsetHudPattern[] =
        "40 53 48 83 EC 20 E8 ?? ?? ?? ?? F3 0F 2C 18 E8 ?? ?? ?? ?? F3 0F 2C 48 04 B8 80 02 00 00 66 3B D8";
    constexpr std::size_t drawFunction = 3;
    constexpr std::size_t layersOffset = 8;
    constexpr std::size_t spriteTextureOffset = 0x28;
    constexpr std::size_t spriteCornersOffset = 0x30;
    constexpr std::size_t clipAreaOffset = 0x28;
    constexpr std::size_t textPositionOffset = 0x28;
    constexpr std::size_t overlayModelOffset = 0x20;
    constexpr std::size_t modelPositionOffset = 0x158;
    constexpr std::size_t modelMatrixOffset = 0x160;
    constexpr std::ptrdiff_t firstHudLayer = 1;
    constexpr std::ptrdiff_t lastHudLayer = 8;
    constexpr std::ptrdiff_t cursorLayer = 2;
    constexpr int outerRow = 160 * subpixels;
    constexpr int middleRows = 100 * subpixels;
    constexpr int middleColumns = 50 * subpixels;
    constexpr int widestCursor = 48 * subpixels;
    constexpr float canvasWidth = 2048.0f / 3.0f;
    constexpr float canvasCenter = 2048.0f;
    constexpr float sideMargin = (canvasWidth - classicWidth) / 2.0f;

    SafetyHookInline hook;
    SafetyHookInline insetHook;
    void* drawSprite = nullptr;
    void* drawClip = nullptr;
    void* drawText = nullptr;
    void* drawModel = nullptr;
    void* drawModelOverlay = nullptr;
    std::vector<Element> elements;
    std::vector<ReshapedModel> models;
    std::map<const Part*, Shift> modelShifts;

    template <typename Value>
    Value& Field(Part* part, std::size_t offset)
    {
        return *reinterpret_cast<Value*>(reinterpret_cast<std::uint8_t*>(part) + offset);
    }

    Bounds BoundsOf(Part* part, Kind kind)
    {
        if (kind == Kind::Clip)
        {
            const auto& area = Field<Bounds>(part, clipAreaOffset);
            return { area.left * subpixels, area.top * subpixels, area.right * subpixels, area.bottom * subpixels };
        }
        if (kind == Kind::Text)
        {
            const auto& position = Field<Corner>(part, textPositionOffset);
            return { position.x, position.y, position.x, position.y };
        }
        if (kind == Kind::Model)
        {
            const auto position = Field<FullScreenArt::Point>(part, modelPositionOffset);
            const float fromCenter = position.x - canvasCenter;
            const int x = static_cast<int>((fromCenter - std::copysign(sideMargin, fromCenter)) * subpixels);
            const int y = static_cast<int>((position.y - canvasCenter) * subpixels);
            return { x, y, x, y };
        }
        const auto& corners = Field<std::array<Corner, 4>>(part, spriteCornersOffset);
        const auto [left, right] = std::ranges::minmax(corners, {}, &Corner::x);
        const auto [top, bottom] = std::ranges::minmax(corners, {}, &Corner::y);
        return { left.x, top.y, right.x, bottom.y };
    }

    void Move(const Element& element, int direction)
    {
        const int right = direction * element.shift.right;
        const int down = direction * element.shift.down;
        if (element.kind == Kind::Clip)
        {
            auto& area = Field<Bounds>(element.part, clipAreaOffset);
            area = { area.left + right, area.top + down, area.right + right, area.bottom + down };
        }
        else if (element.kind == Kind::Text)
        {
            auto& position = Field<Corner>(element.part, textPositionOffset);
            position = { position.x + right * subpixels, position.y + down * subpixels };
        }
        else if (element.kind == Kind::Model)
        {
            auto& position = Field<FullScreenArt::Point>(element.part, modelPositionOffset);
            position = { position.x + static_cast<float>(right), position.y + static_cast<float>(down) };
        }
        else
            for (auto& corner : Field<std::array<Corner, 4>>(element.part, spriteCornersOffset))
                corner = { corner.x + right * subpixels, corner.y + down * subpixels };
    }

    std::optional<Kind> KindOf(const Part* part)
    {
        const void* const draw = part->functions[drawFunction];
        if (draw == drawSprite)
            return Kind::Sprite;
        if (draw == drawClip)
            return Kind::Clip;
        if (draw == drawText)
            return Kind::Text;
        if (draw == drawModel)
            return Kind::Model;
        return std::nullopt;
    }

    void Collect(const Layer* layer)
    {
        elements.clear();
        for (Part* next = layer->first; next; next = next->next)
        {
            const bool isOverlay = next->functions[drawFunction] == drawModelOverlay;
            Part* const part = isOverlay ? Field<Part*>(next, overlayModelOffset) : next;
            const auto kind = part ? KindOf(part) : std::nullopt;
            if (!kind || (isOverlay && (*kind != Kind::Model || std::ranges::contains(elements, part, &Element::part))))
                continue;
            const Bounds bounds = BoundsOf(part, *kind);
            if (!bounds.SpansCanvas())
                elements.push_back({ part, *kind, bounds, elements.size(), {}, isOverlay });
        }
    }

    std::size_t WidgetOf(std::size_t index)
    {
        while (elements[index].widget != index)
            index = elements[index].widget;
        return index;
    }

    bool ShareTexture(const Element& first, const Element& second)
    {
        return Field<const void*>(first.part, spriteTextureOffset) == Field<const void*>(second.part, spriteTextureOffset);
    }

    bool IsCentered(const Bounds& widget)
    {
        return std::abs(widget.CenterX()) < middleColumns;
    }

    std::vector<Bounds> WidgetBounds()
    {
        std::vector<Bounds> widgets;
        for (const auto& element : elements)
            widgets.push_back(element.bounds);
        for (std::size_t index = 0; index < elements.size(); ++index)
            widgets[WidgetOf(index)].Include(elements[index].bounds);
        return widgets;
    }

    void JoinTouchingSprites()
    {
        for (std::size_t index = 1; index < elements.size(); ++index)
            for (std::size_t earlier = 0; earlier < index; ++earlier)
            {
                const auto& [sprite, other] = std::tie(elements[index], elements[earlier]);
                if (sprite.kind == Kind::Sprite && other.kind == Kind::Sprite && sprite.bounds.Touches(other.bounds)
                    && ShareTexture(sprite, other))
                    elements[WidgetOf(index)].widget = WidgetOf(earlier);
            }
    }

    void JoinCenteredWidgets()
    {
        const auto widgets = WidgetBounds();
        const auto isCenteredWidget = [&widgets](std::size_t index) {
            return elements[index].kind == Kind::Sprite && elements[index].widget == index && IsCentered(widgets[index]);
        };
        std::vector<std::size_t> centered;
        for (std::size_t index = 0; index < elements.size(); ++index)
            if (isCenteredWidget(index))
                centered.push_back(index);
        for (const auto index : centered)
            for (const auto other : centered)
                if (WidgetOf(index) != WidgetOf(other) && widgets[index].Touches(widgets[other]))
                    elements[WidgetOf(index)].widget = WidgetOf(other);
    }

    void AttachToSpritesBelow()
    {
        for (std::size_t index = 0; index < elements.size(); ++index)
            for (std::size_t below = index; elements[index].IsAttached() && below-- > 0;)
                if (elements[below].kind == Kind::Sprite && elements[below].bounds.Touches(elements[index].bounds))
                {
                    elements[index].widget = WidgetOf(below);
                    break;
                }
    }

    Shift ShiftOf(const Bounds& widget, bool mayBeCursor)
    {
        const bool isOuterRow = std::abs(widget.CenterY()) > middleRows && (widget.top < -outerRow || widget.bottom > outerRow);
        const bool isCursor = mayBeCursor && (!isOuterRow || IsCentered(widget) || widget.right - widget.left < widestCursor);
        if (isCursor || (IsCentered(widget) && !isOuterRow))
            return {};
        const int beside = static_cast<int>(std::lround(HudGap::Beside() * canvasWidth));
        const int below = static_cast<int>(std::lround(HudGap::Below() * canvasHeight));
        return { IsCentered(widget) ? 0 : widget.CenterX() < 0 ? -beside : beside, widget.CenterY() < 0 ? -below : below };
    }

    void MoveClipsWithContents()
    {
        Shift contents;
        for (auto& element : elements | std::views::reverse)
        {
            if (element.kind == Kind::Clip)
                element.shift = contents;
            else
                contents = element.shift;
        }
    }

    void PlaceWidgets(const Layer* layer, bool mayHoldCursor)
    {
        Collect(layer);
        JoinTouchingSprites();
        if (!mayHoldCursor)
            JoinCenteredWidgets();
        AttachToSpritesBelow();
        const auto widgets = WidgetBounds();
        for (std::size_t index = 0; index < elements.size(); ++index)
        {
            auto& element = elements[index];
            if (element.followsEarlierLayer)
                element.shift = modelShifts[element.part];
            else
                element.shift = ShiftOf(widgets[WidgetOf(index)], mayHoldCursor);
            if (element.kind == Kind::Model)
                modelShifts[element.part] = element.shift;
        }
        MoveClipsWithContents();
    }

    void ReshapeModels()
    {
        const float width = 1.0f / (1.0f + 2.0f * Canvas::GapBeside());
        const float height = 1.0f / (1.0f + 2.0f * Canvas::GapBelow());
        models.clear();
        for (const auto& element : elements)
        {
            const auto designed = element.kind == Kind::Model ? Field<const Matrix*>(element.part, modelMatrixOffset) : nullptr;
            if (!designed)
                continue;
            auto& model = models.emplace_back(element.part, designed, *designed);
            for (auto& row : model.reshaped)
            {
                row[0] *= width;
                row[1] *= height;
            }
        }
        for (const auto& model : models)
            Field<const Matrix*>(model.part, modelMatrixOffset) = &model.reshaped;
    }

    void DrawLayer(const std::uint8_t* manager, const Layer* layer)
    {
        const auto layers = *reinterpret_cast<const Layer* const*>(manager + layersOffset);
        const auto index = layer - layers;
        const bool isHud = index >= firstHudLayer && index <= lastHudLayer;
        if (!isHud || (Canvas::GapBeside() == 0.0f && Canvas::GapBelow() == 0.0f))
            return hook.call<void>(manager, layer);
        if (index == firstHudLayer)
            modelShifts.clear();
        PlaceWidgets(layer, index == cursorLayer);
        ReshapeModels();
        for (const auto& element : elements)
            Move(element, 1);
        hook.call<void>(manager, layer);
        for (const auto& model : models)
            Field<const Matrix*>(model.part, modelMatrixOffset) = model.designed;
        for (const auto& element : elements)
            Move(element, -1);
    }

    int NeverUseInsetHud()
    {
        return 0;
    }

    void Install()
    {
        if (!Host::IsRunning(game))
            return;
        if (const auto site = Host::FindOnly("Inset HUD", usesInsetHudPattern))
            insetHook = safetyhook::create_inline(site, NeverUseInsetHud);
        drawSprite = Host::FindOnly("HUD sprite", drawSpritePattern);
        drawClip = Host::FindOnly("HUD clip", drawClipPattern);
        drawText = Host::FindOnly("HUD text", drawTextPattern);
        drawModel = Host::FindOnly("HUD model", drawModelPattern);
        drawModelOverlay = Host::FindOnly("HUD model overlay", drawModelOverlayPattern);
        const auto site = Host::FindOnly("HUD layers", drawLayerPattern);
        if (!drawSprite || !drawClip || !drawText || !drawModel || !drawModelOverlay || !site)
            return;
        hook = safetyhook::create_inline(site, DrawLayer);
        logFile->info("HUD layers hooks: {} {}", static_cast<bool>(hook), static_cast<bool>(insetHook));
    }
}

namespace WidgetHud
{
    constexpr wchar_t game[] = L"KINGDOM HEARTS II FINAL MIX.exe";
    constexpr char drawLoopPattern[] = "F6 43 10 42 75 ?? 48 8B 03 48 8B CB FF 50 10";
    constexpr std::size_t drawOffset = 6;
    constexpr std::size_t groupOffset = 0x14;
    constexpr char drawMiniMapPattern[] = "40 55 48 81 EC 90 00 00 00 80 B9 E4 0B 00 00 00 48 8B E9 0F 84";
    constexpr std::size_t drawMethodIndex = 2;
    constexpr char fullScreen4By3Pattern[] = "81 FA A0 05 00 00 75 ?? 81 F9 38 04 00 00 75 ?? B8 01 00 00 00";
    constexpr std::size_t answerOffset = 17;
    constexpr float canvasWidthInHeights = 4.0f / 3.0f;

    enum class Side : int { Left = -1, Right = 1 };
    enum class Edge : int { Top = -1, Bottom = 1 };

    struct Anchor
    {
        int group;
        Side side;
        Edge edge;
    };

    constexpr std::array<Anchor, 8> anchors{ {
        { 1, Side::Left, Edge::Bottom },
        { 2, Side::Left, Edge::Bottom },
        { 3, Side::Right, Edge::Bottom },
        { 4, Side::Right, Edge::Bottom },
        { 5, Side::Right, Edge::Bottom },
        { 6, Side::Right, Edge::Top },
        { 7, Side::Left, Edge::Top },
        { 10, Side::Left, Edge::Top },
    } };
    constexpr Anchor miniMapAnchor{ 0, Side::Right, Edge::Top };
    constexpr std::array<int, 3> measuredGroups{ 8, 9, 201 };

    struct Position
    {
        int side = 0;
        int edge = 0;
    };

    SafetyHookMid hook;
    std::map<std::uintptr_t, Position> measured;
    std::uintptr_t measuring = 0;
    const void* drawMiniMap = nullptr;

    const Anchor* AnchorOf(std::uintptr_t widget, int group)
    {
        const auto methods = *reinterpret_cast<const void* const* const*>(widget);
        if (drawMiniMap && methods[drawMethodIndex] == drawMiniMap)
            return &miniMapAnchor;
        const auto known = std::ranges::find(anchors, group, &Anchor::group);
        return known == anchors.end() ? nullptr : std::to_address(known);
    }

    void FinishMeasuring()
    {
        const auto box = std::exchange(FullScreenArt::firstDrawnBox, {});
        if (!measuring || box.IsEmpty() || !FullScreenArt::frame)
            return;
        const auto& frame = *FullScreenArt::frame;
        measured[measuring] = { LayoutHud::NearestEdge(box.low.x, box.high.x, frame.center.x, frame.size.width),
            LayoutHud::NearestEdge(box.low.y, box.high.y, frame.center.y, frame.size.height) };
    }

    void AnchorWidget(SafetyHookContext& context)
    {
        const int group = *reinterpret_cast<const std::int32_t*>(context.rbx + groupOffset);
        const Anchor* const anchor = AnchorOf(context.rbx, group);
        const bool isMeasured = std::ranges::contains(measuredGroups, group);
        FinishMeasuring();
        measuring = isMeasured ? context.rbx : 0;
        Canvas::View view;
        if (isMeasured)
        {
            const Position position = measured[context.rbx];
            view.shiftDown = position.edge * HudGap::Below();
            view.shiftRight = position.side * HudGap::Beside() * designAspect / canvasWidthInHeights;
        }
        if (anchor)
        {
            view.shiftDown = static_cast<int>(anchor->edge) * HudGap::Below();
            view.shiftRight = static_cast<int>(anchor->side) * HudGap::Beside() * designAspect / canvasWidthInHeights;
        }
        Canvas::Show(view);
    }

    void Install()
    {
        if (const auto site = Host::FindOnly("HUD 4:3 layout", fullScreen4By3Pattern))
            Memory::Write(site + answerOffset, std::uint32_t{ 0 });
        if (!Canvas::Locate())
            return;
        drawMiniMap = Host::FindOnly("Minimap", drawMiniMapPattern);
        if (const auto site = Host::FindOnly("HUD widgets", drawLoopPattern))
        {
            hook = safetyhook::create_mid(site + drawOffset, AnchorWidget);
            logFile->info("HUD widgets hook: {}", static_cast<bool>(hook));
        }
    }
}

namespace EffectCamera
{
    constexpr char setCameraPattern[] =
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B FA 48 8B D9 48 8D 15 ?? ?? ?? ?? 49 8B E9 48 8D 0D ?? ?? ?? ?? 49 8B F0 E8";
    constexpr std::size_t horizontalZoom = 0;
    constexpr std::size_t verticalZoom = 5;
    constexpr std::size_t perspective = 11;

    constexpr char projectMarkerPattern[] =
        "48 89 5C 24 08 57 48 83 EC 40 41 0F 10 00 48 8B C2 4C 8D 44 24 20 48 8B D9 48 8D 54 24 30 48 8B C8 41 8B F9";
    constexpr float markerUnits = 16.0f;
    constexpr float canvasCenter = 2048.0f * markerUnits;

    std::atomic<float> canvasEnlargement{ 1.0f };
    SafetyHookMid hook;
    SafetyHookInline markerHook;

    void UseCanvasProjection(SafetyHookContext& context)
    {
        alignas(16) thread_local std::array<float, 16> projection;
        std::memcpy(projection.data(), reinterpret_cast<const void*>(context.rdx), sizeof(projection));
        if (projection[perspective] == 0.0f)
            return;
        projection[horizontalZoom] /= canvasEnlargement;
        projection[verticalZoom] /= canvasEnlargement;
        context.rdx = reinterpret_cast<std::uintptr_t>(projection.data());
    }

    int FollowCanvas(int position)
    {
        return static_cast<int>(canvasCenter + (static_cast<float>(position) - canvasCenter) / canvasEnlargement);
    }

    void* ProjectMarker(std::array<int, 4>* marker, const void* camera, const void* world, int keepsDepth)
    {
        const auto result = markerHook.call<void*>(marker, camera, world, keepsDepth);
        (*marker)[0] = FollowCanvas((*marker)[0]);
        (*marker)[1] = FollowCanvas((*marker)[1]);
        return result;
    }

    void Install()
    {
        if (const auto site = Host::FindOnly("Effect camera", setCameraPattern))
            hook = safetyhook::create_mid(site, UseCanvasProjection);
        if (const auto site = Host::FindOnly("Target marker", projectMarkerPattern))
            markerHook = safetyhook::create_inline(site, ProjectMarker);
    }
}

namespace Hud
{
    constexpr char sideMarginPattern[] =
        "80 3D ?? ?? ?? ?? 00 F3 0F 10 70 04 75 ?? F3 0F 10 00";
    constexpr std::size_t flagDisplacementOffset = 2;
    constexpr std::size_t flagInstructionLength = 7;

    constexpr wchar_t gameWithEdgeAnchoredHud[] = L"KINGDOM HEARTS FINAL MIX.exe";
    constexpr char canvasFitPattern[] = "F3 0F 5C D8 0F 2F DD 77 ?? 0F 2E DD";
    constexpr std::size_t comparisonOffset = 4;
    constexpr std::size_t canvasSizeOffset = 0x40;
    constexpr float fitToHeight = 1.0f;

    SafetyHookMid hook;
    SafetyHookMid canvasHook;
    std::uint8_t* followsScreenAspect = nullptr;

    void FitCanvasShape(SafetyHookContext& context)
    {
        const auto canvas = *reinterpret_cast<const Size*>(context.r9 + canvasSizeOffset);
        const Size window{ context.xmm2.f32[0], context.xmm1.f32[0] };
        const bool designedForWidescreen = static_cast<std::uint32_t>(context.rdx) != 0;
        if (designedForWidescreen || !(canvas.width > 0.0f && canvas.height > 0.0f))
            return;
        const float designHeight = window.width / designAspect;
        if (window.height <= designHeight)
        {
            EffectCamera::canvasEnlargement = 1.0f;
            return;
        }
        const float height = std::min(window.height, window.width * canvas.height / canvas.width);
        EffectCamera::canvasEnlargement = height / designHeight;
        context.xmm1.f32[0] = height;
        context.xmm3.f32[0] = fitToHeight;
    }

    void ChooseMargin(SafetyHookContext& context)
    {
        const auto window = *reinterpret_cast<const Size*>(context.rbx);
        if (!(window.width > 0.0f && window.height > 0.0f))
            return;
        const bool ultrawide = window.width / window.height > designAspect + aspectTolerance;
        const bool shiftsEachWidget = WidgetHud::hook || LayoutHud::drawGroupHook || LayerHud::hook;
        *followsScreenAspect = ultrawide ? settings.layout == HudLayout::Edges && !shiftsEachWidget : static_cast<bool>(canvasHook);
    }

    void Install()
    {
        const auto site = Host::FindOnly("HUD margin", sideMarginPattern);
        if (!site)
            return;
        std::int32_t displacement = 0;
        std::memcpy(&displacement, site + flagDisplacementOffset, sizeof(displacement));
        followsScreenAspect = site + flagInstructionLength + displacement;
        hook = safetyhook::create_mid(site, ChooseMargin);
        logFile->info("HUD margin hook: {}", static_cast<bool>(hook));
        FullScreenArt::Install();
        ScreenWipe::Install();
        if (Host::IsRunning(WidgetHud::game))
            WidgetHud::Install();
        LayoutHud::Install();
        LayerHud::Install();
        MiniMap::Install();
        WorldMarkers::Install();
        if (settings.layout == HudLayout::Centered || !Host::IsRunning(gameWithEdgeAnchoredHud))
            return;
        if (const auto fit = Host::FindOnly("HUD canvas", canvasFitPattern))
        {
            canvasHook = safetyhook::create_mid(fit + comparisonOffset, FitCanvasShape);
            logFile->info("HUD canvas hook: {}", static_cast<bool>(canvasHook));
            EffectCamera::Install();
        }
    }
}

namespace FrameHandoff
{
    constexpr char drawingWaitsPattern[] =
        "E8 ?? ?? ?? ?? 85 C0 74 ?? 8B C8 E8 ?? ?? ?? ?? 90 C7 83 ?? 03 00 00 01 00 00 00";
    constexpr std::size_t drawingStartsOffset = 17;
    constexpr char presentedPattern[] =
        "C6 83 ?? 03 00 00 00 48 8B 4C 24 ?? E8 ?? ?? ?? ?? 85 C0 74 08 8B C8 E8 ?? ?? ?? ?? 90 8B 83 ?? 03 00 00";
    constexpr std::size_t frameReleasedOffset = 29;
    constexpr ULONGLONG longestYieldMilliseconds = 10;

    std::atomic<bool> drawingWaits{ false };
    SafetyHookMid waitHook;
    SafetyHookMid startHook;
    SafetyHookMid releaseHook;

    void LetDrawingStart(SafetyHookContext&)
    {
        const ULONGLONG released = GetTickCount64();
        while (drawingWaits && GetTickCount64() - released < longestYieldMilliseconds)
            SwitchToThread();
    }

    void Install()
    {
        const auto drawing = Host::FindOnly("Frame drawing", drawingWaitsPattern);
        const auto presented = Host::FindOnly("Frame presented", presentedPattern);
        if (!drawing || !presented)
            return;
        startHook = safetyhook::create_mid(drawing + drawingStartsOffset, [](SafetyHookContext&) { drawingWaits = false; });
        if (startHook)
            waitHook = safetyhook::create_mid(drawing, [](SafetyHookContext&) { drawingWaits = true; });
        releaseHook = safetyhook::create_mid(presented + frameReleasedOffset, LetDrawingStart);
        logFile->info("Frame handoff hooks: {} {} {}", static_cast<bool>(waitHook), static_cast<bool>(startHook), static_cast<bool>(releaseHook));
    }
}

namespace SteadyFrames
{
    constexpr char tickPattern[] = "48 8B 8B 00 03 00 00 E8 ?? ?? ?? ?? 48 8B 83 D8 02 00 00";
    constexpr char waitPattern[] =
        "40 53 48 83 EC 20 E8 ?? ?? ?? ?? 48 8D 4C 24 30 48 8B D8 FF 15 ?? ?? ?? ?? 48 8B 4C 24 30 48 89 8B C0 03 00 00 "
        "48 8B 8B 00 03 00 00 E8";
    constexpr std::size_t waitStartsOffset = 44;
    constexpr std::size_t waitEndsOffset = 49;
    constexpr std::size_t semaphoreOffset = 8;
    constexpr char timerPattern[] = "83 7B 34 00 74 ?? 48 8B 8B ?? ?? 00 00 48 85 C9 74 ?? 48 8B 01 FF 50 50";
    constexpr std::size_t timerWaitOffset = 26;
    constexpr std::size_t timerEventOffset = 0x30;
    constexpr std::size_t intervalOffset = 0x44;
    constexpr std::size_t leftoverOffset = 0x50;
    constexpr double ticksPerSecond = 59.94;
    constexpr float correctionShare = 0.1f;

    std::atomic<std::uint32_t> ticks{ 0 };
    std::uint32_t handledTicks = 0;
    std::int64_t nextFrame = 0;
    SafetyHookMid tickHook;
    SafetyHookMid waitStartsHook;
    SafetyHookMid waitEndsHook;
    SafetyHookMid timerHook;

    void ContinueWhenLate(SafetyHookContext& context)
    {
        if (ticks != handledTicks)
            ReleaseSemaphore(*reinterpret_cast<const HANDLE*>(context.rcx + semaphoreOffset), 1, nullptr);
    }

    std::int64_t Now()
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return now.QuadPart;
    }

    std::int64_t CountsPerSecond()
    {
        static const std::int64_t frequency = [] {
            LARGE_INTEGER value;
            QueryPerformanceFrequency(&value);
            return value.QuadPart;
        }();
        return frequency;
    }

    void SleepUntil(std::int64_t moment)
    {
        static const HANDLE precise = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        static const HANDLE timer = precise ? precise : CreateWaitableTimerW(nullptr, FALSE, nullptr);
        constexpr std::int64_t timerUnitsPerSecond = 10'000'000;
        LARGE_INTEGER wait{ .QuadPart = (Now() - moment) * timerUnitsPerSecond / CountsPerSecond() };
        if (wait.QuadPart < 0 && SetWaitableTimer(timer, &wait, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, INFINITE);
    }

    void WaitExactly(SafetyHookContext& context)
    {
        const float interval = *reinterpret_cast<const float*>(context.rsp + intervalOffset);
        if (!(interval > 0.0f))
            return;
        const float progress = context.xmm14.f32[0];
        const float ahead = progress - std::round(progress / interval) * interval;
        const auto counts = static_cast<std::int64_t>((interval - ahead * correctionShare) / ticksPerSecond * CountsPerSecond());
        nextFrame = std::max(nextFrame + counts, Now());
        SleepUntil(nextFrame);
        *reinterpret_cast<float*>(context.rsp + leftoverOffset) = 0.0f;
        SetEvent(*reinterpret_cast<const HANDLE*>(context.rsp + timerEventOffset));
    }

    void Install()
    {
        const auto tick = Host::FindOnly("Frame clock", tickPattern);
        const auto wait = Host::FindOnly("Frame clock wait", waitPattern);
        const auto timer = Host::FindOnly("Frame timer", timerPattern);
        if (tick && wait)
        {
            waitEndsHook = safetyhook::create_mid(wait + waitEndsOffset, [](SafetyHookContext&) { handledTicks = ticks; });
            tickHook = safetyhook::create_mid(tick, [](SafetyHookContext&) { ++ticks; });
            if (waitEndsHook && tickHook)
                waitStartsHook = safetyhook::create_mid(wait + waitStartsOffset, ContinueWhenLate);
        }
        if (timer)
            timerHook = safetyhook::create_mid(timer + timerWaitOffset, WaitExactly);
        logFile->info("Steady frames hooks: {} {}", static_cast<bool>(waitStartsHook), static_cast<bool>(timerHook));
    }
}

namespace SmoothCutscenes
{
    using FrameRateGetter = float (*)();

    struct Choice
    {
        const wchar_t* game;
        const char* pattern;
        std::uint64_t SafetyHookContext::* mode;
        std::uint8_t halfRate;
        std::int32_t playerRate;
    };

    constexpr char frameRatePattern[] = "48 83 EC 28 E8 ?? ?? ?? ?? F3 0F 10 40 30 48 83 C4 28 C3";
    constexpr float halfRateSetting = 30.0f;

    constexpr std::array<Choice, 5> choices{ {
        { L"KINGDOM HEARTS Re_Chain of Memories.exe",
          "48 83 EC 28 39 0D ?? ?? ?? ?? 0F 84 ?? ?? ?? ?? 48 89 5C 24 20 83 F9 FF 74 65 85 C9 74 2F 83 F9 01", &SafetyHookContext::rcx, 1, -1 },
        { L"KINGDOM HEARTS FINAL MIX.exe", "83 F9 FF 75 14 8B 05 ?? ?? ?? ?? 89 05", &SafetyHookContext::rcx, 1, -1 },
        { L"KINGDOM HEARTS II FINAL MIX.exe", "48 89 5C 24 08 57 48 83 EC 20 8D 79 01 8B D9 8B CF E8", &SafetyHookContext::rcx, 1, 0 },
        { L"KINGDOM HEARTS Birth by Sleep FINAL MIX.exe", "41 83 FA 02 75 1D E8", &SafetyHookContext::r10, 1, 2 },
        { L"KINGDOM HEARTS Dream Drop Distance.exe", "80 FA 05 75 18 E8", &SafetyHookContext::rdx, 2, 5 },
    } };

    constexpr wchar_t gameWithSeparateHalfRate[] = L"KINGDOM HEARTS Re_Chain of Memories.exe";
    constexpr char useHalfRatePattern[] = "48 83 EC 28 B9 02 00 00 00 C7 05 ?? ?? ?? ?? 01 00 00 00 C7 05 ?? ?? ?? ?? 01 00 00 00 E8";
    constexpr char usePlayerRatePattern[] = "48 83 EC 28 83 3D ?? ?? ?? ?? 00 74 10 B8 01 00 00 00";

    FrameRateGetter frameRate = nullptr;
    const Choice* choice = nullptr;
    SafetyHookMid hook;
    SafetyHookInline halfRateHook;

    void Choose(SafetyHookContext& context)
    {
        auto& mode = context.*(choice->mode);
        if (static_cast<std::uint8_t>(mode) == choice->halfRate && frameRate() != halfRateSetting)
            mode = static_cast<std::uint32_t>(choice->playerRate);
    }

    void Install()
    {
        const auto known = std::ranges::find_if(choices, [](const Choice& entry) { return Host::IsRunning(entry.game); });
        if (known == choices.end())
            return;
        choice = std::to_address(known);
        frameRate = reinterpret_cast<FrameRateGetter>(Host::FindOnly("Frame rate setting", frameRatePattern));
        const auto site = Host::FindOnly("Cutscene frame rate", choice->pattern);
        if (!frameRate || !site)
            return;
        hook = safetyhook::create_mid(site, Choose);
        logFile->info("Cutscene frame rate hook: {}", static_cast<bool>(hook));
        if (!Host::IsRunning(gameWithSeparateHalfRate))
            return;
        const auto useHalfRate = Host::FindOnly("Half frame rate", useHalfRatePattern);
        const auto usePlayerRate = Host::FindOnly("Player frame rate", usePlayerRatePattern);
        if (useHalfRate && usePlayerRate)
            halfRateHook = safetyhook::create_inline(useHalfRate, usePlayerRate);
    }
}

namespace Intro
{
    struct LogoPatch
    {
        const wchar_t* game;
        const char* pattern;
        std::size_t offset;
        std::string_view replacement;
    };

    constexpr std::string_view shortJump = "\xEB";
    constexpr std::string_view plainTitleAnimation = "\xFD";
    constexpr std::string_view alwaysTitleState = "\x90\x90\x90\x90\x90";

    constexpr std::array<LogoPatch, 6> logoPatches{ {
        { L"KINGDOM HEARTS II FINAL MIX.exe", "84 C0 74 ?? 41 8D 7C 24 F4", 8, plainTitleAnimation },
        { L"KINGDOM HEARTS II FINAL MIX.exe", "84 C0 74 ?? 41 8D 7F F4 E8", 7, plainTitleAnimation },
        { L"KINGDOM HEARTS Re_Chain of Memories.exe",
          "80 BB DC 00 00 00 00 48 89 7C 24 30 48 8D BB ?? ?? ?? ?? 75", 19, shortJump },
        { L"KINGDOM HEARTS Birth by Sleep FINAL MIX.exe",
          "85 C9 48 8B CB 75 15 48 8D 15 ?? ?? ?? ?? E8 ?? ?? ?? ?? 40 88 BB BC 00 00 00", 5, shortJump },
        { L"KINGDOM HEARTS Dream Drop Distance.exe", "BB 05 00 00 00 66 41 0F 44 DC 66 89 9F 58 01 00 00", 5, alwaysTitleState },
        { L"KINGDOM HEARTS Dream Drop Distance.exe", "41 3B C4 77 ?? 44 88 A7 5F 01 00 00", 3, shortJump },
    } };

    namespace FinalMix
    {
        constexpr wchar_t game[] = L"KINGDOM HEARTS FINAL MIX.exe";
        constexpr char firstLogoPattern[] =
            "48 8D 0D ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 80 00 00 00 E8 ?? ?? ?? ?? B9 0A 00 00 00 E8 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 04 00 00 00";
        constexpr std::size_t loadLogoOffset = 17;
        constexpr std::size_t nextStateOffset = 38;
        constexpr std::uint8_t titleState = 0x17;

        void Skip()
        {
            if (const auto site = Host::FindOnly("Intro", firstLogoPattern))
            {
                Memory::PatchBytes(site + loadLogoOffset, "\x90\x90\x90\x90\x90", 5);
                Memory::Write(site + nextStateOffset, titleState);
            }
        }
    }

    void Install()
    {
        if (Host::IsRunning(FinalMix::game))
            return FinalMix::Skip();
        int applied = 0;
        for (const auto& logo : logoPatches)
        {
            if (!Host::IsRunning(logo.game))
                continue;
            const auto found = Host::FindInCode(logo.pattern);
            if (found.size() != 1)
                continue;
            Memory::PatchBytes(found.front() + logo.offset, logo.replacement.data(), static_cast<unsigned int>(logo.replacement.size()));
            ++applied;
        }
        if (applied)
            logFile->info("Intro: {} logo patches applied", applied);
        else
            logFile->error("Intro: logo code not found, feature disabled");
    }
}

namespace KeybladeMasters
{
    constexpr wchar_t fileName[] = L"Keyblade Masters Ultrawide - KH 1.5+2.5.asi";

    bool IsFound(const std::filesystem::path& folder)
    {
        return GetFileAttributesW((folder / fileName).c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    bool IsLoaded(const std::filesystem::path& folder)
    {
        return GetModuleHandleW((folder / fileName).c_str()) != nullptr;
    }

    bool SwitchOff(const std::filesystem::path& folder)
    {
        const auto file = folder / fileName;
        auto disabled = file;
        disabled += L".off";
        return MoveFileExW(file.c_str(), disabled.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
    }

    bool OwnsThisRun(const std::filesystem::path& folder, bool replace)
    {
        if (!IsFound(folder))
            return false;
        const bool loaded = IsLoaded(folder);
        if (!replace)
            logFile->warn("Keyblade Masters Ultrawide is installed and ReplaceKeybladeMasters is false: this mod stays off");
        else if (!SwitchOff(folder))
            logFile->error("Keyblade Masters Ultrawide could not be switched off (error {}): remove its .asi file, this mod stays off", GetLastError());
        else if (loaded)
            logFile->warn("Keyblade Masters Ultrawide is switched off from the next start, this mod stays off until then");
        else
        {
            logFile->info("Keyblade Masters Ultrawide is switched off");
            return false;
        }
        return true;
    }
}

namespace Startup
{
    void ReadSettings()
    {
        inipp::Ini<char> ini;
        std::ifstream file(modFolder / FIX_NAME ".ini");
        if (!file)
        {
            logFile->warn("INI not found, using defaults");
            return;
        }
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        constexpr int useGameSize = 1;
        if (settings.width == useGameSize)
            settings.width = settings.height = 0;
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.removeBars);
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["FrameRate"], "SmoothCutscenes", settings.smoothCutscenes);
        inipp::get_value(ini.sections["FrameRate"], "SteadyFrames", settings.steadyFrames);
        inipp::get_value(ini.sections["HUD"], "Enabled", settings.adjustHud);
        inipp::get_value(ini.sections["Compatibility"], "ReplaceKeybladeMasters", settings.replaceKeybladeMasters);
        inipp::get_value(ini.sections["View"], "FOV", settings.fieldOfView);
        settings.fieldOfView = std::clamp(settings.fieldOfView, View::smallestMultiplier, View::largestMultiplier);
        inipp::get_value(ini.sections["View"], "NarrowScreenZoom", settings.narrowScreenZoom);
        settings.narrowScreenZoom = std::clamp(settings.narrowScreenZoom, 0.0f, 1.0f);
        int layout = static_cast<int>(settings.layout);
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        const auto wanted = static_cast<HudLayout>(layout);
        const bool isKnown = wanted == HudLayout::Centered || wanted == HudLayout::Edges;
        settings.layout = isKnown ? wanted : HudLayout::CenteredOnUltrawide;
        if (!settings.removeBars)
            settings.layout = HudLayout::Centered;
        logFile->info("AspectRatio {} FOV {} HUD {} Layout {}", settings.removeBars, settings.fieldOfView, settings.adjustHud, layout);
    }

    void RunInLauncher()
    {
        logFile = std::make_shared<spdlog::logger>(FIX_NAME);
        ReadSettings();
        KeybladeMasters::OwnsThisRun(modFolder, settings.replaceKeybladeMasters);
    }

    void RunInGame()
    {
        logFile = std::make_shared<spdlog::logger>(FIX_NAME,
            std::make_shared<spdlog::sinks::basic_file_sink_mt>((modFolder / FIX_NAME ".log").string(), true));
        logFile->flush_on(spdlog::level::info);
        logFile->info("{} {}.{}.{} in {}", FIX_NAME, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH,
            Host::PathOf(nullptr).filename().string());
        ReadSettings();
        if (KeybladeMasters::OwnsThisRun(modFolder, settings.replaceKeybladeMasters))
            return;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        Window::Install();
        if (settings.removeBars)
            BlackBars::Install();
        View::Install();
        Culling::Install();
        FrameHandoff::Install();
        if (settings.steadyFrames)
            SteadyFrames::Install();
        if (settings.smoothCutscenes)
            SmoothCutscenes::Install();
        if (settings.adjustHud)
            Hud::Install();
        if (settings.skipIntro)
            Intro::Install();
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        modFolder = Host::PathOf(module).parent_path();
        if (Host::IsSupportedGame())
            Startup::RunInGame();
        else
            Startup::RunInLauncher();
    }
    return TRUE;
}
