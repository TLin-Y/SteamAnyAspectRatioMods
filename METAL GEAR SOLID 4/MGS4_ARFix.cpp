#include "stdafx.h"
#include "helper.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float designAspect = 16.0f / 9.0f;
    constexpr wchar_t gameExecutable[] = L"mgs4.exe";

    enum class HudLayout { Centered = 0, Edges = 1, CenteredOnUltrawide = 2 };

    struct Settings
    {
        bool removeBars = true;
        bool adjustHud = true;
        bool skipIntro = true;
        int width = 0;
        int height = 0;
        float fieldOfView = 1.0f;
        HudLayout layout = HudLayout::CenteredOnUltrawide;
        int shadowResolution = 0;
        bool blurMotion = true;
        int anisotropicFiltering = 16;
    };

    Settings settings;
    std::shared_ptr<spdlog::logger> logFile;
    std::filesystem::path modFolder;
}

namespace Host
{
    std::uint8_t* Base()
    {
        return reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    }

    std::filesystem::path PathOf(HMODULE module)
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        return path;
    }

    using Range = std::pair<std::uint8_t*, std::uint8_t*>;

    std::span<const IMAGE_SECTION_HEADER> Sections()
    {
        const auto base = Base();
        const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(
            base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        return { IMAGE_FIRST_SECTION(headers), headers->FileHeader.NumberOfSections };
    }

    Range Code()
    {
        const auto& text = Sections().front();
        return { Base() + text.VirtualAddress, Base() + text.VirtualAddress + text.Misc.VirtualSize };
    }

    Range Data()
    {
        const auto isData = [](const IMAGE_SECTION_HEADER& section)
            { return std::strncmp(reinterpret_cast<const char*>(section.Name), ".data", IMAGE_SIZEOF_SHORT_NAME) == 0; };
        const auto sections = Sections();
        const auto data = std::find_if(sections.begin(), sections.end(), isData);
        if (data == sections.end())
            return {};
        return { Base() + data->VirtualAddress, Base() + data->VirtualAddress + std::min(data->Misc.VirtualSize, data->SizeOfRawData) };
    }

    bool IsCode(const void* address)
    {
        const auto [start, end] = Code();
        return address >= start && address < end;
    }

    std::vector<std::uint8_t*> Find(std::uint8_t* start, std::uint8_t* end, const char* text)
    {
        const auto pattern = Memory::PatternToBytes(text);
        const auto matches = [](std::uint8_t actual, int expected) { return expected < 0 || actual == expected; };
        std::vector<std::uint8_t*> found;
        for (auto at = start; (at = std::search(at, end, pattern.begin(), pattern.end(), matches)) != end; ++at)
            found.push_back(at);
        return found;
    }

    std::uint8_t* FindOnly(const char* feature, const char* pattern)
    {
        const auto [start, end] = Code();
        const auto found = Find(start, end, pattern);
        if (found.size() != 1)
        {
            logFile->error("{}: {} matches", feature, found.size());
            return nullptr;
        }
        logFile->info("{}: game+0x{:X}", feature, found.front() - Base());
        return found.front();
    }

    Range FunctionAround(std::uint8_t* address)
    {
        DWORD64 imageBase = 0;
        const auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &imageBase, nullptr);
        if (!entry)
            return {};
        const auto image = reinterpret_cast<std::uint8_t*>(imageBase);
        return { image + entry->BeginAddress, image + entry->EndAddress };
    }

    template <typename T>
    T* Target(std::uint8_t* displacement)
    {
        return reinterpret_cast<T*>(Memory::GetRelativeAddr(displacement));
    }
}

namespace Screen
{
    enum DisplayMode : std::uint16_t { Fullscreen = 0, Borderless = 1, Windowed = 2 };

    struct Display
    {
        std::uint16_t mode;
        std::uint16_t flags;
        int monitor;
        int windowWidth, windowHeight;
        int savedWidth, savedHeight;
        int boxWidth, boxHeight, boxLeft, boxTop;
        int renderWidth, renderHeight;
    };

    constexpr char fitPattern[] =
        "0F B7 05 ?? ?? ?? ?? 4C 8D 45 ?? 8B 0D ?? ?? ?? ?? 48 8D 55 ?? 66 85 C0 75 ?? 66 0F 6E 1D";
    constexpr std::size_t fitDisplayOffset = 3;
    constexpr char changeModePattern[] = "66 83 3D ?? ?? ?? ?? 01 41 8B F9 8B 9C 24";
    constexpr char monitorSizeCallPattern[] = "4C 8D 05 ?? ?? ?? ?? 8B CD 48 8D 15 ?? ?? ?? ?? E8";
    constexpr std::size_t monitorSizeCallOffset = 17;
    constexpr float ratioTolerance = 1.001f;

    Display* display = nullptr;
    SafetyHookInline fitHook, changeModeHook, monitorSizeHook;
    bool isChangingMode = false;
    constexpr int useGameSize = 1;

    float Aspect()
    {
        if (!display || display->renderWidth < 1 || display->renderHeight < 1)
            return designAspect;
        return static_cast<float>(display->renderWidth) / static_cast<float>(display->renderHeight);
    }

    float FitWidth()
    {
        const float aspect = Aspect();
        return aspect > designAspect * ratioTolerance ? designAspect / aspect : 1.0f;
    }

    float FitHeight()
    {
        const float aspect = Aspect();
        return aspect * ratioTolerance < designAspect ? aspect / designAspect : 1.0f;
    }

    bool KeepsGameWindow()
    {
        return settings.width == useGameSize;
    }

    void FillWindow()
    {
        if (display->windowWidth < 1 || display->windowHeight < 1)
            return;
        display->boxWidth = display->renderWidth = display->windowWidth;
        display->boxHeight = display->renderHeight = display->windowHeight;
        display->boxLeft = display->boxTop = 0;
        logFile->info("Window {}x{} filled", display->windowWidth, display->windowHeight);
    }

    void ReadMonitorSize(int monitor, int* width, int* height)
    {
        monitorSizeHook.unsafe_call<void>(monitor, width, height);
        if (KeepsGameWindow() || settings.width < 1 || settings.height < 1 || *width < 1 || *height < 1)
            return;
        const float scale = std::min({ 1.0f, static_cast<float>(*width) / static_cast<float>(settings.width),
            static_cast<float>(*height) / static_cast<float>(settings.height) });
        *width = static_cast<int>(std::lround(static_cast<float>(settings.width) * scale));
        *height = static_cast<int>(std::lround(static_cast<float>(settings.height) * scale));
    }

    void Fit()
    {
        if (!KeepsGameWindow())
            display->mode = Borderless;
        fitHook.unsafe_call<void>();
        FillWindow();
    }

    void ChangeMode(std::uint16_t mode, int monitor, std::uint8_t useSize, int width, int height)
    {
        isChangingMode = true;
        changeModeHook.unsafe_call<void>(KeepsGameWindow() ? mode : static_cast<std::uint16_t>(Borderless), monitor, useSize, width, height);
        isChangingMode = false;
        FillWindow();
    }

    void CenterOnMonitor(HWND window)
    {
        MONITORINFO monitor{ .cbSize = sizeof(monitor) };
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const auto& area = monitor.rcMonitor;
        SetWindowPos(window, nullptr, (area.left + area.right - display->windowWidth) / 2,
            (area.top + area.bottom - display->windowHeight) / 2, display->windowWidth, display->windowHeight,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    template <auto Send>
    LRESULT WINAPI CenterInsteadOfMaximize(HWND window, UINT message, WPARAM command, LPARAM data)
    {
        if (isChangingMode && message == WM_SYSCOMMAND && command == SC_MAXIMIZE)
        {
            CenterOnMonitor(window);
            return 0;
        }
        return Send(window, message, command, data);
    }

    void KeepWindowSize()
    {
        const auto game = GetModuleHandleW(nullptr);
        const bool isKept = Memory::HookIAT(game, "USER32.dll", reinterpret_cast<const void*>(&SendMessageA),
                reinterpret_cast<void*>(&CenterInsteadOfMaximize<&SendMessageA>))
            || Memory::HookIAT(game, "USER32.dll", reinterpret_cast<const void*>(&SendMessageW),
                reinterpret_cast<void*>(&CenterInsteadOfMaximize<&SendMessageW>));
        if (!isKept)
            logFile->error("Window size cannot be kept");
    }

    bool Install()
    {
        const auto fit = Host::FindOnly("Black bars", fitPattern);
        const auto changeMode = Host::FindOnly("Display mode", changeModePattern);
        const auto sizeCall = Host::FindOnly("Monitor size", monitorSizeCallPattern);
        if (!fit || !changeMode || !sizeCall)
            return false;
        display = Host::Target<Display>(fit + fitDisplayOffset);
        const auto monitorSize = Host::Target<std::uint8_t>(sizeCall + monitorSizeCallOffset);
        KeepWindowSize();
        monitorSizeHook = safetyhook::create_inline(monitorSize, ReadMonitorSize);
        changeModeHook = safetyhook::create_inline(Host::FunctionAround(changeMode).first, ChangeMode);
        fitHook = safetyhook::create_inline(Host::FunctionAround(fit).first, Fit);
        return monitorSizeHook && changeModeHook && fitHook;
    }
}

namespace View
{
    constexpr char projectionPattern[] = "F3 0F 5E F8 F3 0F 10 81 74 03 00 00";
    constexpr std::size_t projectionCount = 3;
    constexpr std::size_t searchLength = 0x160;
    constexpr std::size_t viewLeftOffset = 0x350;
    constexpr std::size_t viewTopOffset = 0x354;
    constexpr std::size_t viewWidthOffset = 0x360;
    constexpr std::size_t viewHeightOffset = 0x364;
    constexpr std::size_t orderOffset = 0x3A0;
    constexpr int menuMapOrder = 0x10;
    constexpr int menuModelOrder = 0x21;
    constexpr float sameShapeTolerance = 0.01f;
    constexpr int evenSides = 2;
    constexpr std::size_t maximumPanels = 64;

    std::array<SafetyHookMid, projectionCount> hooks;
    SafetyHookMid cameraHook;

    struct Panel
    {
        int left, top, right, bottom, width, height;
        bool operator==(const Panel&) const = default;
    };
    static_assert(sizeof(Panel) == viewHeightOffset + sizeof(int) - viewLeftOffset);

    struct MovedPanel
    {
        Panel from, to;
    };

    std::vector<MovedPanel> movedPanels;

    int Side(std::uintptr_t camera, std::size_t offset)
    {
        return *reinterpret_cast<const int*>(camera + offset);
    }

    int Fit(int position, int screen, float scale)
    {
        const float middle = static_cast<float>(screen) * 0.5f;
        return static_cast<int>(std::lround((middle + (static_cast<float>(position) - middle) * scale) * 0.5f)) * 2;
    }

    bool ShowsMenuModel(std::uintptr_t camera)
    {
        const auto& panel = *reinterpret_cast<const Panel*>(camera + viewLeftOffset);
        const bool coversScreen = panel.left <= 0 && panel.top <= 0 && panel.right > Screen::display->renderWidth - evenSides && panel.bottom > Screen::display->renderHeight - evenSides;
        return Side(camera, orderOffset) == menuModelOrder && !coversScreen;
    }

    void MoveMenuModel(SafetyHookContext& context)
    {
        if (!settings.adjustHud || !ShowsMenuModel(context.rcx))
            return;
        auto& panel = *reinterpret_cast<Panel*>(context.rcx + viewLeftOffset);
        const auto isAlreadyMoved = [&](const MovedPanel& moved) { return moved.to == panel; };
        if (std::any_of(movedPanels.begin(), movedPanels.end(), isAlreadyMoved))
            return;
        const Panel original = panel;
        const int screenWidth = Screen::display->renderWidth, screenHeight = Screen::display->renderHeight;
        panel.left = Fit(original.left, screenWidth, Screen::FitWidth());
        panel.right = Fit(original.right, screenWidth, Screen::FitWidth());
        panel.top = Fit(original.top, screenHeight, Screen::FitHeight());
        panel.bottom = Fit(original.bottom, screenHeight, Screen::FitHeight());
        panel.width = panel.right - panel.left;
        panel.height = panel.bottom - panel.top;
        if (movedPanels.size() >= maximumPanels)
            movedPanels.erase(movedPanels.begin());
        movedPanels.push_back({ original, panel });
    }

    void ScaleZoom(SafetyHookContext& context)
    {
        const auto side = [&](std::size_t offset) { return Side(context.rsi, offset); };
        if (ShowsMenuModel(context.rsi))
            return;
        if (settings.adjustHud && side(orderOffset) == menuMapOrder)
        {
            context.xmm3.f32[0] *= Screen::FitWidth();
            return;
        }
        const bool isPanel = side(viewLeftOffset) != 0 || side(viewTopOffset) != 0;
        if (isPanel)
        {
            if (settings.adjustHud)
                context.xmm3.f32[0] *= Screen::FitWidth() / Screen::FitHeight();
            return;
        }
        const float aspect = static_cast<float>(side(viewWidthOffset)) / static_cast<float>(std::max(1, side(viewHeightOffset)));
        if (std::abs(aspect / Screen::Aspect() - 1.0f) < sameShapeTolerance)
            context.xmm1.f32[0] *= Screen::FitWidth() / settings.fieldOfView;
    }

    void Install()
    {
        const auto start = Host::FindOnly("Camera", projectionPattern);
        if (!start)
            return;
        std::vector<std::uint8_t*> calls;
        for (const auto call : Host::Find(start, start + searchLength, "E8"))
            if (Host::IsCode(Memory::GetRelativeAddr(call + 1)))
                calls.push_back(call);
        const auto sameTarget = [&](std::uint8_t* call)
            { return Memory::GetRelativeAddr(call + 1) == Memory::GetRelativeAddr(calls.front() + 1); };
        if (calls.size() < projectionCount || !std::all_of(calls.begin(), calls.begin() + projectionCount, sameTarget))
        {
            logFile->error("Camera: projection calls not recognised");
            return;
        }
        cameraHook = safetyhook::create_mid(Host::FunctionAround(start).first, MoveMenuModel);
        for (std::size_t index = 0; index < projectionCount; ++index)
            hooks[index] = safetyhook::create_mid(calls[index], ScaleZoom);
    }
}

namespace Hud
{
    struct Painter
    {
        float sent[4][4];
        float transform[4][4];
        float canvasScale[4];
        float canvasOffset[4];
        float unused[3][4];
        float vertexScale[4];
        std::uint8_t state[0x50];
        std::uintptr_t texture;
        std::uint32_t textureState;
        int drawsOffScreen;
        std::uint8_t resources[0x48];
        int layer;
    };
    static_assert(offsetof(Painter, canvasScale) == 0x80);
    static_assert(offsetof(Painter, vertexScale) == 0xD0);
    static_assert(offsetof(Painter, texture) == 0x130);
    static_assert(offsetof(Painter, drawsOffScreen) == 0x13C);
    static_assert(offsetof(Painter, layer) == 0x188);

    constexpr float wholeSide = 0.99f;

    struct Bounds
    {
        float left = 1e9f, bottom = 1e9f, right = -1e9f, top = -1e9f;
        bool IsEmpty() const { return left > right; }
        float Width() const { return right - left; }
        bool CoverScreen() const { return left <= -wholeSide && right >= wholeSide && bottom <= -wholeSide && top >= wholeSide; }
        float VisibleArea() const
        {
            const float width = std::min(right, 1.0f) - std::max(left, -1.0f);
            const float height = std::min(top, 1.0f) - std::max(bottom, -1.0f);
            return std::max(width, 0.0f) * std::max(height, 0.0f);
        }
        void Add(float x, float y)
        {
            left = std::min(left, x);
            right = std::max(right, x);
            bottom = std::min(bottom, y);
            top = std::max(top, y);
        }
        void Add(const Bounds& other)
        {
            if (other.IsEmpty())
                return;
            Add(other.left, other.bottom);
            Add(other.right, other.top);
        }
    };

    struct Tiles
    {
        std::uintptr_t texture;
        bool isMesh;
        Bounds bounds;
        float area;
        bool coverScreen;
    };

    struct KnownElement
    {
        std::pair<float, float> shift;
        std::vector<Tiles> tiles;
        Bounds art;
    };

    struct Placement
    {
        float scaleX = 1.0f, scaleY = 1.0f, shiftX = 0.0f, shiftY = 0.0f;
        bool operator==(const Placement&) const = default;
    };

    using Packet = std::uint8_t;
    using Handler = Packet* (*)(Packet*);

    constexpr char interpreterPattern[] = "0F B6 03 3C 25 77 ?? 49 8B 14 C4 48 8B CB FF D2";
    constexpr char handlerTablePattern[] = "B9 01 00 00 00 4C 8D 25";
    constexpr std::size_t handlerTableOffset = 8;
    constexpr char elementPattern[] = "48 8B 5B 50 85 FF B9 01 00 00 00 0F 44 F9 48 85 DB";
    constexpr char sendPattern[] =
        "B9 0C 00 00 00 F3 0F 10 1D ?? ?? ?? ?? F3 0F 10 15 ?? ?? ?? ?? F3 0F 10 0D";
    constexpr std::size_t sentMatrixOffset = 25;
    constexpr std::size_t handlerCount = 38;
    constexpr int shapeKinds = 9;
    constexpr int quadKind = 3;
    constexpr int pictureKind = 5;
    constexpr int meshKind = 9;
    constexpr float screenCopyTolerance = 0.02f;
    constexpr std::uint32_t opaqueWhite = 0xFFFFFFFF;
    constexpr int gameplayLayer = 2;
    constexpr int clipKind = 10;
    constexpr int canvasKind = 11;
    constexpr std::size_t clipPacketSize = 16;
    constexpr std::size_t picturePacketSize = 32;
    constexpr int sceneLayer = 3;
    constexpr float canvasWidth = 1280.0f;
    constexpr float canvasHeight = 720.0f;
    constexpr float canvasTolerance = 0.005f;
    constexpr float halfOfScreen = 2.0f;
    constexpr float largeElement = 1.0f;
    constexpr float edgeZone = 0.5f;
    constexpr float sideColumn = 0.85f;
    constexpr float clipTolerance = 6.0f;
    constexpr int maximumVertices = 4096;
    constexpr std::size_t maximumElements = 4096;

    Painter* painter = nullptr;
    void (*sendTransform)() = nullptr;
    std::array<Handler, handlerCount> gameHandlers;
    alignas(16) std::array<Packet, clipPacketSize> clip{};
    SafetyHookMid sendHook, elementHook;
    Placement placement;
    std::uintptr_t element = 0;
    int elementLayer = 0;
    Bounds elementBounds;
    std::vector<Tiles> elementTiles;
    Bounds elementArt, knownArt;
    bool isElementScaled = true;
    std::pair<float, float> elementShift;
    std::unordered_map<std::uintptr_t, KnownElement> knownElements;

    struct EdgeWindow
    {
        std::uintptr_t element;
        Bounds bounds;
        std::pair<float, float> shift;
        ULONGLONG seen;
    };

    constexpr ULONGLONG windowMemory = 200;
    std::vector<EdgeWindow> edgeWindows;

    bool IsNear(float value, float expected)
    {
        return std::abs(value - expected) < canvasTolerance;
    }

    bool DrawsHud()
    {
        const float scaleX = painter->canvasScale[0], scaleY = painter->canvasScale[1];
        return !painter->drawsOffScreen && scaleX > 0.0f && scaleY < 0.0f && IsNear(-scaleY / scaleX / designAspect, 1.0f)
            && IsNear(painter->canvasOffset[0], -1.0f) && IsNear(painter->canvasOffset[1], 1.0f);
    }

    template <typename T>
    T Read(const Packet* packet, std::size_t offset)
    {
        T value;
        std::memcpy(&value, packet + offset, sizeof(value));
        return value;
    }

    void AddVertex(Bounds& bounds, int vertexX, int vertexY)
    {
        const float x = static_cast<float>(static_cast<std::int16_t>(vertexX)) * painter->vertexScale[0];
        const float y = static_cast<float>(static_cast<std::int16_t>(vertexY)) * painter->vertexScale[1];
        const auto& matrix = painter->transform;
        bounds.Add((x * matrix[0][0] + y * matrix[1][0] + matrix[3][0]) * painter->canvasScale[0] + painter->canvasOffset[0],
            (x * matrix[0][1] + y * matrix[1][1] + matrix[3][1]) * painter->canvasScale[1] + painter->canvasOffset[1]);
    }

    Bounds MeasureVertices(const Packet* packet, std::size_t first, std::size_t stride, int count)
    {
        Bounds bounds;
        for (int index = 0; index < count; ++index)
            AddVertex(bounds, Read<std::int16_t>(packet, first + index * stride), Read<std::int16_t>(packet, first + index * stride + 2));
        return bounds;
    }

    Bounds MeasureRectangle(const Packet* packet, std::size_t corner, std::size_t size)
    {
        Bounds bounds;
        const int x = Read<std::int16_t>(packet, corner), y = Read<std::int16_t>(packet, corner + 2);
        const int width = Read<std::int16_t>(packet, size), height = Read<std::int16_t>(packet, size + 2);
        for (const auto& [right, down] : { std::pair{ 0, 0 }, { width, 0 }, { 0, height }, { width, height } })
            AddVertex(bounds, x + right, y + down);
        return bounds;
    }

    template <int Kind>
    Bounds Measure(const Packet* packet)
    {
        if constexpr (Kind <= 3)
            return MeasureVertices(packet, 0x0C, 8, Kind + 1);
        else if constexpr (Kind == 4)
            return MeasureRectangle(packet, 0x0C, 0x10);
        else if constexpr (Kind == 5)
            return MeasureRectangle(packet, 0x10, 0x18);
        else if constexpr (Kind == 6)
            return MeasureVertices(packet, 0x14, 4, 4);
        else
            return MeasureVertices(packet, 0x20, 0x18, std::clamp(Read<int>(packet, 8), 0, maximumVertices));
    }

    bool ShowsScreenCopy(const Packet* packet)
    {
        const float width = static_cast<float>(Read<std::int16_t>(packet, 0x14) - Read<std::int16_t>(packet, 0x0C));
        const float height = static_cast<float>(Read<std::int16_t>(packet, 0x16) - Read<std::int16_t>(packet, 0x0E));
        return height > 0.0f && std::abs(width / height / Screen::Aspect() - 1.0f) < screenCopyTolerance;
    }

    bool ShowsMovie(const Packet* packet)
    {
        const bool isUpsideDown = Read<std::int16_t>(packet, 0x0E) > Read<std::int16_t>(packet, 0x16);
        return isUpsideDown && Measure<pictureKind>(packet).CoverScreen();
    }

    void Place(const Placement& wanted)
    {
        if (wanted == placement)
            return;
        placement = wanted;
        sendTransform();
    }

    const View::MovedPanel* FindMovedPanel(int left, int top, int right, int bottom)
    {
        const auto& panels = View::movedPanels;
        const auto found = std::find_if(panels.rbegin(), panels.rend(), [&](const View::MovedPanel& moved)
            {
                const auto& from = moved.from;
                return from.left == left && from.top == top && from.right == right && from.bottom == bottom;
            });
        return found == panels.rend() ? nullptr : &*found;
    }

    Packet* DrawMovedPicture(Packet* packet)
    {
        const auto moved = FindMovedPanel(Read<std::int16_t>(packet, 0x0C), Read<std::int16_t>(packet, 0x0E),
            Read<std::int16_t>(packet, 0x14), Read<std::int16_t>(packet, 0x16));
        if (!moved)
            return gameHandlers[pictureKind](packet);
        alignas(16) std::array<Packet, picturePacketSize> copy;
        std::memcpy(copy.data(), packet, copy.size());
        const auto write = [&](std::size_t offset, int value)
        {
            const auto side = static_cast<std::int16_t>(value);
            std::memcpy(copy.data() + offset, &side, sizeof(side));
        };
        write(0x0C, moved->to.left);
        write(0x0E, moved->to.top);
        write(0x14, moved->to.right);
        write(0x16, moved->to.bottom);
        return packet + (gameHandlers[pictureKind](copy.data()) - copy.data());
    }

    bool BelongsToBackground(const Bounds& bounds, bool isMesh)
    {
        auto tiles = std::find_if(elementTiles.begin(), elementTiles.end(),
            [&](const Tiles& known) { return known.texture == painter->texture && known.isMesh == isMesh; });
        if (tiles == elementTiles.end())
            tiles = elementTiles.insert(tiles, { painter->texture, isMesh, {}, 0.0f, false });
        tiles->bounds.Add(bounds);
        tiles->area += bounds.VisibleArea();
        return tiles->coverScreen;
    }

    bool IsAt(float side, float edge)
    {
        return std::abs(side - edge) < 1.0f - wholeSide;
    }

    bool FillsSide(const Bounds& bounds)
    {
        return IsAt(bounds.bottom, -1.0f) && IsAt(bounds.top, 1.0f) && (IsAt(bounds.left, -1.0f) || IsAt(bounds.right, 1.0f));
    }

    bool IsHorizontalBar(const Bounds& bounds)
    {
        return IsAt(bounds.left, -1.0f) && IsAt(bounds.right, 1.0f) && IsAt(bounds.bottom, -1.0f) != IsAt(bounds.top, 1.0f);
    }

    void ExtendBar(const Bounds& bounds, Placement& wanted)
    {
        const bool isTop = IsAt(bounds.top, 1.0f);
        const float edge = isTop ? 1.0f : -1.0f;
        const float inner = isTop ? bounds.bottom : bounds.top;
        wanted.scaleY = (edge - inner * Screen::FitHeight()) / (edge - inner);
        wanted.shiftY = edge * (1.0f - wanted.scaleY);
    }

    bool IsSideArt(const Bounds& bounds)
    {
        return FillsSide(bounds) && bounds.Width() > largeElement && bounds.Width() < 2.0f * wholeSide;
    }

    bool BelongsToSideArt(const Bounds& bounds)
    {
        return !knownArt.IsEmpty() && bounds.left > knownArt.left - screenCopyTolerance && bounds.right < knownArt.right + screenCopyTolerance;
    }

    Placement FillHeightFromSide()
    {
        Placement filled;
        filled.scaleX = Screen::FitWidth() / Screen::FitHeight();
        filled.shiftX = (knownArt.left + knownArt.right > 0.0f ? 1.0f : -1.0f) * (1.0f - filled.scaleX);
        return filled;
    }

    template <int Kind>
    Packet* DrawShape(Packet* packet)
    {
        if (Kind == pictureKind && painter->layer == sceneLayer && !DrawsHud())
        {
            Place(ShowsMovie(packet) ? Placement{ Screen::FitWidth(), Screen::FitHeight() } : Placement{});
            return DrawMovedPicture(packet);
        }
        Placement wanted;
        if (DrawsHud())
        {
            const Bounds bounds = Measure<Kind>(packet);
            isElementScaled &= std::abs(painter->transform[0][0] - 1.0f) > screenCopyTolerance;
            const bool isTile = (Kind == meshKind || Kind == pictureKind) && bounds.Width() < largeElement;
            const bool isEdgeFade = Kind == quadKind && FillsSide(bounds);
            const bool isStretched = isEdgeFade || (isTile && BelongsToBackground(bounds, Kind == meshKind));
            const bool isBackdrop = bounds.top >= 1.0f || bounds.bottom <= -1.0f;
            if (!isBackdrop)
                elementBounds.Add(bounds);
            const bool isPicture = Kind == pictureKind && Read<std::uint32_t>(packet, 8) == opaqueWhite
                && !ShowsScreenCopy(packet);
            if (!isStretched && (isPicture || bounds.left > -wholeSide || bounds.right < wholeSide))
            {
                wanted.scaleX = Screen::FitWidth();
                wanted.shiftX = elementShift.first;
            }
            if (!isStretched && (isPicture || bounds.bottom > -wholeSide || bounds.top < wholeSide))
            {
                wanted.scaleY = Screen::FitHeight();
                wanted.shiftY = elementShift.second;
            }
            if (Kind == pictureKind && IsSideArt(bounds))
                elementArt = bounds;
            if (Kind == quadKind && IsHorizontalBar(bounds))
                ExtendBar(bounds, wanted);
            if (BelongsToSideArt(bounds))
                wanted = FillHeightFromSide();
        }
        Place(wanted);
        return gameHandlers[Kind](packet);
    }

    bool ShowsPartOfHud(const std::uint16_t* sides)
    {
        const float pixelsX = static_cast<float>(Screen::display->renderWidth) / canvasWidth;
        const float pixelsY = static_cast<float>(Screen::display->renderHeight) / canvasHeight;
        const float left = (-1.0f - painter->canvasOffset[0]) / painter->canvasScale[0];
        const float top = (1.0f - painter->canvasOffset[1]) / painter->canvasScale[1];
        const float width = 2.0f / painter->canvasScale[0], height = -2.0f / painter->canvasScale[1];
        const auto matches = [](std::uint16_t pixels, float expected)
            { return std::abs(static_cast<float>(pixels) - expected) <= clipTolerance; };
        return !painter->drawsOffScreen && matches(sides[0], left * pixelsX) && matches(sides[1], top * pixelsY)
            && matches(sides[2], width * pixelsX) && matches(sides[3], height * pixelsY);
    }

    void FitSide(std::uint16_t& start, std::uint16_t& length, int screen, float fit)
    {
        const float middle = static_cast<float>(screen) * 0.5f;
        start = static_cast<std::uint16_t>(std::lround(middle + (static_cast<float>(start) - middle) * fit));
        length = static_cast<std::uint16_t>(std::lround(static_cast<float>(length) * fit));
    }

    Packet* SetClip(Packet* packet)
    {
        std::memcpy(clip.data(), packet, clip.size());
        auto* sides = reinterpret_cast<std::uint16_t*>(clip.data() + 8);
        const auto& panels = View::movedPanels;
        const auto moved = std::find_if(panels.rbegin(), panels.rend(), [&](const View::MovedPanel& panel)
            { return panel.from.width == sides[2] && panel.from.height == sides[3]; });
        if (painter->layer == sceneLayer && moved != panels.rend())
        {
            sides[2] = static_cast<std::uint16_t>(moved->to.width);
            sides[3] = static_cast<std::uint16_t>(moved->to.height);
        }
        return packet + (gameHandlers[clipKind](clip.data()) - clip.data());
    }

    Packet* SetCanvas(Packet* packet)
    {
        const auto next = gameHandlers[canvasKind](packet);
        auto fitted = clip;
        auto* sides = reinterpret_cast<std::uint16_t*>(fitted.data() + 8);
        if (painter->layer <= gameplayLayer && !DrawsHud() && ShowsPartOfHud(sides))
        {
            FitSide(sides[0], sides[2], Screen::display->renderWidth, Screen::FitWidth());
            FitSide(sides[1], sides[3], Screen::display->renderHeight, Screen::FitHeight());
            gameHandlers[clipKind](fitted.data());
        }
        return next;
    }

    void PlaceTransform(SafetyHookContext&)
    {
        if (placement == Placement{})
            return;
        for (auto& row : painter->sent)
        {
            row[0] *= placement.scaleX;
            row[1] *= placement.scaleY;
        }
        painter->sent[3][0] += placement.shiftX;
        painter->sent[3][1] += placement.shiftY;
    }

    float EdgeShift(float low, float high, float fit, bool isInCorner)
    {
        const float room = 1.0f - fit;
        const bool isLow = low < -edgeZone, isHigh = high > edgeZone;
        if (isLow && isHigh)
            return 0.0f;
        if (isInCorner && (isLow || isHigh))
            return isLow ? -room : room;
        return high - low < largeElement ? std::clamp((low + high) * 0.5f, -1.0f, 1.0f) * room : 0.0f;
    }

    const EdgeWindow* WindowAround(const Bounds& bounds)
    {
        const auto window = std::find_if(edgeWindows.begin(), edgeWindows.end(), [&](const EdgeWindow& other)
            {
                return other.element != element && other.bounds.left - screenCopyTolerance < bounds.left
                    && other.bounds.right + screenCopyTolerance > bounds.right && other.bounds.bottom < bounds.top && other.bounds.top > bounds.bottom;
            });
        return window == edgeWindows.end() ? nullptr : &*window;
    }

    void RememberWindow(const std::pair<float, float>& shift, bool isWindow)
    {
        const auto now = GetTickCount64();
        std::erase_if(edgeWindows, [&](const EdgeWindow& window) { return window.element == element || now - window.seen > windowMemory; });
        if (isWindow && shift != std::pair<float, float>{})
            edgeWindows.push_back({ element, elementBounds, shift, now });
    }

    void RememberElement()
    {
        if (!element)
            return;
        if (knownElements.size() > maximumElements)
            knownElements.clear();
        auto& known = knownElements[element];
        for (auto& [texture, isMesh, bounds, area, coverScreen] : elementTiles)
        {
            coverScreen = (isMesh || area >= halfOfScreen) && bounds.CoverScreen();
            bounds = {};
            area = 0.0f;
        }
        if (!elementTiles.empty())
            std::swap(known.tiles, elementTiles);
        known.art = elementArt;
        if (elementBounds.IsEmpty())
            return;
        const auto& [left, bottom, right, top] = elementBounds;
        const bool isWorldLabel = isElementScaled;
        const bool touchesSide = !isWorldLabel && (left < -sideColumn || right > sideColumn);
        const bool touchesTopOrBottom = !isWorldLabel && (bottom < -edgeZone || top > edgeZone);
        const bool isWide = elementBounds.Width() >= 2.0f * wholeSide;
        known.shift = {};
        if (elementLayer == gameplayLayer)
        {
            if (settings.layout == HudLayout::Edges && !isWide && !isWorldLabel)
                known.shift.first = EdgeShift(left, right, Screen::FitWidth(), touchesTopOrBottom);
            if (settings.layout != HudLayout::Centered)
                known.shift.second = EdgeShift(bottom, top, Screen::FitHeight(), touchesSide);
            const auto window = isWorldLabel ? nullptr : WindowAround(elementBounds);
            if (window)
                known.shift = window->shift;
            RememberWindow(known.shift, touchesSide && !window);
        }
    }

    void BeginElement(SafetyHookContext& context)
    {
        RememberElement();
        element = context.rbx;
        elementLayer = painter->layer;
        elementBounds = {};
        elementArt = {};
        isElementScaled = true;
        const auto known = knownElements.find(element);
        const bool isKnown = known != knownElements.end();
        knownArt = isKnown ? known->second.art : Bounds{};
        elementShift = isKnown ? known->second.shift : std::pair<float, float>{};
        elementTiles.clear();
        if (isKnown)
            elementTiles = known->second.tiles;
        placement = {};
    }

    template <int... Index>
    void ReplaceHandlers(Handler* table, std::integer_sequence<int, Index...>)
    {
        DWORD protection;
        VirtualProtect(table, sizeof(gameHandlers), PAGE_READWRITE, &protection);
        std::copy_n(table, handlerCount, gameHandlers.begin());
        ((table[Index + 1] = DrawShape<Index + 1>), ...);
        table[clipKind] = SetClip;
        table[canvasKind] = SetCanvas;
        VirtualProtect(table, sizeof(gameHandlers), protection, &protection);
    }

    void Install()
    {
        const auto interpreter = Host::FindOnly("HUD interpreter", interpreterPattern);
        const auto elementStart = Host::FindOnly("HUD element", elementPattern);
        const auto send = Host::FindOnly("HUD transform", sendPattern);
        if (!interpreter || !elementStart || !send)
            return;
        const auto table = Host::Find(Host::FunctionAround(interpreter).first, interpreter, handlerTablePattern);
        const auto handlers = table.size() == 1 ? Host::Target<Handler>(table.front() + handlerTableOffset) : nullptr;
        if (!handlers || !std::all_of(handlers, handlers + handlerCount, [](Handler handler) { return Host::IsCode(reinterpret_cast<const void*>(handler)); }))
        {
            logFile->error("HUD handlers not recognised");
            return;
        }
        painter = Host::Target<Painter>(send + sentMatrixOffset);
        sendTransform = reinterpret_cast<void (*)()>(Host::FunctionAround(send).first);
        sendHook = safetyhook::create_mid(send, PlaceTransform);
        elementHook = safetyhook::create_mid(elementStart, BeginElement);
        if (sendHook && elementHook)
            ReplaceHandlers(handlers, std::make_integer_sequence<int, shapeKinds>{});
    }
}

namespace Markers
{
    constexpr char divisionPattern[] = "F7 3D ?? ?? ?? ??";
    constexpr char scalePattern[] = "C1 E0 08";
    constexpr char renderSizePattern[] = "8B 0D ?? ?? ?? ?? 8B 05 ?? ?? ?? ?? 85 C9 74 ?? 85 C0 74";
    constexpr char conversionPattern[] = "F3 0F 2C ??";
    constexpr char narrowingPattern[] = "0F BF ??";
    constexpr std::size_t divisorOffset = 2;
    constexpr std::size_t nearby = 0x40;
    constexpr std::uint8_t registerOperand = 0xC0;
    constexpr std::uint8_t wideMove = 0x8B;
    constexpr std::uint8_t nothing = 0x90;
    constexpr float middle = 640.0f;
    constexpr int wholePixel = 1;
    constexpr int fixedPoint = 16;

    std::vector<SafetyHookMid> hooks;

    template <int Unit>
    void KeepOnTarget(SafetyHookContext& context)
    {
        const float fit = Screen::FitWidth();
        const int width = Screen::display->renderWidth;
        if (fit == 1.0f || width < 1)
            return;
        constexpr float centre = middle * Unit;
        const float position = static_cast<float>(static_cast<std::int32_t>(context.rax)) / static_cast<float>(width);
        const auto moved = static_cast<std::int32_t>(std::lround(centre + (position - centre) / fit));
        const std::int64_t dividend = static_cast<std::int64_t>(moved) * width;
        context.rax = static_cast<std::uint32_t>(dividend);
        context.rdx = static_cast<std::uint32_t>(dividend >> 32);
    }

    void KeepWholeNumber(std::uint8_t* move)
    {
        const std::array<char, 3> replacement{ static_cast<char>(wideMove), static_cast<char>(move[2]), static_cast<char>(nothing) };
        Memory::PatchBytes(move, replacement.data(), static_cast<unsigned int>(replacement.size()));
    }

    void Install()
    {
        const auto renderSize = Host::FindOnly("Render size", renderSizePattern);
        if (!renderSize)
            return;
        const auto renderWidth = Host::Target<const int>(renderSize + divisorOffset);
        const auto [start, end] = Host::Code();
        std::vector<std::uint8_t*> widthDivisions, heightDivisions;
        for (const auto division : Host::Find(start, end, divisionPattern))
        {
            const auto divisor = Host::Target<const int>(division + divisorOffset);
            if (divisor == renderWidth)
                widthDivisions.push_back(division);
            else if (divisor == renderWidth + 1)
                heightDivisions.push_back(division);
        }
        const auto isPosition = [&](const std::uint8_t* division)
        {
            return std::any_of(heightDivisions.begin(), heightDivisions.end(), [&](const std::uint8_t* height)
                { return std::abs(height - division) < static_cast<std::ptrdiff_t>(nearby); });
        };
        int widened = 0;
        for (const auto division : widthDivisions)
        {
            const auto conversions = Host::Find(division - nearby, division, conversionPattern);
            if (conversions.empty() || !isPosition(division) || Host::Find(division - nearby, division, scalePattern).empty())
                continue;
            const bool isFixedPoint = std::all_of(conversions.begin(), conversions.end(),
                [](const std::uint8_t* conversion) { return conversion[3] >= registerOperand; });
            hooks.push_back(safetyhook::create_mid(division, isFixedPoint ? KeepOnTarget<fixedPoint> : KeepOnTarget<wholePixel>));
        }
        for (auto* divisions : { &widthDivisions, &heightDivisions })
            for (const auto division : *divisions)
            {
                const auto conversions = Host::Find(division - nearby, division, conversionPattern);
                if (conversions.empty())
                    continue;
                for (const auto move : Host::Find(conversions.front(), division, narrowingPattern))
                    if (move[2] >= registerOperand)
                    {
                        KeepWholeNumber(move);
                        ++widened;
                    }
            }
        logFile->info("Markers: {} positions, {} widened", hooks.size(), widened);
    }
}

namespace StatusIcons
{
    constexpr std::uint32_t savingIcon = 1;
    constexpr char drawIconPattern[] = "48 83 EC 18 F3 0F 10 0D ?? ?? ?? ?? 0F 57 ED F3 0F 10 64 24 48";
    constexpr std::size_t centreYOffset = 0x28;
    constexpr std::size_t widthOffset = 0x30;
    constexpr std::size_t heightOffset = 0x38;

    SafetyHookMid drawIconHook;

    float KeepNearEdge(float position, float fit)
    {
        return position > 0.5f ? 1.0f - (1.0f - position) * fit : position * fit;
    }

    float KeepInMiddle(float position, float fit)
    {
        return 0.5f + (position - 0.5f) * fit;
    }

    void KeepShape(SafetyHookContext& context)
    {
        const auto stack = [&](std::size_t offset) -> float& { return *reinterpret_cast<float*>(context.rsp + offset); };
        const bool followsHud = static_cast<std::uint32_t>(context.rcx) == savingIcon;
        const auto placeX = followsHud && settings.layout != HudLayout::Edges ? KeepInMiddle : KeepNearEdge;
        const auto placeY = followsHud && settings.layout == HudLayout::Centered ? KeepInMiddle : KeepNearEdge;
        context.xmm3.f32[0] = placeX(context.xmm3.f32[0], Screen::FitWidth());
        stack(centreYOffset) = placeY(stack(centreYOffset), Screen::FitHeight());
        stack(widthOffset) *= Screen::FitWidth();
        stack(heightOffset) *= Screen::FitHeight();
    }

    void Install()
    {
        if (const auto drawIcon = Host::FindOnly("Status icons", drawIconPattern))
            drawIconHook = safetyhook::create_mid(drawIcon, KeepShape);
    }
}

namespace Graphics
{
    constexpr char shadowSizePattern[] = "C7 45 A0 05 00 00 00 49 8B 55 08";
    constexpr char anisotropyPattern[] = "C7 45 98 03 00 00 00 8B 44 24 28 89 45 9C";

    constexpr char fastCameraPattern[] = "0F 97 C0 88 87 60 03 00 00";
    constexpr std::array<std::uint8_t, 3> neverFast{ 0x31, 0xC0, 0x90 };

    SafetyHookMid shadowSizeHook, anisotropyHook;

    void UseShadowSize(SafetyHookContext& context)
    {
        context.rax = static_cast<std::uint32_t>(settings.shadowResolution);
    }

    void UseAnisotropy(SafetyHookContext& context)
    {
        context.rdi = static_cast<std::uint32_t>(settings.anisotropicFiltering);
    }

    void Replace(int value, const char* feature, const char* pattern, SafetyHookMid& hook, safetyhook::MidHookFn function)
    {
        if (value <= 0)
            return;
        if (const auto address = Host::FindOnly(feature, pattern))
            hook = safetyhook::create_mid(address, function);
    }

    void Install()
    {
        Replace(settings.shadowResolution, "Shadow resolution", shadowSizePattern, shadowSizeHook, UseShadowSize);
        Replace(settings.anisotropicFiltering, "Anisotropic filtering", anisotropyPattern, anisotropyHook, UseAnisotropy);
        if (settings.blurMotion)
            return;
        if (const auto address = Host::FindOnly("Motion blur", fastCameraPattern))
            Memory::Write(address, neverFast);
    }
}

namespace Intro
{
    struct ScriptCommand
    {
        std::uint64_t name;
        std::uint8_t* function;
    };

    constexpr std::uint64_t startModeCommand = 0xC570B7;
    constexpr std::uint8_t startAtMainMenu = 2;
    constexpr std::array<std::uint8_t, 3> readFlag{ 0x0F, 0xB6, 0x05 };

    void Skip()
    {
        const auto [start, end] = Host::Data();
        const auto first = reinterpret_cast<const ScriptCommand*>(start);
        const auto last = first + (end - start) / sizeof(ScriptCommand);
        const auto command = std::find_if(first, last, [](const ScriptCommand& candidate)
            {
                return candidate.name == startModeCommand && Host::IsCode(candidate.function)
                    && std::equal(readFlag.begin(), readFlag.end(), candidate.function);
            });
        if (command == last)
        {
            logFile->error("Intro: start mode not found");
            return;
        }
        *Host::Target<std::uint8_t>(command->function + readFlag.size()) = startAtMainMenu;
        logFile->info("Intro: skipped");
    }
}

namespace Startup
{
    decltype(&GetSystemTimeAsFileTime) readSystemTime = nullptr;
    bool installed = false;

    void ReadSettings()
    {
        inipp::Ini<char> ini;
        if (std::ifstream file(modFolder / FIX_NAME ".ini"); file)
            ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.removeBars);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        inipp::get_value(ini.sections["View"], "FOV", settings.fieldOfView);
        inipp::get_value(ini.sections["HUD"], "Enabled", settings.adjustHud);
        int layout = static_cast<int>(settings.layout);
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        settings.layout = layout == 0 || layout == 1 ? static_cast<HudLayout>(layout) : HudLayout::CenteredOnUltrawide;
        settings.fieldOfView = std::clamp(settings.fieldOfView, 0.5f, 2.0f);
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["Graphics"], "ShadowResolution", settings.shadowResolution);
        settings.shadowResolution = std::min(settings.shadowResolution, 8192);
        inipp::get_value(ini.sections["Graphics"], "MotionBlur", settings.blurMotion);
        inipp::get_value(ini.sections["Graphics"], "AnisotropicFiltering", settings.anisotropicFiltering);
        settings.anisotropicFiltering = std::min(settings.anisotropicFiltering, 16);
        logFile->info("AspectRatio {} Resolution {}x{} FOV {} HUD {} Layout {} Skip {} Shadows {} MotionBlur {} Filtering {}", settings.removeBars,
            settings.width, settings.height, settings.fieldOfView, settings.adjustHud, layout, settings.skipIntro,
            settings.shadowResolution, settings.blurMotion, settings.anisotropicFiltering);
    }

    void InstallHooks()
    {
        installed = true;
        const auto started = GetTickCount64();
        if (!Screen::Install())
        {
            logFile->error("Unsupported game version");
            return;
        }
        View::Install();
        Graphics::Install();
        if (settings.skipIntro)
            Intro::Skip();
        if (settings.adjustHud)
        {
            Hud::Install();
            Markers::Install();
            StatusIcons::Install();
        }
        logFile->info("Installed in {} ms", GetTickCount64() - started);
    }

    void WINAPI ReadSystemTimeOnceUnpacked(FILETIME* time)
    {
        if (!installed && Host::IsCode(_ReturnAddress()))
            InstallHooks();
        readSystemTime(time);
    }

    bool IsUnpacked()
    {
        const auto [start, end] = Host::Code();
        return !Host::Find(start, end, Screen::fitPattern).empty();
    }

    void Run()
    {
        logFile = std::make_shared<spdlog::logger>(FIX_NAME,
            std::make_shared<spdlog::sinks::basic_file_sink_mt>((modFolder / FIX_NAME ".log").string(), true));
        logFile->flush_on(spdlog::level::info);
        logFile->info("{} {}.{}.{}", FIX_NAME, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        ReadSettings();
        if (!settings.removeBars)
            return;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (IsUnpacked())
            return InstallHooks();
        readSystemTime = reinterpret_cast<decltype(readSystemTime)>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemTimeAsFileTime"));
        if (!Memory::HookIAT(GetModuleHandleW(nullptr), "KERNEL32.dll", reinterpret_cast<const void*>(readSystemTime),
            reinterpret_cast<void*>(ReadSystemTimeOnceUnpacked)))
            logFile->error("Startup function not found");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        modFolder = Host::PathOf(module).parent_path();
        if (_wcsicmp(Host::PathOf(nullptr).filename().c_str(), gameExecutable) == 0)
            Startup::Run();
    }
    return TRUE;
}
