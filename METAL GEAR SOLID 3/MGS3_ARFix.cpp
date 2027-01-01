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
    constexpr wchar_t gameExecutable[] = L"METAL GEAR SOLID3.exe";

    enum class HudLayout { Centered = 0, Edges = 1, CenteredOnUltrawide = 2 };

    struct Settings
    {
        bool removeBars = true;
        bool adjustHud = true;
        bool skipIntro = true;
        bool keepSpeed = true;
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
        "48 8D 05 ?? ?? ?? ?? 0F 57 C0 48 0F 44 C1 F3 0F 10 48 ";

    SafetyHookInline horizontalHook, verticalHook;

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
    }
}

namespace Hud
{
    enum PacketType : std::uint8_t
    {
        Line = 0x01, Triangle, Quad, Rectangle, Sprite, TexturedQuad, Strip, TexturedStrip, TexturedList,
        Scissor = 0x0A, SetScale, SetUnit, Block = 0x0E, SetTarget, SetDepth = 0x11, SetTexture = 0x13, SetTextTexture, SetMatrix = 0x16, SetScreenCopy = 0x19, Callback = 0x1E, End = 0x22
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
        float unit[4];
        float rowX[4];
        float rowY[4];
        float unused[8];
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

    struct Widget { Box box; Shift shift; };
    struct Corner { float color[4], texture[2], x, y; };
    struct Panel { int left, top, width, height; };
    struct Register { std::uint16_t x, y; std::uint32_t depth; std::uint64_t name; };

    constexpr char dispatchPattern[] = "0F B6 C0 83 F8 1E 0F 87 ?? ?? ?? ?? 41 8B 8C 87";
    constexpr char savedPicturePattern[] = "48 8D 4B 60 48 8D 15 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 87 A4 00 00 00";
    constexpr std::size_t savedPictureOffset = 7, savedTextureOffset = 0x20;
    constexpr int textureOffset = 0x30;
    constexpr char commandPattern[] = "41 8B 06 FF C8 83 F8 3C 0F 87";
    constexpr std::size_t commandReadyOffset = 22;
    constexpr char setScalePattern[] = "F3 0F 11 0D ?? ?? ?? ?? F3 0F 10 47 10 F3 0F 5C 47 08 F3 0F 5E D0";
    constexpr char labelPattern[] = "44 0F 10 55 B0 44 0F 10 4D A0 F3 0F 10 7C 24 58";
    constexpr char shapePattern[] = "49 8B D6 48 8B CF E8 ?? ?? ?? ?? 48 8B F8 E9";
    constexpr std::size_t shapeDrawnOffset = 11;
    constexpr float subpixels = 16.0f;
    constexpr char panelPattern[] = "0F 4F C2 48 8D 54 24 40 89 45 9C E8";
    constexpr std::size_t panelReadyOffset = 11;
    constexpr std::intptr_t panelOffset = -0x70;
    constexpr int canvasWidth = 512, canvasHeight = 448;
    constexpr std::intptr_t firstCornerOffset = -0x60, secondCornerOffset = 0x40;
    constexpr float labelCenter = 2048.0f, labelHalfWidth = 256.0f, labelHalfHeight = 224.0f;
    constexpr int firstVertexColorOffset = 0x14;
    constexpr float screenEdge = 0.99f;
    constexpr float widgetMargin = 0.45f, tallestWidget = 0.8f;
    constexpr float smallestWidth = 1e-4f;
    constexpr float turnsToRadians = 3.14159265f / 2048.0f;
    constexpr std::uint8_t opaque = 0x80;
    constexpr int longestSection = 4096;
    constexpr ULONGLONG menuMemory = 100;
    constexpr float sameBox = 1e-3f;
    constexpr int longestSunTest = 24;

    SafetyHookMid commandHook, dispatchHook, labelHook, panelHook, shapeHook, shapeDrawnHook;
    Constants* constants = nullptr;
    Scale gameScale{}, fittedScale{};
    Offset gameOffset{}, fittedOffset{};
    Shift sectionShift;
    bool scaleChanged = true;
    bool drawsScreenCopy = false, drawsSavedPicture = false;
    void* const* savedPicture = nullptr;
    bool drawsPanel = false, drawsSun = false, drawsForCopy = false;
    ULONGLONG menuSeen = 0, centeredSeen = 0, centeredSince = 0;
    std::vector<Mask> masks;
    std::vector<std::pair<Register*, Register>> movedCorners;
    std::array<Widget, 64> widgets;
    std::size_t newestWidget = 0;

    template <typename T>
    T Read(const std::uint8_t* packet, int offset)
    {
        T value;
        std::memcpy(&value, packet + offset, sizeof(value));
        return value;
    }

    int VertexCount(const std::uint8_t* packet)
    {
        return Read<int>(packet, 4);
    }

    int Size(const std::uint8_t* packet)
    {
        switch (*packet)
        {
        case Line: case Triangle: case Sprite: case TexturedQuad: case SetScale: case Block: return 0x20;
        case Quad: return 0x30;
        case Strip: case TexturedStrip: case TexturedList: return 0x10 + VertexCount(packet) * 0x10;
        case SetTexture: return 0xD0;
        case SetTextTexture: return 0xE0;
        case Callback: return 0x20 + Read<int>(packet, 0x10);
        default: return 0x10;
        }
    }

    Box Bounds(const std::uint8_t* packet, const Constants& state)
    {
        Box box;
        const auto add = [&](int x, int y)
        {
            box.Add((state.rowX[0] * x + state.rowX[1] * y + state.rowX[3]) * state.unit[0] * state.scale.x + state.offset.x,
                (state.rowY[0] * x + state.rowY[1] * y + state.rowY[3]) * state.unit[1] * state.scale.y + state.offset.y);
        };
        const auto addPoints = [&](int first, int stride, int count)
        {
            for (int i = 0; i < count; ++i)
                add(Read<std::int16_t>(packet, first + i * stride), Read<std::int16_t>(packet, first + i * stride + 2));
        };
        const auto addRectangle = [&](int corner, int size)
        {
            const int x = Read<std::int16_t>(packet, corner), y = Read<std::int16_t>(packet, corner + 2);
            add(x, y);
            add(x + Read<std::int16_t>(packet, size), y + Read<std::int16_t>(packet, size + 2));
        };
        switch (*packet)
        {
        case Line: addPoints(0x08, 8, 2); break;
        case Triangle: addPoints(0x08, 8, 3); break;
        case Quad: addPoints(0x08, 8, 4); break;
        case Rectangle: addRectangle(0x08, 0x0C); break;
        case Sprite: addRectangle(0x0C, 0x14); break;
        case TexturedQuad: addPoints(0x10, 4, 4); break;
        case Strip: case TexturedStrip: case TexturedList: addPoints(0x1C, 0x10, VertexCount(packet)); break;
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
        switch (*packet)
        {
        case SetScale:
        {
            const float left = Read<float>(packet, 0x04), top = Read<float>(packet, 0x08);
            const float right = Read<float>(packet, 0x0C), bottom = Read<float>(packet, 0x10);
            state.scale.x = 2.0f / (right - left);
            state.scale.y = -2.0f / (bottom - top);
            state.offset.x = -0.5f * (left + right) * state.scale.x + Read<float>(packet, 0x14);
            state.offset.y = -0.5f * (top + bottom) * state.scale.y + Read<float>(packet, 0x18);
            break;
        }
        case SetUnit:
            state.unit[0] = Read<float>(packet, 0x04);
            state.unit[1] = Read<float>(packet, 0x08);
            break;
        case SetMatrix:
        {
            const float angle = static_cast<float>(Read<std::int16_t>(packet, 0x08)) * turnsToRadians;
            const float size = static_cast<float>(Read<std::int16_t>(packet, 0x0A)) / 256.0f;
            state.rowX[0] = state.rowY[1] = std::cos(angle) * size;
            state.rowX[1] = std::sin(angle) * size;
            state.rowY[0] = -state.rowX[1];
            state.rowX[3] = Read<std::int16_t>(packet, 0x04);
            state.rowY[3] = Read<std::int16_t>(packet, 0x06);
            break;
        }
        default: break;
        }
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
        const auto color = Read<std::uint32_t>(packet, firstVertexColorOffset);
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

    Shift PlaceSection(const std::uint8_t* packet)
    {
        Constants state = *constants;
        Box box;
        Mask mask;
        bool hidesGame = false, drawsText = false, isText = true;
        masks.clear();
        Apply(packet, state);
        packet += Size(packet);
        for (int i = 0; i < longestSection && *packet != End && *packet != SetScale; ++i, packet += Size(packet))
        {
            Apply(packet, state);
            if (*packet == SetTexture || *packet == SetTextTexture)
                drawsText = *packet == SetTextTexture;
            if (const auto bounds = Bounds(packet, state); IsDrawn(bounds))
            {
                box.Add(bounds);
                isText &= drawsText;
                hidesGame |= *packet == Rectangle && packet[7] >= opaque && CoversWidth(bounds) && CoversHeight(bounds);
                if (*packet >= Strip && *packet <= TexturedList)
                    AddToMask(mask, packet, bounds);
                else
                    mask = {};
            }
        }
        if (!IsDrawn(box))
            return {};
        const auto now = GetTickCount64();
        if (hidesGame)
            menuSeen = now;
        const bool usesEdges = settings.layout == HudLayout::Edges
            || (settings.layout == HudLayout::CenteredOnUltrawide && Screen::FitHeight() < 1.0f);
        if (!usesEdges || now - menuSeen < menuMemory)
            return {};
        const bool isCentered = isText && box.left < 0.0f && box.right > 0.0f;
        const Shift shift{ isCentered || CoversWidth(box) ? 0.0f : Toward(box.left, box.right, 1.0f - Screen::FitWidth()),
            box.top - box.bottom > tallestWidget ? 0.0f : Toward(box.bottom, box.top, 1.0f - Screen::FitHeight()) };
        if (!CoversWidth(box) || !CoversHeight(box))
        {
            newestWidget = (newestWidget + 1) % widgets.size();
            widgets[newestWidget] = { box, shift };
        }
        return shift;
    }

    Shift ShiftAt(float x, float y)
    {
        for (std::size_t age = 0; age < widgets.size(); ++age)
        {
            const auto& [box, shift] = widgets[(newestWidget + widgets.size() - age) % widgets.size()];
            if (x >= box.left && x <= box.right && y >= box.bottom && y <= box.top)
                return shift;
        }
        return {};
    }

    bool IsMenuOpen() { return GetTickCount64() - menuSeen < menuMemory; }

    bool IsParked(float low, float high) { return IsMenuOpen() && (low >= screenEdge || high <= -screenEdge); }

    bool IsPanel(const std::uint8_t* packet)
    {
        return IsMenuOpen() && (Read<std::uint16_t>(packet, 0x08) < canvasWidth || Read<std::uint16_t>(packet, 0x0A) < canvasHeight);
    }

    void PlacePanel(SafetyHookContext& context)
    {
        if (!drawsPanel)
            return;
        auto& panel = *reinterpret_cast<Panel*>(context.rbp + panelOffset);
        const auto place = [](int& start, int& size, int screen, float fit)
        {
            const float center = static_cast<float>(screen) / 2.0f;
            start = static_cast<int>(std::lround(center + (static_cast<float>(start) - center) * fit));
            size = std::max(1, static_cast<int>(std::lround(static_cast<float>(size) * fit)));
        };
        place(panel.left, panel.width, static_cast<int>(context.rbx), Screen::FitWidth());
        place(panel.top, panel.height, static_cast<int>(context.r9), Screen::FitHeight());
    }

    void PlaceLabel(SafetyHookContext& context)
    {
        if (drawsForCopy)
            return;
        const auto first = reinterpret_cast<Corner*>(context.rbp + firstCornerOffset);
        const auto second = reinterpret_cast<Corner*>(context.rsp + secondCornerOffset);
        if (std::abs(second->x - first->x) >= 2.0f * labelHalfWidth * screenEdge)
            return;
        const auto [left, right] = std::minmax({ (first->x - labelCenter) / labelHalfWidth, (second->x - labelCenter) / labelHalfWidth });
        if (IsParked(left, right))
            return;
        const auto shift = ShiftAt(((first->x + second->x) / 2.0f - labelCenter) / labelHalfWidth,
            (labelCenter - (first->y + second->y) / 2.0f) / labelHalfHeight);
        for (const auto corner : { first, second })
        {
            corner->x = labelCenter + (corner->x - labelCenter) * Screen::FitWidth() + shift.x * labelHalfWidth;
            corner->y = labelCenter + (corner->y - labelCenter) * Screen::FitHeight() - shift.y * labelHalfHeight;
        }
    }

    bool IsCorner(const Register& each)
    {
        return each.name == 0x04 || each.name == 0x05 || each.name == 0x0C || each.name == 0x0D;
    }

    void PlaceShape(SafetyHookContext& context)
    {
        movedCorners.clear();
        if (drawsForCopy)
            return;
        const auto first = reinterpret_cast<Register*>(context.rdi), last = reinterpret_cast<Register*>(context.r14);
        Box box;
        for (auto each = first; each < last && (each == first || each->name != 0); ++each)
        {
            if (!IsCorner(*each))
                continue;
            movedCorners.emplace_back(each, *each);
            box.Add((static_cast<float>(each->x) / subpixels - labelCenter) / labelHalfWidth, (labelCenter - static_cast<float>(each->y) / subpixels) / labelHalfHeight);
        }
        const bool reachesSide = box.left <= -screenEdge || box.right >= screenEdge, reachesTopOrBottom = box.bottom <= -screenEdge || box.top >= screenEdge;
        const auto shift = ShiftAt((box.left + box.right) / 2.0f, (box.bottom + box.top) / 2.0f);
        const auto place = [](std::uint16_t value, float fit, float move)
        {
            return static_cast<std::uint16_t>(std::lround((labelCenter + (static_cast<float>(value) / subpixels - labelCenter) * fit + move) * subpixels));
        };
        for (const auto& [corner, original] : movedCorners)
        {
            if (!reachesSide)
                corner->x = place(original.x, Screen::FitWidth(), shift.x * labelHalfWidth);
            if (!reachesTopOrBottom)
                corner->y = place(original.y, Screen::FitHeight(), -shift.y * labelHalfHeight);
        }
    }

    void RestoreShape(SafetyHookContext&)
    {
        for (const auto& [corner, original] : movedCorners)
            *corner = original;
        movedCorners.clear();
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
        if (*packet <= Rectangle || *packet == Strip)
            return true;
        return *packet == Sprite && !IsCenteredPicture(box) && packet[7] < opaque && (CoversWidth(box) || CoversHeight(box));
    }

    bool IsCornerPicture(const std::uint8_t* packet, const Box& box)
    {
        const bool touchesSide = box.left <= -screenEdge || box.right >= screenEdge;
        const bool touchesTopOrBottom = box.bottom <= -screenEdge || box.top >= screenEdge;
        return *packet == Sprite && packet[7] < opaque && touchesSide && touchesTopOrBottom && !CoversWidth(box) && !CoversHeight(box) && IsMenuOpen();
    }

    Axis Attach(float low, float high, float fit, float scale, float offset)
    {
        const float edge = low <= -screenEdge ? low : high;
        return { scale * fit, edge + (offset - edge) * fit };
    }

    void NoteTexture(const std::uint8_t* packet)
    {
        switch (*packet)
        {
        case SetScreenCopy: case SetTarget: drawsScreenCopy = true; break;
        case SetTexture: case SetTextTexture:
            drawsScreenCopy = false;
            drawsSavedPicture = *packet == SetTexture && savedPicture && *savedPicture && Read<void*>(packet, textureOffset) == *savedPicture;
            break;
        default: break;
        }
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

    bool IsSun(const std::uint8_t* packet)
    {
        bool testsDepth = false;
        for (int i = 0; i < longestSunTest; ++i)
        {
            packet += Size(packet);
            if (*packet == Callback)
                return testsDepth;
            if (*packet == Scissor || *packet == SetScale || *packet == End)
                return false;
            testsDepth |= *packet == SetDepth;
        }
        return false;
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

    bool IsTextured(const std::uint8_t* packet)
    {
        return *packet == Sprite || *packet == TexturedQuad || *packet == TexturedStrip || *packet == TexturedList;
    }

    void BeforePacket(SafetyHookContext& context)
    {
        const auto packet = reinterpret_cast<const std::uint8_t*>(context.rdi);
        if (drawsForCopy)
            return;
        if (*packet == SetScale)
        {
            sectionShift = PlaceSection(packet);
            scaleChanged = true;
            drawsSun = IsSun(packet);
            return;
        }
        if (*packet == Scissor)
            drawsPanel = IsPanel(packet);
        NoteTexture(packet);
        if (scaleChanged || !IsPlaced(fittedScale, fittedOffset))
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
        const bool isLayer = IsLayer(packet, box);
        const bool isEffect = IsTextured(packet) && (drawsScreenCopy || (drawsSavedPicture && CoversWidth(box) && CoversHeight(box)));
        if (drawsPanel || drawsSun || IsMask(packet) || isEffect || (!isLayer && IsParked(box.left, box.right)))
        {
            SetPlacement(gameScale, gameOffset);
            return;
        }
        const bool isCornerPicture = IsCornerPicture(packet, box);
        const auto x = isCornerPicture ? Attach(box.left, box.right, Screen::FitWidth(), gameScale.x, gameOffset.x)
                                       : Fit(box.left, box.right, Screen::FitWidth(), sectionShift.x, isLayer, gameScale.x, gameOffset.x);
        const auto y = isCornerPicture ? Attach(box.bottom, box.top, Screen::FitHeight(), gameScale.y, gameOffset.y)
                                       : Fit(box.bottom, box.top, Screen::FitHeight(), sectionShift.y, isLayer, gameScale.y, gameOffset.y);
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
        constants = reinterpret_cast<Constants*>(Host::Target<std::uint8_t>(setScale + 4) - offsetof(Constants, scale));
        dispatchHook = safetyhook::create_mid(dispatch, BeforePacket);
        if (const auto command = Host::FindOnly("Commands", commandPattern))
            commandHook = safetyhook::create_mid(command + commandReadyOffset, BeforeCommand);
        if (const auto saved = Host::FindOnly("Saved picture", savedPicturePattern))
            savedPicture = reinterpret_cast<void* const*>(Host::Target<std::uint8_t>(saved + savedPictureOffset) + savedTextureOffset);
        if (const auto label = Host::FindOnly("Labels", labelPattern))
            labelHook = safetyhook::create_mid(label, PlaceLabel);
        if (const auto shape = Host::FindOnly("Shapes", shapePattern))
        {
            shapeHook = safetyhook::create_mid(shape, PlaceShape);
            shapeDrawnHook = safetyhook::create_mid(shape + shapeDrawnOffset, RestoreShape);
        }
        if (const auto panel = Host::FindOnly("Panels", panelPattern))
            panelHook = safetyhook::create_mid(panel + panelReadyOffset, PlacePanel);
    }
}

namespace Graphics
{
    constexpr std::size_t createSamplerIndex = 23;
    constexpr char lastPictureStrengthPattern[] = "C1 E2 18 81 CA 80 80 80 00 48 8B 48 48 48 83 C1 70";
    constexpr char cutsceneBlurStrengthPattern[] = "C1 E7 18 0B BB 50 01 00 00";
    constexpr std::array<std::uint8_t, 3> clearLastPicture{ 0x83, 0xE2, 0x00 }, clearCutsceneBlur{ 0x83, 0xE7, 0x00 };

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

    void HideBlur()
    {
        if (const auto strength = Host::FindOnly("Motion blur", lastPictureStrengthPattern))
            Memory::Write(strength, clearLastPicture);
        if (const auto strength = Host::FindOnly("Cutscene blur", cutsceneBlurStrengthPattern))
            Memory::Write(strength, clearCutsceneBlur);
    }

    void Install()
    {
        if (!settings.blurMotion)
            HideBlur();
        if (settings.anisotropicFiltering > 0)
            Screen::ReplaceImport(L"d3d11.dll", "D3D11CreateDevice", createDevice, &CreateDevice);
    }
}

namespace Speed
{
    constexpr char frameTimePattern[] = "F3 0F 11 15 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 75 05";
    constexpr char halfRateTickPattern[] = "E8 ?? ?? ?? ?? 03 C0 89 05 ?? ?? ?? ?? 48 8B 43 08";
    constexpr char fullRateTickPattern[] = "E8 ?? ?? ?? ?? 48 8B 1D ?? ?? ?? ?? 89 05 ?? ?? ?? ?? EB";
    constexpr std::size_t callSize = 5, tickOffset = 9;
    constexpr float timePerPicture = 2.0f, steadyMargin = 0.1f;
    constexpr int mostTicks = 3;

    SafetyHookMid frameTimeHook, halfRateHook, fullRateHook;
    int* tickLength = nullptr;
    int ticks = 1;
    float owed = 0.0f;

    void CountTicks(SafetyHookContext& context)
    {
        const auto pictures = context.xmm2.f32[0] / timePerPicture;
        owed += std::abs(pictures - 1.0f) < steadyMargin ? 1.0f : pictures;
        const auto due = std::clamp(static_cast<int>(std::lround(owed)), 1, mostTicks);
        owed = std::clamp(owed - due, -1.0f, 1.0f);
        *tickLength = *tickLength / ticks * due;
        ticks = due;
    }

    void ScaleTick(SafetyHookContext& context)
    {
        context.rax = static_cast<std::uint32_t>(context.rax) * ticks;
    }

    void Install()
    {
        const auto frameTime = Host::FindOnly("Frame time", frameTimePattern);
        const auto halfRateTick = Host::FindOnly("Half rate tick", halfRateTickPattern);
        const auto fullRateTick = Host::FindOnly("Full rate tick", fullRateTickPattern);
        if (!frameTime || !halfRateTick || !fullRateTick)
            return;
        tickLength = Host::Target<int>(halfRateTick + tickOffset);
        frameTimeHook = safetyhook::create_mid(frameTime, CountTicks);
        halfRateHook = safetyhook::create_mid(halfRateTick + callSize, ScaleTick);
        fullRateHook = safetyhook::create_mid(fullRateTick + callSize, ScaleTick);
    }
}

namespace Idle
{
    constexpr char waitPattern[] = "48 83 EC 28 E8 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 74 ?? F2 0F 10 0D";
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
        inipp::get_value(ini.sections["Speed"], "KeepGameSpeed", settings.keepSpeed);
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
        logFile->info("AspectRatio {} Resolution {}x{} FOV {} Skip {} KeepGameSpeed {} 60fpsFix {} MotionBlur {} Filtering {} HUD {} Layout {}", settings.removeBars, settings.width,
            settings.height, settings.fieldOfView, settings.skipIntro, settings.keepSpeed, settings.removeWaits, settings.blurMotion, settings.anisotropicFiltering, settings.adjustHud, layout);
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
        if (settings.keepSpeed)
            Speed::Install();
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
