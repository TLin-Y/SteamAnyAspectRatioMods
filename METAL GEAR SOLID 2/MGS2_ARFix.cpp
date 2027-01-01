#include "stdafx.h"
#include "helper.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <d3d11.h>
#include <intrin.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float designAspect = 16.0f / 9.0f;
    constexpr wchar_t gameExecutable[] = L"METAL GEAR SOLID2.exe";

    enum class HudLayout { Centered = 0, Edges = 1, CenteredOnUltrawide = 2 };

    struct Settings
    {
        bool removeBars = true;
        bool adjustHud = true;
        bool skipIntro = true;
        bool removeWaits = true;
        bool blurMotion = true;
        int anisotropicFiltering = 16;
        int width = 0;
        int height = 0;
        float fieldOfView = 1.0f;
        HudLayout layout = HudLayout::CenteredOnUltrawide;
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
    enum ConfigValue { IsWindowed = 5, WindowWidth = 6, WindowHeight = 7 };

    constexpr char backBufferPattern[] =
        "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 20 48 8B E9 4D 8B F1 B9 0B 00 00 00";
    constexpr std::size_t readConfigCallOffset = 42;
    constexpr char startSizePattern[] = "F2 0F 11 4B ?? B9";
    constexpr char changeSizePattern[] = "80 7F ?? 00 41 BA ?? ?? ?? ?? 48 63 4F";
    constexpr char letterboxPattern[] = "83 F9 01 75 05 BA 01 00 00 00 44 39 35";

    SafetyHookInline backBufferHook, readConfigHook;
    SafetyHookMid startSizeHook, changeSizeHook;

    float Stretch()
    {
        return static_cast<float>(settings.width) / static_cast<float>(settings.height) / designAspect;
    }

    float FitWidth() { return std::min(1.0f, 1.0f / Stretch()); }
    float FitHeight() { return std::min(1.0f, Stretch()); }

    decltype(&CreateWindowExA) createWindow = nullptr;
    decltype(&SetWindowPos) moveWindow = nullptr;
    HWND gameWindow = nullptr;

    POINT CenteredPosition()
    {
        MONITORINFO monitor{ .cbSize = sizeof(monitor) };
        GetMonitorInfoW(gameWindow ? MonitorFromWindow(gameWindow, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &monitor);
        const auto& area = monitor.rcMonitor;
        return { (area.left + area.right - settings.width) / 2, (area.top + area.bottom - settings.height) / 2 };
    }

    HWND WINAPI CreateBorderlessWindow(DWORD, LPCSTR className, LPCSTR title, DWORD, int, int, int, int,
        HWND, HMENU menu, HINSTANCE instance, LPVOID data)
    {
        const auto position = CenteredPosition();
        gameWindow = createWindow(0, className, title, WS_POPUP | WS_VISIBLE, position.x, position.y, settings.width, settings.height,
            nullptr, menu, instance, data);
        return gameWindow;
    }

    BOOL WINAPI KeepWindowCentered(HWND window, HWND after, int left, int top, int width, int height, UINT flags)
    {
        if (window != gameWindow)
            return moveWindow(window, after, left, top, width, height, flags);
        const auto position = CenteredPosition();
        return moveWindow(window, after, position.x, position.y, settings.width, settings.height, flags & ~(SWP_NOSIZE | SWP_NOMOVE));
    }

    template <typename Function>
    void ReplaceImport(const wchar_t* library, const char* name, Function& original, Function replacement)
    {
        original = reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(library), name));
        if (!Memory::HookIAT(GetModuleHandleW(nullptr), std::filesystem::path(library).string().c_str(), reinterpret_cast<const void*>(original), reinterpret_cast<void*>(replacement)))
            logFile->error("{} not found", name);
    }

    int ReadConfig(int index)
    {
        if (index == IsWindowed) return 1;
        if (index == WindowWidth) return settings.width;
        if (index == WindowHeight) return settings.height;
        return readConfigHook.unsafe_call<int>(index);
    }

    void GetBackBufferSize(void*, bool, int* width, int* height)
    {
        *width = settings.width;
        *height = settings.height;
    }

    void SetStartSize(SafetyHookContext& context)
    {
        const auto sizes = reinterpret_cast<int*>(context.rbx + *reinterpret_cast<std::uint8_t*>(startSizeHook.target_address() - 1)) - 2;
        sizes[0] = sizes[1] = settings.width;
        sizes[2] = sizes[3] = settings.height;
    }

    void SetChangedSize(SafetyHookContext& context)
    {
        context.r8 = settings.width;
        context.r9 = settings.height;
    }

    bool Install()
    {
        const auto backBuffer = Host::FindOnly("Back buffer size", backBufferPattern);
        const auto startSize = Host::FindOnly("Start size", startSizePattern);
        const auto changeSize = Host::FindOnly("Changed size", changeSizePattern);
        const auto letterbox = Host::FindOnly("Letterbox", letterboxPattern);
        if (!backBuffer || !startSize || !changeSize || !letterbox)
            return false;
        readConfigHook = safetyhook::create_inline(Host::Target<void>(backBuffer + readConfigCallOffset), ReadConfig);
        backBufferHook = safetyhook::create_inline(backBuffer, GetBackBufferSize);
        startSizeHook = safetyhook::create_mid(startSize + 5, SetStartSize);
        changeSizeHook = safetyhook::create_mid(changeSize, SetChangedSize);
        ReplaceImport(L"user32.dll", "CreateWindowExA", createWindow, &CreateBorderlessWindow);
        ReplaceImport(L"user32.dll", "SetWindowPos", moveWindow, &KeepWindowCentered);
        Memory::Write(letterbox + 6, 0);
        return true;
    }
}

namespace View
{
    constexpr char scalePattern[] =
        "83 3D ?? ?? ?? ?? 00 48 8D 0D ?? ?? ?? ?? 74 ?? 48 8B 05 ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 83 3D ?? ?? ?? ?? 00 "
        "48 8D 05 ?? ?? ?? ?? 0F 57 C9 48 0F 44 C1 F3 0F 10 40 ";

    constexpr char cameraPattern[] = "44 0F 29 58 98 F3 0F 11 91 ?? ?? 00 00 44 0F 29 60 88";
    constexpr char pictureWidthPattern[] = "66 41 0F 6E 87 ?? ?? 00 00";
    constexpr std::size_t zoomOffset = 5, pictureWidthOffset = 5, pictureWidthReach = 0x100;
    constexpr char picturePattern[] =
        "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 48 89 78 20 41 56 48 83 EC 40 8B 5C 24 70 44 8B F2";
    constexpr int fullWidth = 512, fullHeight = 448;
    constexpr char seaPattern[] = "44 85 71 50 75 ?? 8B 96 ?? ?? 00 00 39 51 64";
    constexpr std::uint32_t mainCamera = 1;

    SafetyHookInline horizontalHook, verticalHook, pictureHook;
    SafetyHookMid cameraHook, seaHook;
    std::uint32_t pictureWidth = 0;

    class StockScale
    {
    public:
        void Read(std::uint8_t* function)
        {
            constexpr std::size_t customFlagOffset = 2, defaultsOffset = 10, customOffset = 19, fixedFlagOffset = 32, fixedOffset = 40, fieldOffset = 55, loadReach = 16, loadSize = 4;
            constexpr char loadPattern[] = "F3 0F 10 05";
            const auto end = function + fieldOffset + 1;
            const auto fallbackLoad = Host::Find(end, end + loadReach, loadPattern);
            usesCustom = FlagAt(function + customFlagOffset);
            defaults = Host::Target<const std::uint8_t>(function + defaultsOffset);
            custom = Host::Target<const std::uint8_t* const>(function + customOffset);
            usesFixed = FlagAt(function + fixedFlagOffset);
            fixed = Host::Target<const std::uint8_t>(function + fixedOffset);
            field = function[fieldOffset];
            if (!fallbackLoad.empty())
                fallback = Host::Target<const float>(fallbackLoad.front() + loadSize);
        }

        float Value() const
        {
            const auto chosen = *usesFixed ? fixed : *usesCustom && *custom ? *custom : defaults;
            const float value = *reinterpret_cast<const float*>(chosen + field);
            return value != 0.0f || !fallback ? value : *fallback;
        }

    private:
        static const int* FlagAt(std::uint8_t* displacement)
        {
            return reinterpret_cast<const int*>(Host::Target<const std::uint8_t>(displacement) + 1);
        }

        const int* usesCustom = nullptr;
        const int* usesFixed = nullptr;
        const std::uint8_t* defaults = nullptr;
        const std::uint8_t* fixed = nullptr;
        const std::uint8_t* const* custom = nullptr;
        const float* fallback = nullptr;
        std::uint8_t field = 0;
    };

    StockScale stockHorizontal, stockVertical;

    float HorizontalScale() { return stockHorizontal.Value() * Screen::FitWidth() / settings.fieldOfView; }
    float VerticalScale() { return stockVertical.Value() * Screen::FitHeight() / settings.fieldOfView; }

    int Fit(int value, float fit)
    {
        return static_cast<int>(std::lround(static_cast<float>(value) * fit));
    }

    std::intptr_t PlacePicture(void* camera, int x, int y, int width, int height)
    {
        const float fitWidth = width < fullWidth ? Screen::FitWidth() : 1.0f;
        const float fitHeight = height < fullHeight ? Screen::FitHeight() : 1.0f;
        return pictureHook.unsafe_call<std::intptr_t>(camera, Fit(x, fitWidth), Fit(y, fitHeight), Fit(width, fitWidth), Fit(height, fitHeight));
    }

    void ZoomSmallPicture(SafetyHookContext& context)
    {
        if (*reinterpret_cast<const int*>(context.rcx + pictureWidth) < fullWidth)
            context.xmm2.f32[0] *= settings.fieldOfView / Screen::FitWidth();
    }

    void KeepSeaVisible(SafetyHookContext& context)
    {
        auto& hiddenCameras = context.r14;
        if (static_cast<std::uint32_t>(hiddenCameras) == mainCamera)
            hiddenCameras = 0;
    }

    void InstallSea()
    {
        if (Screen::FitWidth() == 1.0f && settings.fieldOfView <= 1.0f)
            return;
        if (const auto sea = Host::FindOnly("Sea", seaPattern))
            seaHook = safetyhook::create_mid(sea, KeepSeaVisible);
    }

    void InstallPictures()
    {
        const auto camera = Host::FindOnly("Camera", cameraPattern);
        const auto picture = Host::FindOnly("Small pictures", picturePattern);
        if (!camera || !picture)
            return;
        const auto width = Host::Find(camera, camera + pictureWidthReach, pictureWidthPattern);
        if (width.empty())
            return;
        std::memcpy(&pictureWidth, width.front() + pictureWidthOffset, sizeof(pictureWidth));
        cameraHook = safetyhook::create_mid(camera + zoomOffset, ZoomSmallPicture);
        pictureHook = safetyhook::create_inline(picture, PlacePicture);
    }

    void Install()
    {
        const auto horizontal = Host::FindOnly("Horizontal view", (std::string(scalePattern) + "14").c_str());
        const auto vertical = Host::FindOnly("Vertical view", (std::string(scalePattern) + "18").c_str());
        if (!horizontal || !vertical)
            return;
        stockHorizontal.Read(horizontal);
        stockVertical.Read(vertical);
        horizontalHook = safetyhook::create_inline(horizontal, HorizontalScale);
        verticalHook = safetyhook::create_inline(vertical, VerticalScale);
        InstallPictures();
        InstallSea();
    }
}

namespace Hud
{
    enum PacketType : std::uint8_t
    {
        Line = 0x01, FloatLine, Triangle, Quad, Rectangle, Sprite, TexturedQuad, FloatSprite, FloatTexturedQuad, FloatRectangle, FloatQuad,
        Strip, FloatStrip, TexturedStrip, SetTexture = 0x10, SetTextures, SetRawTexture, SetPalette, SetScale = 0x16, SetScreenCopy = 0x1A, Callback = 0x1C, End = 0x1E
    };

    enum CommandType : int { DrawPackets = 15, DrawLabels = 16, CopyPicture = 18 };

    struct Command
    {
        CommandType type;
        const void* data;
        const Command* next;
    };

    struct Scale { float x, y, z, w; };
    struct Offset { float x, y, z, w; };

    struct Constants
    {
        Scale scale;
        Offset offset;
    };

    struct Box
    {
        float left = std::numeric_limits<float>::max(), right = std::numeric_limits<float>::lowest();
        float bottom = std::numeric_limits<float>::max(), top = std::numeric_limits<float>::lowest();

        void Add(float x, float y)
        {
            left = std::min(left, x);
            right = std::max(right, x);
            bottom = std::min(bottom, y);
            top = std::max(top, y);
        }

        void Add(const Box& box)
        {
            Add(box.left, box.bottom);
            Add(box.right, box.top);
        }
    };

    struct Axis { float scale, offset; };
    struct Shift { float x = 0.0f, y = 0.0f; };
    struct Mask
    {
        const std::uint8_t* first = nullptr;
        const std::uint8_t* last = nullptr;
        std::uint32_t color = 0;
        Box box;
    };

    struct Section { const std::uint8_t* start = nullptr; Box box; bool isText = false; };

    struct Widget
    {
        Box box;
        ULONGLONG lastSeen = 0;
        bool isText = false;
        std::size_t group = 0;
        Box groupBox;
        Shift shift;
    };

    struct Area { int x, y, width, height; };
    struct Corner { float color[4], texture[2], x, y; };

    constexpr char dispatchPattern[] = "0F B6 C0 83 F8 1C 0F 87 ?? ?? ?? ?? 41 8B 8C 84";
    constexpr char commandPattern[] = "41 8B 06 FF C8 83 F8 40 0F 87";
    constexpr std::size_t commandReadyOffset = 22;
    constexpr char setScalePattern[] = "F3 0F 11 05 ?? ?? ?? ?? 41 0F 28 C1 F3 0F 10 5F 14 F3 0F 5C 5F 0C";
    constexpr char labelPattern[] = "44 0F 10 55 B0 44 0F 10 4D A0 F3 0F 10 7C 24 58";
    constexpr char radarPattern[] =
        "89 05 ?? ?? ?? ?? 8B 4E 08 B8 93 24 49 92 83 E9 10 44 89 0D ?? ?? ?? ?? 41 0F AF C8 89 3D ?? ?? ?? ?? 44 89 0D ?? ?? ?? ?? "
        "F7 E9 03 D1 48 8B 0D ?? ?? ?? ?? C1 FA 08 8B C2 C1 E8 1F 03 D0 89 15 ?? ?? ?? ?? 48 85 C9";
    constexpr std::size_t radarAreaOffset = 2, radarHeightOffset = 20, radarReadyOffset = 68;
    constexpr std::intptr_t firstCornerOffset = -0x60, secondCornerOffset = 0x40;
    constexpr float labelCenter = 2048.0f, labelHalfWidth = 256.0f, labelHalfHeight = 224.0f;
    constexpr int colorOffset = 0x08, alphaOffset = 0x0B, listOffset = 0x10;
    constexpr float screenEdge = 0.99f;
    constexpr float farOutside = 1.4f;
    constexpr float widgetMargin = 0.45f;
    constexpr int firstPointOffset = 0x0C, pointStride = 8, longestPolygon = 0x28;
    constexpr float smallestWidth = 1e-4f;
    constexpr std::uint8_t opaque = 0x80;
    constexpr float groupMargin = 0.06f;
    constexpr float sameBox = 1e-3f;
    constexpr ULONGLONG widgetMemory = 50;
    constexpr int longestList = 16384;
    constexpr ULONGLONG menuMemory = 100;

    SafetyHookMid commandHook, dispatchHook, labelHook, radarHook;
    Area* radarArea = nullptr;
    int* radarHeight = nullptr;
    std::uint8_t* changedPacket = nullptr;
    std::array<std::uint8_t, longestPolygon> originalPacket;
    Constants* constants = nullptr;
    Scale gameScale{}, fittedScale{};
    Offset gameOffset{}, fittedOffset{};
    Shift sectionShift;
    bool scaleChanged = true;
    bool drawsScreenCopy = false, drawsForCopy = false;
    ULONGLONG menuSeen = 0, centeredSeen = 0, centeredSince = 0;
    std::vector<Mask> masks;
    std::vector<Section> sections;
    std::vector<Widget> widgets;
    const std::uint8_t* listStart = nullptr;
    const std::uint8_t* listEnd = nullptr;
    const std::uint8_t* lastPacket = nullptr;

    template <typename T>
    T Read(const std::uint8_t* packet, int offset)
    {
        T value;
        std::memcpy(&value, packet + offset, sizeof(value));
        return value;
    }

    int VertexCount(const std::uint8_t* packet)
    {
        return Read<int>(packet, 8);
    }

    int Size(const std::uint8_t* packet)
    {
        switch (*packet)
        {
        case Line: case Rectangle: case SetScale: return 0x18;
        case FloatLine: case Triangle: case Sprite: case FloatRectangle: return 0x20;
        case Quad: case TexturedQuad: return 0x28;
        case FloatSprite: case SetPalette: return 0x30;
        case FloatQuad: return 0x38;
        case FloatTexturedQuad: return 0x40;
        case Strip: case TexturedStrip: return listOffset + VertexCount(packet) * 0x18;
        case FloatStrip: return listOffset + VertexCount(packet) * 0x20;
        case SetTexture: return 0xD0;
        case SetTextures: return 0xE0;
        case Callback: return 0x18 + Read<int>(packet, 0x10);
        default: return 0x10;
        }
    }

    Box Bounds(const std::uint8_t* packet, const Constants& state)
    {
        Box box;
        const auto add = [&](float x, float y)
        {
            box.Add(x * state.scale.x + state.offset.x, y * state.scale.y + state.offset.y);
        };
        const auto addPoints = [&]<typename T>(T, int first, int stride, int count)
        {
            for (int i = 0; i < count; ++i)
                add(static_cast<float>(Read<T>(packet, first + i * stride)), static_cast<float>(Read<T>(packet, first + i * stride + sizeof(T))));
        };
        constexpr std::int16_t whole = 0;
        constexpr float fraction = 0.0f;
        switch (*packet)
        {
        case Line: addPoints(whole, 0x0C, 8, 2); break;
        case Triangle: addPoints(whole, 0x0C, 8, 3); break;
        case Quad: addPoints(whole, 0x0C, 8, 4); break;
        case Rectangle: addPoints(whole, 0x0C, 4, 2); break;
        case Sprite: addPoints(whole, 0x10, 8, 2); break;
        case TexturedQuad: addPoints(whole, 0x14, 4, 4); break;
        case FloatLine: addPoints(fraction, 0x0C, 0x0C, 2); break;
        case FloatQuad: addPoints(fraction, 0x0C, 0x0C, 4); break;
        case FloatRectangle: addPoints(fraction, 0x0C, 8, 2); break;
        case FloatSprite: addPoints(fraction, 0x1C, 8, 2); break;
        case FloatTexturedQuad: addPoints(fraction, 0x1C, 8, 4); break;
        case Strip: case TexturedStrip: addPoints(whole, listOffset + 0x10, 0x18, VertexCount(packet)); break;
        case FloatStrip: addPoints(fraction, listOffset + 0x14, 0x20, VertexCount(packet)); break;
        default: break;
        }
        return box;
    }

    bool IsDrawn(const Box& box)
    {
        return box.left <= box.right;
    }

    bool CoversWidth(const Box& box) { return box.left <= -screenEdge && box.right >= screenEdge; }
    bool CoversHeight(const Box& box) { return box.bottom <= -screenEdge && box.top >= screenEdge; }

    void Apply(const std::uint8_t* packet, Constants& state)
    {
        if (*packet != SetScale)
            return;
        const float left = Read<float>(packet, 0x08), top = Read<float>(packet, 0x0C);
        const float right = Read<float>(packet, 0x10), bottom = Read<float>(packet, 0x14);
        state.scale.x = 2.0f / (right - left);
        state.scale.y = -2.0f / (bottom - top);
        state.offset.x = -0.5f * (left + right) * state.scale.x;
        state.offset.y = -0.5f * (top + bottom) * state.scale.y;
    }

    float Toward(float low, float high, float room)
    {
        const float below = low + 1.0f, above = 1.0f - high;
        if (std::min(below, above) > widgetMargin || std::abs(below - above) < widgetMargin / 2.0f)
            return 0.0f;
        return above < below ? room : -room;
    }

    void AddToMask(Mask& mask, const std::uint8_t* packet, const Box& box)
    {
        const auto color = Read<std::uint32_t>(packet, listOffset + colorOffset);
        if (!mask.first || *packet != *mask.first || color != mask.color)
            mask = { packet, packet, color, box };
        mask.last = packet;
        mask.box.Add(box);
        const bool isTranslucent = color >> 24 < opaque;
        if (!isTranslucent || !CoversWidth(mask.box) || !CoversHeight(mask.box))
            return;
        if (masks.empty() || masks.back().first != mask.first)
            masks.push_back(mask);
        else
            masks.back() = mask;
    }

    bool IsMask(const std::uint8_t* packet)
    {
        return std::any_of(masks.begin(), masks.end(), [&](const Mask& mask) { return packet >= mask.first && packet <= mask.last; });
    }

    bool AreClose(const Box& a, const Box& b)
    {
        return a.left <= b.right + groupMargin && b.left <= a.right + groupMargin
            && a.bottom <= b.top + groupMargin && b.bottom <= a.top + groupMargin;
    }

    bool IsSame(const Box& a, const Box& b)
    {
        return std::abs(a.left - b.left) < sameBox && std::abs(a.right - b.right) < sameBox
            && std::abs(a.bottom - b.bottom) < sameBox && std::abs(a.top - b.top) < sameBox;
    }

    bool IsWidget(const Box& box)
    {
        return IsDrawn(box) && !CoversWidth(box) && !CoversHeight(box);
    }

    Widget* FindWidget(const Box& box)
    {
        const auto widget = std::find_if(widgets.begin(), widgets.end(), [&](const Widget& each) { return IsSame(each.box, box); });
        return widget == widgets.end() ? nullptr : &*widget;
    }

    bool RememberWidgets()
    {
        const auto now = GetTickCount64();
        bool changed = std::erase_if(widgets, [&](const Widget& widget) { return now - widget.lastSeen > widgetMemory; }) > 0;
        for (const auto& section : sections)
        {
            if (!IsWidget(section.box))
                continue;
            if (const auto known = FindWidget(section.box))
            {
                known->lastSeen = now;
                continue;
            }
            widgets.push_back({ section.box, now, section.isText });
            changed = true;
        }
        return changed;
    }

    void JoinGroups(std::size_t kept, std::size_t joined)
    {
        for (auto& widget : widgets)
            if (widget.group == joined)
                widget.group = kept;
    }

    void GroupWidgets()
    {
        for (std::size_t i = 0; i < widgets.size(); ++i)
            widgets[i].group = i;
        for (std::size_t i = 0; i < widgets.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                if (widgets[i].group != widgets[j].group && AreClose(widgets[i].box, widgets[j].box))
                    JoinGroups(widgets[j].group, widgets[i].group);
    }

    Shift EdgeShift(const Box& box)
    {
        return { CoversWidth(box) ? 0.0f : Toward(box.left, box.right, 1.0f - Screen::FitWidth()),
            CoversHeight(box) ? 0.0f : Toward(box.bottom, box.top, 1.0f - Screen::FitHeight()) };
    }

    void PlaceWidgets()
    {
        if (!RememberWidgets())
            return;
        GroupWidgets();
        struct Group { Box box; bool isText = true; };
        std::vector<Group> groups(widgets.size());
        for (const auto& widget : widgets)
        {
            groups[widget.group].box.Add(widget.box);
            groups[widget.group].isText &= widget.isText;
        }
        for (auto& widget : widgets)
        {
            const auto& group = groups[widget.group];
            widget.groupBox = group.box;
            widget.shift = EdgeShift(group.box);
            if (group.isText && group.box.left < 0.0f && group.box.right > 0.0f)
                widget.shift.x = 0.0f;
        }
    }

    bool UsesEdges()
    {
        return (settings.layout == HudLayout::Edges || (settings.layout == HudLayout::CenteredOnUltrawide && Screen::FitHeight() < 1.0f))
            && GetTickCount64() - menuSeen >= menuMemory;
    }

    bool IsVisible(const std::uint8_t* packet)
    {
        return *packet == Strip || *packet == FloatStrip || *packet == TexturedStrip || packet[alphaOffset] > 0;
    }

    bool HidesGame(const std::uint8_t* packet, const Box& box)
    {
        return ((*packet == Rectangle && packet[alphaOffset] >= opaque) || *packet == FloatRectangle) && CoversWidth(box) && CoversHeight(box);
    }

    void SetPlacement(const Scale& scale, const Offset& offset)
    {
        constants->scale.x = scale.x;
        constants->scale.y = scale.y;
        constants->offset.x = offset.x;
        constants->offset.y = offset.y;
    }

    bool IsPlaced(const Scale& scale, const Offset& offset)
    {
        return constants->scale.x == scale.x && constants->scale.y == scale.y && constants->offset.x == offset.x && constants->offset.y == offset.y;
    }

    bool IsScaleFitted()
    {
        return !scaleChanged && IsPlaced(fittedScale, fittedOffset);
    }

    void ReadList(const std::uint8_t* packet)
    {
        Constants state = IsScaleFitted() ? Constants{ gameScale, gameOffset } : *constants;
        Mask mask;
        bool drawsText = false;
        listStart = packet;
        sections.assign(1, { packet });
        masks.clear();
        for (int i = 0; i < longestList && *packet != End; ++i, packet += Size(packet))
        {
            if (*packet == SetScale && packet != listStart)
                sections.push_back({ packet });
            Apply(packet, state);
            if (*packet == SetTexture || *packet == SetRawTexture)
                drawsText = *packet == SetRawTexture;
            const auto bounds = Bounds(packet, state);
            if (!IsDrawn(bounds) || !IsVisible(packet))
                continue;
            sections.back().box.Add(bounds);
            sections.back().isText |= drawsText;
            if (HidesGame(packet, bounds))
                menuSeen = GetTickCount64();
            if (*packet == Strip || *packet == FloatStrip || *packet == TexturedStrip)
                AddToMask(mask, packet, bounds);
            else
                mask = {};
        }
        listEnd = packet;
        PlaceWidgets();
    }

    Shift ShiftOf(const std::uint8_t* start)
    {
        const auto section = std::find_if(sections.begin(), sections.end(), [&](const Section& each) { return each.start == start; });
        const auto widget = section != sections.end() && UsesEdges() ? FindWidget(section->box) : nullptr;
        return widget ? widget->shift : Shift{};
    }

    bool Contains(const Box& box, float x, float y)
    {
        return x >= box.left && x <= box.right && y >= box.bottom && y <= box.top;
    }

    Shift ShiftAt(float x, float y)
    {
        if (!UsesEdges())
            return {};
        for (const auto area : { &Widget::box, &Widget::groupBox })
            for (const auto& widget : widgets)
                if (Contains(widget.*area, x, y))
                    return widget.shift;
        return {};
    }

    void PlaceLabel(SafetyHookContext& context)
    {
        if (drawsForCopy)
            return;
        const auto first = reinterpret_cast<Corner*>(context.rbp + firstCornerOffset);
        const auto second = reinterpret_cast<Corner*>(context.rsp + secondCornerOffset);
        if (std::abs(second->x - first->x) >= 2.0f * labelHalfWidth * screenEdge)
            return;
        const auto shift = ShiftAt(((first->x + second->x) / 2.0f - labelCenter) / labelHalfWidth,
            (labelCenter - (first->y + second->y) / 2.0f) / labelHalfHeight);
        for (const auto corner : { first, second })
        {
            corner->x = labelCenter + (corner->x - labelCenter) * Screen::FitWidth() + shift.x * labelHalfWidth;
            corner->y = labelCenter + (corner->y - labelCenter) * Screen::FitHeight() - shift.y * labelHalfHeight;
        }
    }

    int FitStart(int start, int size, int whole, float fit, float shift)
    {
        const float center = (2.0f * static_cast<float>(start) + static_cast<float>(size)) / static_cast<float>(whole) - 1.0f;
        return static_cast<int>(std::lround(((center * fit + shift + 1.0f) * static_cast<float>(whole) - static_cast<float>(size) * fit) / 2.0f));
    }

    void PlaceRadar(SafetyHookContext& context)
    {
        auto& [x, y, width, height] = *radarArea;
        const auto shift = ShiftAt(static_cast<float>(2 * x + width) / static_cast<float>(settings.width) - 1.0f,
            1.0f - static_cast<float>(2 * y + height) / static_cast<float>(settings.height));
        x = FitStart(x, width, settings.width, Screen::FitWidth(), shift.x);
        y = FitStart(y, height, settings.height, Screen::FitHeight(), -shift.y);
        width = static_cast<int>(static_cast<float>(width) * Screen::FitWidth());
        height = static_cast<int>(static_cast<float>(height) * Screen::FitHeight());
        radarHeight[-1] = width;
        radarHeight[0] = height;
        context.rdi = width;
        context.r9 = height;
    }

    Axis Fit(float low, float high, float fit, float shift, bool reachesEdges, float scale, float offset)
    {
        if (reachesEdges && (high <= -screenEdge || low >= screenEdge))
            return { scale, offset };
        const bool keepsLow = reachesEdges && low <= -screenEdge, keepsHigh = reachesEdges && high >= screenEdge;
        if ((!keepsLow && !keepsHigh) || high - low < smallestWidth)
            return { scale * fit, offset * fit + shift };
        const float newLow = keepsLow ? low : low * fit + shift;
        const float newHigh = keepsHigh ? high : high * fit + shift;
        const float slope = (newHigh - newLow) / (high - low);
        return { scale * slope, newLow + (offset - low) * slope };
    }

    int PointCount(const std::uint8_t* packet)
    {
        return *packet == Triangle ? 3 : *packet == Quad ? 4 : 0;
    }

    Offset PointAt(const std::uint8_t* packet, int index, const Constants& state)
    {
        const int at = firstPointOffset + index * pointStride;
        return { Read<std::int16_t>(packet, at) * state.scale.x + state.offset.x, Read<std::int16_t>(packet, at + 2) * state.scale.y + state.offset.y };
    }

    bool IsSlanted(const std::uint8_t* packet, const Constants& state, const Box& box)
    {
        const auto isAt = [](float value, float a, float b) { return std::min(std::abs(value - a), std::abs(value - b)) < sameBox; };
        for (int i = 0; i < PointCount(packet); ++i)
            if (const auto point = PointAt(packet, i, state); !isAt(point.x, box.left, box.right) || !isAt(point.y, box.bottom, box.top))
                return true;
        return false;
    }

    std::int16_t ToPacket(float value, float scale, float offset)
    {
        return static_cast<std::int16_t>(std::clamp((value - offset) / scale, -32768.0f, 32767.0f));
    }

    void RestorePacket()
    {
        if (changedPacket)
            std::memcpy(changedPacket, originalPacket.data(), Size(originalPacket.data()));
        changedPacket = nullptr;
    }

    void ReachEdges(const std::uint8_t* packet, const Constants& state, const Box& box)
    {
        if (packet[Size(packet)] == End || (std::max(-box.left, box.right) < screenEdge && std::max(-box.bottom, box.top) < screenEdge))
            return;
        changedPacket = const_cast<std::uint8_t*>(packet);
        std::memcpy(originalPacket.data(), packet, Size(packet));
        const float reachX = 1.0f / Screen::FitWidth(), reachY = 1.0f / Screen::FitHeight();
        const float reach = std::max(reachX, reachY);
        const auto isFar = [](const Offset& point) { return std::max(std::abs(point.x), std::abs(point.y)) > farOutside; };
        bool hasFarPoint = false;
        for (int i = 0; i < PointCount(packet); ++i)
            hasFarPoint |= isFar(PointAt(packet, i, state));
        for (int i = 0; i < PointCount(packet); ++i)
        {
            auto point = PointAt(originalPacket.data(), i, state);
            if (hasFarPoint && !isFar(point))
                continue;
            point.x *= hasFarPoint ? reach : std::abs(point.x) >= screenEdge ? reachX : 1.0f;
            point.y *= hasFarPoint ? reach : std::abs(point.y) >= screenEdge ? reachY : 1.0f;
            const std::int16_t moved[] = { ToPacket(point.x, state.scale.x, state.offset.x), ToPacket(point.y, state.scale.y, state.offset.y) };
            std::memcpy(changedPacket + firstPointOffset + i * pointStride, moved, sizeof(moved));
        }
    }

    bool IsCenteredPicture(const Box& box)
    {
        if (CoversWidth(box) == CoversHeight(box) || std::abs(box.left + box.right) > sameBox || std::abs(box.bottom + box.top) > sameBox)
            return false;
        const auto now = GetTickCount64();
        if (now - centeredSeen > menuMemory)
            centeredSince = now;
        centeredSeen = now;
        return now != centeredSince;
    }

    bool IsLayer(const std::uint8_t* packet, const Box& box)
    {
        switch (*packet)
        {
        case Sprite: case TexturedQuad: case FloatSprite: case FloatTexturedQuad:
            return !IsCenteredPicture(box) && packet[alphaOffset] < opaque && (CoversWidth(box) || CoversHeight(box));
        case TexturedStrip: return false;
        default: return true;
        }
    }

    void NoteTexture(const std::uint8_t* packet)
    {
        switch (*packet)
        {
        case SetScreenCopy: drawsScreenCopy = Read<int>(packet, 8) != -1; break;
        case SetTexture: case SetTextures: case SetRawTexture: case SetPalette: drawsScreenCopy = false; break;
        default: break;
        }
    }

    bool IsTextured(const std::uint8_t* packet)
    {
        return *packet == Sprite || *packet == TexturedQuad || *packet == FloatSprite || *packet == FloatTexturedQuad || *packet == TexturedStrip;
    }

    void BeforeCommand(SafetyHookContext& context)
    {
        auto command = reinterpret_cast<const Command*>(context.r14);
        const auto draws = [&] { return command && (command->type == DrawPackets || command->type == DrawLabels); };
        if (!draws())
            return;
        while (draws())
            command = command->next;
        drawsForCopy = command && command->type == CopyPicture;
    }

    void BeforePacket(SafetyHookContext& context)
    {
        const auto packet = reinterpret_cast<const std::uint8_t*>(context.rdi);
        RestorePacket();
        if (drawsForCopy)
            return;
        if (packet <= lastPacket || packet < listStart || packet > listEnd)
            ReadList(packet);
        lastPacket = packet;
        if (*packet == SetScale)
        {
            sectionShift = ShiftOf(packet);
            scaleChanged = true;
            return;
        }
        NoteTexture(packet);
        if (!IsScaleFitted())
        {
            scaleChanged = false;
            gameScale = constants->scale;
            gameOffset = constants->offset;
        }
        Constants state = *constants;
        state.scale = gameScale;
        state.offset = gameOffset;
        const auto box = Bounds(packet, state);
        if (!IsDrawn(box))
            return;
        const bool isSlanted = IsSlanted(packet, state, box);
        const bool isLayer = !isSlanted && IsLayer(packet, box);
        if (isSlanted)
            ReachEdges(packet, state, box);
        if (IsMask(packet) || (drawsScreenCopy && IsTextured(packet)))
        {
            SetPlacement(gameScale, gameOffset);
            return;
        }
        const auto x = Fit(box.left, box.right, Screen::FitWidth(), sectionShift.x, isLayer, gameScale.x, gameOffset.x);
        const auto y = Fit(box.bottom, box.top, Screen::FitHeight(), sectionShift.y, isLayer, gameScale.y, gameOffset.y);
        constants->scale.x = x.scale;
        constants->offset.x = x.offset;
        constants->scale.y = y.scale;
        constants->offset.y = y.offset;
        fittedScale = constants->scale;
        fittedOffset = constants->offset;
    }

    void Install()
    {
        const auto dispatch = Host::FindOnly("Packets", dispatchPattern);
        const auto setScale = Host::FindOnly("Packet scale", setScalePattern);
        if (!dispatch || !setScale)
            return;
        constants = reinterpret_cast<Constants*>(Host::Target<std::uint8_t>(setScale + 4));
        dispatchHook = safetyhook::create_mid(dispatch, BeforePacket);
        if (const auto command = Host::FindOnly("Commands", commandPattern))
            commandHook = safetyhook::create_mid(command + commandReadyOffset, BeforeCommand);
        if (const auto label = Host::FindOnly("Labels", labelPattern))
            labelHook = safetyhook::create_mid(label, PlaceLabel);
        if (const auto radar = Host::FindOnly("Radar", radarPattern))
        {
            radarArea = Host::Target<Area>(radar + radarAreaOffset);
            radarHeight = Host::Target<int>(radar + radarHeightOffset);
            radarHook = safetyhook::create_mid(radar + radarReadyOffset, PlaceRadar);
        }
    }
}

namespace Graphics
{
    constexpr std::size_t createSamplerIndex = 23;
    constexpr char lastPictureStrengthPattern[] = "C1 E3 18 0F 57 C9 81 CB 80 80 80 00";
    constexpr std::array<std::uint8_t, 3> clearStrength{ 0x83, 0xE3, 0x00 };

    decltype(&D3D11CreateDevice) createDevice = nullptr;
    HRESULT(STDMETHODCALLTYPE* createSampler)(ID3D11Device*, const D3D11_SAMPLER_DESC*, ID3D11SamplerState**) = nullptr;

    HRESULT STDMETHODCALLTYPE CreateSampler(ID3D11Device* device, const D3D11_SAMPLER_DESC* description, ID3D11SamplerState** sampler)
    {
        if (!description || description->Filter != D3D11_FILTER_MIN_MAG_MIP_LINEAR)
            return createSampler(device, description, sampler);
        auto sharper = *description;
        sharper.Filter = D3D11_FILTER_ANISOTROPIC;
        sharper.MaxAnisotropy = static_cast<UINT>(settings.anisotropicFiltering);
        return createSampler(device, &sharper, sampler);
    }

    HRESULT WINAPI CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
        UINT levelCount, UINT version, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
    {
        const auto result = createDevice(adapter, type, software, flags, levels, levelCount, version, device, level, context);
        if (SUCCEEDED(result) && device && *device && !createSampler)
        {
            auto& method = (*reinterpret_cast<void***>(*device))[createSamplerIndex];
            createSampler = reinterpret_cast<decltype(createSampler)>(method);
            Memory::Write(reinterpret_cast<std::uint8_t*>(&method), reinterpret_cast<void*>(CreateSampler));
        }
        return result;
    }

    void HideLastPicture()
    {
        if (const auto strength = Host::FindOnly("Motion blur", lastPictureStrengthPattern))
            Memory::Write(strength, clearStrength);
    }

    void Install()
    {
        if (!settings.blurMotion)
            HideLastPicture();
        if (settings.anisotropicFiltering > 0)
            Screen::ReplaceImport(L"d3d11.dll", "D3D11CreateDevice", createDevice, &CreateDevice);
    }
}

namespace Idle
{
    constexpr char waitPattern[] = "48 83 EC 28 E8 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 74 ?? 66 0F 2F 05";
    constexpr std::size_t clockCall = 5, nextPictureLoad = 22;
    constexpr double shortestSleep = 0.002;

    SafetyHookInline waitHook;
    double (*readClock)() = nullptr;
    const double* nextPicture = nullptr;
    decltype(&PeekMessageA) peekMessageA = nullptr;
    decltype(&PeekMessageW) peekMessageW = nullptr;

    BOOL RestWithoutMessage(BOOL hasMessage)
    {
        if (!hasMessage)
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 1, QS_ALLINPUT);
        return hasMessage;
    }

    BOOL WINAPI PeekA(LPMSG message, HWND window, UINT first, UINT last, UINT remove)
    {
        return RestWithoutMessage(peekMessageA(message, window, first, last, remove));
    }

    BOOL WINAPI PeekW(LPMSG message, HWND window, UINT first, UINT last, UINT remove)
    {
        return RestWithoutMessage(peekMessageW(message, window, first, last, remove));
    }

    std::intptr_t WaitForPicture()
    {
        const auto isDue = waitHook.unsafe_call<std::intptr_t>();
        if (!isDue && *nextPicture - readClock() > shortestSleep)
            Sleep(1);
        return isDue;
    }

    void Install()
    {
        Screen::ReplaceImport(L"user32.dll", "PeekMessageA", peekMessageA, &PeekA);
        Screen::ReplaceImport(L"user32.dll", "PeekMessageW", peekMessageW, &PeekW);
        const auto wait = Host::FindOnly("Waiting", waitPattern);
        if (!wait)
            return;
        readClock = Host::Target<double()>(wait + clockCall);
        nextPicture = Host::Target<const double>(wait + nextPictureLoad);
        waitHook = safetyhook::create_inline(wait, WaitForPicture);
    }
}

namespace TextureUpload
{
    constexpr char lockPattern[] =
        "40 53 55 56 41 56 41 57 48 83 EC 70 48 8B EA 4D 8B F8 48 8B 51 70 48 8B F1 48 85 D2 0F 85";
    constexpr char unlockPattern[] =
        "40 53 48 83 EC 20 48 8B 05 ?? ?? ?? ?? 48 8B D9 45 33 C0 48 8B 88 ?? ?? 00 00 48 8B 53 70 48 8B 01 FF 50 78";
    constexpr char replaceColorsPattern[] = "48 8B 07 FF 50 10 45 8B C4";
    constexpr char replacePicturePattern[] = "FF 50 10 C1 7D 30 02";
    constexpr char replaceVideoPattern[] =
        "48 8B 8B 88 00 00 00 4C 8D 84 24 ?? ?? ?? ?? 48 8D 54 24 ?? 48 8B 01 FF 50 10 48 8B 8B 90 00 00 00";
    constexpr std::size_t replaceColorsReturn = 6, replacePictureReturn = 3, videoLockSize = 26, videoPlanes = 3;

    struct Texture
    {
        std::uint8_t unknown[0x50];
        ID3D11Texture2D* resource;
    };

    SafetyHookInline lockHook, unlockHook;
    std::vector<const void*> writers;
    struct Picture
    {
        std::vector<std::uint8_t> pixels;
        UINT rowBytes;
    };

    std::map<const Texture*, Picture> pictures;

    UINT BytesPerPixel(DXGI_FORMAT format)
    {
        switch (format)
        {
        case DXGI_FORMAT_R8_UNORM:
            return 1;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            return 4;
        default:
            return 0;
        }
    }

    void Lock(const Texture* texture, void** data, int* rowSize)
    {
        const bool isWriter = std::ranges::find(writers, _ReturnAddress()) != writers.end();
        D3D11_TEXTURE2D_DESC description{};
        texture->resource->GetDesc(&description);
        const UINT rowBytes = description.Width * BytesPerPixel(description.Format);
        if (!isWriter || !rowBytes || description.Usage != D3D11_USAGE_DEFAULT)
            return lockHook.unsafe_call<void>(texture, data, rowSize);
        auto& picture = pictures[texture];
        picture.pixels.resize(static_cast<std::size_t>(rowBytes) * (description.Height + 1));
        picture.rowBytes = rowBytes;
        *data = picture.pixels.data();
        *rowSize = static_cast<int>(rowBytes);
    }

    void Unlock(const Texture* texture)
    {
        const auto found = pictures.find(texture);
        if (found == pictures.end())
            return unlockHook.unsafe_call<void>(texture);
        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;
        texture->resource->GetDevice(&device);
        device->GetImmediateContext(&context);
        context->UpdateSubresource(texture->resource, 0, nullptr, found->second.pixels.data(), found->second.rowBytes, 0);
        pictures.erase(found);
        context->Release();
        device->Release();
    }

    void Install()
    {
        const auto lock = Host::FindOnly("Texture lock", lockPattern), unlock = Host::FindOnly("Texture unlock", unlockPattern);
        if (!lock || !unlock)
            return;
        const auto [start, end] = Host::Code();
        for (const auto call : Host::Find(start, end, replaceColorsPattern))
            writers.push_back(call + replaceColorsReturn);
        for (const auto call : Host::Find(start, end, replacePicturePattern))
            writers.push_back(call + replacePictureReturn);
        for (const auto video : Host::Find(start, end, replaceVideoPattern))
            for (std::size_t plane = 1; plane <= videoPlanes; ++plane)
                writers.push_back(video + plane * videoLockSize);
        logFile->info("Texture writers: {}", writers.size());
        unlockHook = safetyhook::create_inline(unlock, Unlock);
        lockHook = safetyhook::create_inline(lock, Lock);
    }
}

namespace Intro
{
    constexpr char startLogosPattern[] = "85 C0 74 05 83 F8 03 75 0A C7 05 ?? ?? ?? ?? 01 00 00 00 C3";
    constexpr std::size_t firstStateOffset = 15;
    constexpr int finished = 3;

    void Skip()
    {
        if (const auto startLogos = Host::FindOnly("Logos", startLogosPattern))
            Memory::Write(startLogos + firstStateOffset, finished);
    }
}

namespace Startup
{
    decltype(&GetSystemTimeAsFileTime) readSystemTime = nullptr;
    bool installed = false;

    bool IsHudHandledByMgsHdFix()
    {
        const auto gameFolder = Host::PathOf(nullptr).parent_path();
        for (const auto folder : { L"", L"plugins", L"scripts", L"update" })
        {
            if (!std::filesystem::exists(gameFolder / folder / L"MGSHDFix.asi"))
                continue;
            inipp::Ini<char> ini;
            if (std::ifstream file(gameFolder / folder / L"MGSHDFix.settings"); file)
                ini.parse(file);
            bool isHandled = false;
            inipp::get_value(ini.sections["Ultra-Wide / 16:10+"], "Lock HUD && Movies to 16:9", isHandled);
            logFile->info("MGSHDFix found, its HUD option is {}", isHandled ? "on" : "off");
            return isHandled;
        }
        return false;
    }

    void ReadSettings()
    {
        inipp::Ini<char> ini;
        if (std::ifstream file(modFolder / FIX_NAME ".ini"); file)
            ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.removeBars);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        constexpr int smallestSize = 2;
        if (settings.width < smallestSize || settings.height < smallestSize)
        {
            settings.width = GetSystemMetrics(SM_CXSCREEN);
            settings.height = GetSystemMetrics(SM_CYSCREEN);
        }
        inipp::get_value(ini.sections["View"], "FOV", settings.fieldOfView);
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["Speed"], "60fpsFix", settings.removeWaits);
        inipp::get_value(ini.sections["Graphics"], "MotionBlur", settings.blurMotion);
        inipp::get_value(ini.sections["Graphics"], "AnisotropicFiltering", settings.anisotropicFiltering);
        settings.anisotropicFiltering = std::min(settings.anisotropicFiltering, D3D11_MAX_MAXANISOTROPY);
        inipp::get_value(ini.sections["HUD"], "Enabled", settings.adjustHud);
        settings.adjustHud = settings.adjustHud && !IsHudHandledByMgsHdFix();
        int layout = static_cast<int>(settings.layout);
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        settings.layout = layout == 0 || layout == 1 ? static_cast<HudLayout>(layout) : HudLayout::CenteredOnUltrawide;
        settings.fieldOfView = std::clamp(settings.fieldOfView, 0.5f, 2.0f);
        logFile->info("AspectRatio {} Resolution {}x{} FOV {} Skip {} 60fpsFix {} MotionBlur {} Filtering {} HUD {} Layout {}", settings.removeBars, settings.width,
            settings.height, settings.fieldOfView, settings.skipIntro, settings.removeWaits, settings.blurMotion, settings.anisotropicFiltering, settings.adjustHud, layout);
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
        if (settings.removeWaits)
        {
            TextureUpload::Install();
            Idle::Install();
        }
        if (settings.skipIntro)
            Intro::Skip();
        if (settings.adjustHud)
            Hud::Install();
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
        return !Host::Find(start, end, Screen::backBufferPattern).empty();
    }

    void Run()
    {
        logFile = std::make_shared<spdlog::logger>(FIX_NAME,
            std::make_shared<spdlog::sinks::basic_file_sink_mt>((modFolder / FIX_NAME ".log").string(), true));
        logFile->flush_on(spdlog::level::info);
        logFile->info("{} {}.{}.{}", FIX_NAME, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        ReadSettings();
        if (!settings.removeBars)
            return;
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
