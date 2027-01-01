#include "stdafx.h"
#include "helper.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <d3d9.h>
#include <intrin.h>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>

namespace
{
    constexpr float kNativeWidth = 1280.0f;
    constexpr float kNativeHeight = 720.0f;
    constexpr float kNativeAspect = kNativeWidth / kNativeHeight;
    constexpr wchar_t kGameExe[] = L"ffxiiiimg.exe";

    HMODULE g_game = nullptr;
    std::filesystem::path g_folder;

    struct Size
    {
        int width = 0;
        int height = 0;

        float Aspect() const { return static_cast<float>(width) / static_cast<float>(height); }
    };

    struct Box
    {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };
}

namespace Settings
{
    Size resolution;
    bool borderless = true;
    float hudMaxRatio = kNativeAspect;
    bool subtitlesAtEdge = true;
    bool skipIntro = true;

    float ParseHudRatio(const std::string& text)
    {
        float width = 0.0f;
        float height = 1.0f;
        if (sscanf_s(text.c_str(), "%f:%f", &width, &height) < 1 || width < 0.0f || height <= 0.0f)
            return kNativeAspect;
        return width == 0.0f ? std::numeric_limits<float>::infinity() : std::max(kNativeAspect, width / height);
    }

    void Load()
    {
        std::ifstream file(g_folder / "FF13_ARFix.ini");
        inipp::Ini<char> ini;
        ini.parse(file);
        inipp::get_value(ini.sections["Resolution"], "Width", resolution.width);
        inipp::get_value(ini.sections["Resolution"], "Height", resolution.height);
        inipp::get_value(ini.sections["Window"], "Borderless", borderless);
        std::string ratio;
        inipp::get_value(ini.sections["HUD"], "MaxRatio", ratio);
        hudMaxRatio = ParseHudRatio(ratio);
        inipp::get_value(ini.sections["HUD"], "SubtitlesAtEdge", subtitlesAtEdge);
        inipp::get_value(ini.sections["Intro"], "Skip", skipIntro);
        spdlog::info("Settings: {}x{}, borderless {}, HUD up to {:.3f}, subtitles at edge {}, skip intro {}.", resolution.width, resolution.height, borderless, hudMaxRatio, subtitlesAtEdge, skipIntro);
    }
}

namespace Code
{
    struct Range
    {
        std::uint8_t* begin = nullptr;
        std::uint8_t* end = nullptr;

        bool Contains(const void* address) const { return address >= begin && address < end; }
    };

    Range Section(const char* name)
    {
        auto* base = reinterpret_cast<std::uint8_t*>(g_game);
        auto* headers = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
        auto* section = IMAGE_FIRST_SECTION(headers);
        for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
            if (strncmp(reinterpret_cast<const char*>(section->Name), name, IMAGE_SIZEOF_SHORT_NAME) == 0)
                return { base + section->VirtualAddress, base + section->VirtualAddress + section->Misc.VirtualSize };
        return {};
    }

    std::uintptr_t Offset(const void* address)
    {
        return reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(g_game);
    }

    std::vector<std::uint8_t*> FindAll(const char* pattern, Range range)
    {
        const auto bytes = Memory::PatternToBytes(pattern);
        std::vector<std::uint8_t*> found;
        for (auto* at = range.begin; at + bytes.size() <= range.end; ++at)
        {
            std::size_t matched = 0;
            while (matched < bytes.size() && (bytes[matched] == -1 || bytes[matched] == at[matched]))
                ++matched;
            if (matched == bytes.size())
                found.push_back(at);
        }
        return found;
    }

    std::uint8_t* Find(const char* name, const char* pattern)
    {
        const auto found = FindAll(pattern, Section(".text"));
        if (found.size() != 1)
        {
            spdlog::error("{}: {} matches instead of 1.", name, found.size());
            return nullptr;
        }
        spdlog::info("{} at +{:x}.", name, Offset(found.front()));
        return found.front();
    }

    std::uint8_t* CallTarget(std::uint8_t* call)
    {
        return *call == 0xE8 ? Memory::GetRelativeAddr(call + 1) : nullptr;
    }

    template <typename T>
    T Read(const std::uint8_t* at)
    {
        T value;
        memcpy(&value, at, sizeof(T));
        return value;
    }

    template <typename Function>
    bool Hook(const char* name, SafetyHookInline& hook, std::uint8_t* target, Function detour)
    {
        if (target)
            hook = safetyhook::create_inline(target, detour);
        if (!hook)
            spdlog::error("{} was not hooked.", name);
        return static_cast<bool>(hook);
    }
}

namespace UnpatchedExe
{
    constexpr char kName[] = "untouched.exe";
    constexpr char kGameExeName[] = "ffxiiiimg.exe";

    std::filesystem::path unpatched;
    SafetyHookInline openFileHook;
    SafetyHookInline openFileWideHook;

    bool EndsWithGameExe(std::string_view path)
    {
        const std::string_view name = kGameExeName;
        return path.size() >= name.size() && _strnicmp(path.data() + path.size() - name.size(), name.data(), name.size()) == 0;
    }

    bool EndsWithGameExe(std::wstring_view path)
    {
        const std::wstring_view name = kGameExe;
        return path.size() >= name.size() && _wcsnicmp(path.data() + path.size() - name.size(), name.data(), name.size()) == 0;
    }

    HANDLE WINAPI OpenFileWide(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE pattern)
    {
        if (path && EndsWithGameExe(std::wstring_view(path)))
            path = unpatched.c_str();
        return openFileWideHook.unsafe_stdcall<HANDLE>(path, access, share, security, disposition, flags, pattern);
    }

    HANDLE WINAPI OpenFile(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE pattern)
    {
        if (path && EndsWithGameExe(std::string_view(path)))
            return OpenFileWide(unpatched.c_str(), access, share, security, disposition, flags, pattern);
        return openFileHook.unsafe_stdcall<HANDLE>(path, access, share, security, disposition, flags, pattern);
    }

    IMAGE_NT_HEADERS* LoadedHeaders()
    {
        auto* base = reinterpret_cast<std::uint8_t*>(g_game);
        return reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    }

    std::optional<IMAGE_NT_HEADERS> ReadHeaders()
    {
        std::ifstream file(unpatched, std::ios::binary);
        IMAGE_DOS_HEADER start{};
        IMAGE_NT_HEADERS headers{};
        file.read(reinterpret_cast<char*>(&start), sizeof(start));
        file.seekg(start.e_lfanew);
        file.read(reinterpret_cast<char*>(&headers), sizeof(headers));
        if (!file || headers.FileHeader.TimeDateStamp != LoadedHeaders()->FileHeader.TimeDateStamp)
            return std::nullopt;
        return headers;
    }

    void ShowToSteam()
    {
        unpatched = g_folder / kName;
        if (!std::filesystem::exists(unpatched))
            return;
        const auto original = ReadHeaders();
        if (!original)
        {
            spdlog::error("{} is not the same version as the game.", kName);
            return;
        }
        auto* loaded = LoadedHeaders();
        Memory::Write(reinterpret_cast<std::uint8_t*>(&loaded->FileHeader.Characteristics), original->FileHeader.Characteristics);
        Memory::Write(reinterpret_cast<std::uint8_t*>(&loaded->OptionalHeader.CheckSum), original->OptionalHeader.CheckSum);

        const auto system = GetModuleHandleW(L"kernelbase.dll");
        const auto find = [system](const char* name) { return reinterpret_cast<std::uint8_t*>(GetProcAddress(system, name)); };
        if (Code::Hook("File opening", openFileWideHook, find("CreateFileW"), OpenFileWide) && Code::Hook("File opening", openFileHook, find("CreateFileA"), OpenFile))
            spdlog::info("Using {} for the Steam check.", kName);
    }
}

namespace Screen
{
    Size size;
    float inverseAspect = 1.0f / kNativeAspect;
    float visibleX = 1.0f;
    float visibleY = 1.0f;

    Size MonitorSize()
    {
        MONITORINFO info{ .cbSize = sizeof(MONITORINFO) };
        GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &info);
        return { info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top };
    }

    void Choose()
    {
        const bool chosen = Settings::resolution.width > 0 && Settings::resolution.height > 0;
        size = chosen ? Settings::resolution : MonitorSize();
        inverseAspect = 1.0f / size.Aspect();
        visibleX = std::max(1.0f, size.Aspect() / kNativeAspect);
        visibleY = std::max(1.0f, kNativeAspect / size.Aspect());
        spdlog::info("Resolution {}x{}.", size.width, size.height);
    }

    float PixelsPerUnit()
    {
        return std::min(size.width / kNativeWidth, size.height / kNativeHeight);
    }
}

namespace Resolution
{
    SafetyHookInline commandLineHook;
    std::string commandLine;

    std::string WithoutOption(std::string line, const std::string& option)
    {
        for (auto start = line.find(option); start != std::string::npos; start = line.find(option))
            line.erase(start, line.find(' ', start) - start);
        return line;
    }

    void ReplaceLauncherChoice(const char* original)
    {
        commandLine = WithoutOption(WithoutOption(original, "-Width="), "-Height=");
        if (Settings::borderless)
            commandLine = WithoutOption(commandLine, "-FullScreenMode=");
        commandLine += " -Width=" + std::to_string(Screen::size.width) + " -Height=" + std::to_string(Screen::size.height);
        spdlog::info("Command line: {}", commandLine);
    }

    std::size_t CompareLength(const std::uint8_t* at)
    {
        const auto isNative = [](std::int32_t value) { return value == 1280 || value == 720; };
        if (at[0] == 0x81 && at[1] == 0x3D && isNative(Code::Read<std::int32_t>(at + 6)))
            return 10;
        if (at[0] == 0x81 && at[1] >= 0xF8 && isNative(Code::Read<std::int32_t>(at + 2)))
            return 6;
        if (at[0] == 0x3D && isNative(Code::Read<std::int32_t>(at + 1)))
            return 5;
        return 0;
    }

    bool AllowSizesThatShareOneSideWithTheOriginal()
    {
        constexpr std::uint8_t kJumpIfEqual = 0x74;
        constexpr int kExpectedJumps = 14;
        constexpr std::ptrdiff_t kReach = 0x20;

        auto* setter = Code::Find("Resolution setter", "8B 44 24 04 8B 4C 24 08 A3 ?? ?? ?? ?? 89 0D ?? ?? ?? ?? C3");
        if (!setter)
            return false;
        const auto widthAddress = Code::Read<std::uint32_t>(setter + 9);
        const auto text = Code::Section(".text");

        std::vector<std::uint8_t*> jumps;
        for (auto* at = text.begin; at + kReach + 16 < text.end; ++at)
        {
            if (Code::Read<std::uint32_t>(at) != widthAddress)
                continue;
            for (auto* compare = at - 2; compare < at + kReach; ++compare)
                if (const auto length = CompareLength(compare); length && compare[length] == kJumpIfEqual)
                    if (std::ranges::find(jumps, compare + length) == jumps.end())
                        jumps.push_back(compare + length);
        }
        if (jumps.size() != kExpectedJumps)
        {
            spdlog::error("Resolution checks: {} found instead of {}.", jumps.size(), kExpectedJumps);
            return false;
        }
        for (auto* jump : jumps)
            Memory::PatchBytes(jump, "\x90\x90", 2);
        return true;
    }

    bool FitPictureToScreen()
    {
        constexpr std::ptrdiff_t kConstantOperand = 4;
        auto* first = Code::Find("Picture shape", "F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 40 20 8B 4D F4 C7 41");
        auto* second = Code::Find("Display shape", "F3 0F 10 05 ?? ?? ?? ?? F3 0F 11 40 2C 8B 4D F4 C7 41");
        if (!first || !second)
            return false;
        for (auto* site : { first, second })
            Memory::Write(site + kConstantOperand, &Screen::inverseAspect);
        return true;
    }

    bool RoundPictureSizeToNearest()
    {
        constexpr std::ptrdiff_t kConversionOpcode = 2;
        auto* height = Code::Find("Picture height", "F3 0F 2C DA 2B D3 33 F6");
        auto* width = Code::Find("Picture width", "F3 0F 2C C2 2B E8 D1 ED");
        if (!height || !width)
            return false;
        for (auto* truncation : { height, width })
            Memory::PatchBytes(truncation + kConversionOpcode, "\x2D", 1);
        return true;
    }

    bool Install()
    {
        return AllowSizesThatShareOneSideWithTheOriginal() && FitPictureToScreen() && RoundPictureSizeToNearest();
    }
}

namespace Window
{
    decltype(&CreateWindowExA) createWindow = nullptr;

    RECT Placement()
    {
        const Size monitor = Screen::MonitorSize();
        const double shrink = std::min({ 1.0, static_cast<double>(monitor.width) / Screen::size.width, static_cast<double>(monitor.height) / Screen::size.height });
        const int width = static_cast<int>(std::lround(Screen::size.width * shrink));
        const int height = static_cast<int>(std::lround(Screen::size.height * shrink));
        return { (monitor.width - width) / 2, (monitor.height - height) / 2, width, height };
    }

    HWND WINAPI Create(DWORD extendedStyle, LPCSTR className, LPCSTR title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter)
    {
        const bool isGameWindow = !IS_INTRESOURCE(className) && strstr(className, "Framework.MainWindow");
        if (isGameWindow)
        {
            const RECT place = Placement();
            style = WS_POPUP | WS_CLIPSIBLINGS;
            extendedStyle = WS_EX_APPWINDOW;
            x = place.left;
            y = place.top;
            width = place.right;
            height = place.bottom;
            spdlog::info("Borderless window {}x{} at {},{}.", width, height, x, y);
        }
        return createWindow(extendedStyle, className, title, style, x, y, width, height, parent, menu, instance, parameter);
    }

    void Install()
    {
        if (!Settings::borderless)
            return;
        createWindow = reinterpret_cast<decltype(createWindow)>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "CreateWindowExA"));
        if (!Memory::HookIAT(g_game, "USER32.dll", createWindow, Create))
            spdlog::error("The game window stays as the launcher sets it.");
    }
}

namespace Camera
{
    SafetyHookInline perspectiveHook;

    float* __cdecl Perspective(float* matrix, float verticalAngle, float aspect, float nearPlane, float farPlane)
    {
        constexpr float kTolerance = 0.002f;
        if (std::abs(aspect - kNativeAspect) < kTolerance)
        {
            verticalAngle = 2.0f * std::atan(std::tan(verticalAngle * 0.5f) * Screen::visibleY);
            aspect = Screen::size.Aspect();
        }
        return perspectiveHook.unsafe_call<float*>(matrix, verticalAngle, aspect, nearPlane, farPlane);
    }

    bool Install()
    {
        return Code::Hook("Camera", perspectiveHook, Code::Find("Camera", "55 8B EC 81 EC 08 03 00 00 F3"), Perspective);
    }
}

namespace Graphics
{
    struct GameDevice
    {
        void* table;
        void* unknown;
        IDirect3DDevice9* realDevice;
    };
    GameDevice** device = nullptr;

    IDirect3DDevice9* Device()
    {
        return device && *device ? (*device)->realDevice : nullptr;
    }
}

namespace Interface
{
    enum class Edge
    {
        Low = -1,
        Center = 0,
        High = 1,
    };

    struct Placement
    {
        Edge horizontal = Edge::Center;
        Edge vertical = Edge::Center;
        bool clipped = false;
        bool stretched = false;
    };

    struct NamedPart
    {
        std::string_view name;
        Placement placement;
    };

    constexpr Placement kBottomLeft{ Edge::Low, Edge::Low };
    constexpr Placement kBottomRight{ Edge::High, Edge::Low };
    constexpr Placement kTopRight{ Edge::High, Edge::High };
    constexpr Placement kBottom{ .vertical = Edge::Low, .clipped = true };
    constexpr Placement kTop{ .vertical = Edge::High, .clipped = true };
    constexpr Placement kPage{ .clipped = true };
    constexpr Placement kScreenEffect{ .stretched = true };

    constexpr std::array kHudParts{
        NamedPart{ "#BtlTopCmd", kBottomLeft },
        NamedPart{ "#BtlCmdStk", kBottomLeft },
        NamedPart{ "#BtlAblList", kBottomLeft },
        NamedPart{ "#BtlTgtList", kBottomLeft },
        NamedPart{ "#BtlItem", kBottomLeft },
        NamedPart{ "#BtlForma", kBottomLeft },
        NamedPart{ "#BtlOptName", kBottomLeft },
        NamedPart{ "#BtlOptInfo", kBottomLeft },
        NamedPart{ "#items", kBottomLeft },
        NamedPart{ "#BtlHpAtb", kBottomRight },
        NamedPart{ "#BtlTpGauge", kBottomRight },
        NamedPart{ "#BtlDpGauge", kBottomRight },
    };

    constexpr std::size_t kClassCount = 111;
    constexpr std::size_t kBattleResults = 15;
    constexpr std::size_t kSubtitles = 22;
    constexpr std::size_t kCursor = 33;
    constexpr std::size_t kHelpLine = 36;
    constexpr std::size_t kFirstMenu = 38;
    constexpr std::size_t kMenuBackground = 67;
    constexpr std::size_t kMessageWindow = 80;
    constexpr std::size_t kMinimap = 85;
    constexpr std::size_t kLastMenu = 95;

    using Matrix = std::array<float, 16>;

    SafetyHookInline matrixHook;
    SafetyHookInline scissorHook;
    SafetyHookInline scissorTestHook;
    SafetyHookInline worldToScreenHook;
    SafetyHookMid beforeDraw;
    SafetyHookMid afterDraw;
    SafetyHookMid minimapHook;
    SafetyHookMid frozenSceneHook;
    SafetyHookMid afterFrozenSceneHook;

    void(__cdecl* readMatrix)(Matrix*) = nullptr;
    std::vector<std::uint32_t> classTables;
    const std::uint8_t* scissorTestState = nullptr;
    const std::uint8_t* scissorScaling = nullptr;
    bool scissorTestBefore = false;
    bool isClipReachable = true;
    std::optional<Placement> current;
    ULONGLONG lastPageTime = 0;
    ULONGLONG lastMessageTime = 0;
    ULONGLONG lastCommandTime = 0;

    struct Part
    {
        std::uint32_t table;
        std::uint8_t unknown04[0x1C];
        char name[0x14];
        const void* layout;
        std::uint32_t state;

        std::string_view Name() const { return { name, strnlen(name, sizeof(name)) }; }
        bool IsHidden() const { return (state >> 16 & 0xFF) == 3; }
    };
    static_assert(offsetof(Part, name) == 0x20 && offsetof(Part, layout) == 0x34);

    bool WasJustDrawn(ULONGLONG time)
    {
        constexpr ULONGLONG kSeveralFrames = 150;
        return GetTickCount64() - time < kSeveralFrames;
    }

    void Remember(ULONGLONG& time, const Part& part)
    {
        if (!part.IsHidden())
            time = GetTickCount64();
    }

    Placement CursorPlacement()
    {
        const bool pointsAtCommands = WasJustDrawn(lastCommandTime) && !WasJustDrawn(lastPageTime) && !WasJustDrawn(lastMessageTime);
        return pointsAtCommands ? kBottomLeft : Placement{};
    }

    Placement PlacementOfNamed(const Part& part)
    {
        const auto named = std::ranges::find(kHudParts, part.Name(), &NamedPart::name);
        if (named == kHudParts.end() || WasJustDrawn(lastPageTime))
            return {};
        if (named->placement.horizontal == Edge::Low)
            Remember(lastCommandTime, part);
        return named->placement;
    }

    Placement PlacementOf(const Part& part)
    {
        const auto index = static_cast<std::size_t>(std::ranges::find(classTables, part.table) - classTables.begin());
        const bool isMenu = index >= kFirstMenu && index <= kLastMenu && index != kMenuBackground && index != kMessageWindow && index != kMinimap;
        if (isMenu || index == kBattleResults)
        {
            Remember(lastPageTime, part);
            return kPage;
        }
        if (!part.layout)
            return kScreenEffect;
        switch (index)
        {
        case kMenuBackground:
            Remember(lastPageTime, part);
            return {};
        case kSubtitles:
            return Settings::subtitlesAtEdge ? kBottom : kPage;
        case kCursor:
            return CursorPlacement();
        case kHelpLine:
            return WasJustDrawn(lastPageTime) ? kPage : kTop;
        case kMessageWindow:
            Remember(lastMessageTime, part);
            return {};
        case kMinimap:
            return kTopRight;
        default:
            return PlacementOfNamed(part);
        }
    }

    float EdgeShift(Edge edge, float visible, float limit)
    {
        return static_cast<float>(edge) * (std::min(visible, limit) - 1.0f) / visible;
    }

    float ShiftX(const Placement& placement)
    {
        return EdgeShift(placement.horizontal, Screen::visibleX, Settings::hudMaxRatio / kNativeAspect);
    }

    float ShiftY(const Placement& placement)
    {
        return EdgeShift(placement.vertical, Screen::visibleY, Screen::visibleY);
    }

    Box WholeScreen()
    {
        return { 0.0f, 0.0f, static_cast<float>(Screen::size.width), static_cast<float>(Screen::size.height) };
    }

    Box Frame(const Placement& placement)
    {
        if (placement.stretched)
            return WholeScreen();
        const float unit = Screen::PixelsPerUnit();
        const float centerX = Screen::size.width * 0.5f * (1.0f + ShiftX(placement));
        const float centerY = Screen::size.height * 0.5f * (1.0f - ShiftY(placement));
        const float halfWidth = kNativeWidth * 0.5f * unit;
        const float halfHeight = kNativeHeight * 0.5f * unit;
        return { centerX - halfWidth, centerY - halfHeight, centerX + halfWidth, centerY + halfHeight };
    }

    Box Overlap(const Box& a, const Box& b)
    {
        return { std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right), std::min(a.bottom, b.bottom) };
    }

    Box ClipBox(const Placement& placement)
    {
        return placement.clipped ? Overlap(WholeScreen(), Frame(placement)) : WholeScreen();
    }

    struct Scale
    {
        float x = 1.0f;
        float y = 1.0f;
    };

    float CloserTo(float measured, float scaled)
    {
        return std::abs(measured - scaled) < std::abs(measured - 1.0f) ? scaled : 1.0f;
    }

    Scale MeasureScalingByFF13Fix()
    {
        const RECT probe{ 0, 0, Screen::size.width / 8, Screen::size.height / 8 };
        RECT used{};
        auto* device = Graphics::Device();
        if (FAILED(device->SetScissorRect(&probe)) || FAILED(device->GetScissorRect(&used)) || used.right <= 0 || used.bottom <= 0)
            return {};
        const float x = static_cast<float>(used.right) / Screen::size.width * 8;
        const float y = static_cast<float>(used.bottom) / Screen::size.height * 8;
        return { CloserTo(x, Screen::size.width / kNativeWidth), CloserTo(y, Screen::size.height / kNativeHeight) };
    }

    Scale ScalingByFF13Fix()
    {
        constexpr ULONGLONG kInterval = 1000;
        static Scale scale;
        static ULONGLONG measuredAt = 0;
        if (const auto now = GetTickCount64(); now - measuredAt >= kInterval)
        {
            measuredAt = now;
            scale = MeasureScalingByFF13Fix();
        }
        return scale;
    }

    bool IsGameScalingRemovedByFF13Fix()
    {
        constexpr std::uint8_t kNop = 0x90;
        return *scissorScaling == kNop;
    }

    void SetScissor(const Box& box)
    {
        const Scale later = ScalingByFF13Fix();
        const int left = static_cast<int>(std::lround(box.left / later.x));
        const int top = static_cast<int>(std::lround(box.top / later.y));
        const int right = std::max(left, static_cast<int>(std::lround(box.right / later.x)));
        const int bottom = std::max(top, static_cast<int>(std::lround(box.bottom / later.y)));
        isClipReachable = right <= Screen::size.width && bottom <= Screen::size.height;
        scissorHook.unsafe_ccall<void>(left, top, right - left, bottom - top);
    }

    void __cdecl Scissor(int left, int top, int width, int height)
    {
        if (!current)
            return scissorHook.unsafe_ccall<void>(left, top, width, height);
        const Box frame = Frame(*current);
        const bool isNativeUnits = IsGameScalingRemovedByFF13Fix();
        const float scaleX = (frame.right - frame.left) / (isNativeUnits ? kNativeWidth : Screen::size.width);
        const float scaleY = (frame.bottom - frame.top) / (isNativeUnits ? kNativeHeight : Screen::size.height);
        const Box wanted{ frame.left + left * scaleX, frame.top + top * scaleY, frame.left + (left + width) * scaleX, frame.top + (top + height) * scaleY };
        SetScissor(Overlap(ClipBox(*current), wanted));
    }

    void __cdecl ScissorTest(bool enabled)
    {
        if (current && current->clipped && !enabled)
        {
            SetScissor(ClipBox(*current));
            enabled = true;
        }
        if (current && !isClipReachable)
            enabled = false;
        scissorTestHook.unsafe_ccall<void>(enabled);
    }

    void __fastcall SetMatrix(void* renderer, void*, const Matrix* source)
    {
        alignas(16) Matrix matrix = *source;
        const Placement placement = current.value_or(Placement{});
        const float scaleX = placement.stretched ? 1.0f : 1.0f / Screen::visibleX;
        const float scaleY = placement.stretched ? kNativeAspect / Screen::size.Aspect() : 1.0f / Screen::visibleX;
        for (std::size_t row = 0; row < matrix.size(); row += 4)
        {
            matrix[row] = matrix[row] * scaleX + ShiftX(placement) * matrix[row + 3];
            matrix[row + 1] = matrix[row + 1] * scaleY + ShiftY(placement) * matrix[row + 3];
        }
        matrixHook.unsafe_thiscall<void>(renderer, &matrix);
    }

    void PlaceNextDrawings(const SafetyHookContext& context, const Placement& placement)
    {
        auto* renderer = *reinterpret_cast<void**>(context.ebp - 4);
        current = placement;
        alignas(16) Matrix matrix;
        readMatrix(&matrix);
        SetMatrix(renderer, nullptr, &matrix);
    }

    void StretchFrozenScene(SafetyHookContext& context)
    {
        PlaceNextDrawings(context, kScreenEffect);
    }

    void EndFrozenScene(SafetyHookContext& context)
    {
        PlaceNextDrawings(context, {});
    }

    void Begin(SafetyHookContext& context)
    {
        PlaceNextDrawings(context, PlacementOf(*reinterpret_cast<const Part*>(context.ecx)));
        scissorTestBefore = *scissorTestState != 0;
        if (current->clipped)
            ScissorTest(false);
    }

    void End(SafetyHookContext&)
    {
        const bool wasClipped = current && current->clipped;
        current.reset();
        if (!wasClipped)
            return;
        SetScissor(WholeScreen());
        ScissorTest(scissorTestBefore);
    }

    int __fastcall WorldToScreen(void* camera, void*, float* screen, const float* world, std::uint32_t marginX, std::uint32_t marginY)
    {
        const int inFront = worldToScreenHook.unsafe_thiscall<int>(camera, screen, world, marginX, marginY);
        if (inFront)
        {
            screen[0] = (screen[0] - kNativeWidth * 0.5f) * Screen::visibleX + kNativeWidth * 0.5f;
            screen[1] = (screen[1] - kNativeHeight * 0.5f) * Screen::visibleY + kNativeHeight * 0.5f;
        }
        return inFront;
    }

    void PlaceMinimap(SafetyHookContext& context)
    {
        context.xmm1.f32[0] *= Screen::size.Aspect() / kNativeAspect;
    }

    bool IsClassTable(std::uint32_t table)
    {
        constexpr std::uint32_t kDrawEntry = 0xFC;
        const auto constants = Code::Section(".rdata");
        const auto* entry = reinterpret_cast<const std::uint8_t*>(table + kDrawEntry);
        return table % 4 == 0 && constants.Contains(entry) && Code::Section(".text").Contains(Code::Read<const void*>(entry));
    }

    bool FindClasses()
    {
        auto* constructor = Code::Find("HUD part", "55 8B EC 81 EC A4 00 00 00 89 8D 68 FF FF FF 8B 85 68 FF FF FF 83 C0 08 89 45 B8 8B 4D B8 C7 41 04 00 00 00 00 8B 55 B8 C7 02 00 00 00 00");
        if (!constructor)
            return false;
        constexpr std::ptrdiff_t kReach = 0x60;
        const auto text = Code::Section(".text");
        for (auto* at = text.begin; at + kReach < text.end; ++at)
        {
            if (Code::CallTarget(at) != constructor)
                continue;
            std::uint32_t table = 0;
            for (auto* store = at; store < at + kReach; ++store)
                if (store[0] == 0xC7 && store[1] < 8 && IsClassTable(Code::Read<std::uint32_t>(store + 2)))
                    table = std::max(table, Code::Read<std::uint32_t>(store + 2));
            if (table)
                classTables.push_back(table);
        }
        if (classTables.size() != kClassCount)
            spdlog::error("HUD parts: {} found instead of {}.", classTables.size(), kClassCount);
        return classTables.size() == kClassCount;
    }

    bool Install()
    {
        auto* matrix = Code::Find("HUD matrix", "55 8B EC 51 89 4D FC 8B 45 08 50 8B 4D FC 83 C1 20 E8");
        auto* matrixReader = Code::Find("HUD matrix reader", "55 8B EC 81 EC C0 02 00 00 A1 ?? ?? ?? ?? 89 85 34 FF FF FF 8B 8D 34 FF FF FF F3 0F 10 41 28");
        auto* scissor = Code::Find("Clipping", "83 EC 10 8B 44 24 14 8B 54 24");
        auto* scissorTest = Code::Find("Clipping switch", "8A 44 24 04 8B 0D ?? ?? ?? ?? A2 ?? ?? ?? ?? 8B 11 0F B6 C0 50 68 AE 00");
        auto* scaling = Code::Find("Clipping scale", "DB 44 24 6C ?? ?? ?? ?? D9 7C 24 6A 0F B7 44 24 6A 0D 00 0C 00 00 89 44 24 64");
        auto* draw = Code::Find("HUD drawing", "8B 48 28 51 8B 55 E4 8B 42 24 8B 4D E4 8B 49 24 8B 10 8B 82 FC 00 00 00 FF D0 8B 4D FC E8");
        auto* worldToScreen = Code::Find("World markers", "55 8B EC 81 EC 58 02 00 00 89 8D B8 FD FF FF A1 ?? ?? ?? ?? 89 45 C0 8B 4D C0 8B 51 20 89 55 BC 8B 45 BC 89 85 B0 FD FF FF C7 85 B4 FD FF FF 00 00 00 00 DF AD B0 FD FF FF D9 5D EC 8B 0D ?? ?? ?? ?? 89 4D B8 8B 55 B8 8B 42 24 89 45 B4 8B 4D B4 89 8D A8 FD FF FF C7 85 AC FD FF FF 00 00 00 00 DF AD A8 FD FF FF D9 5D E8 6A 00");
        auto* minimap = Code::Find("Minimap", "F3 0F 11 8C 24 28 02 00 00 F3 0F 10 84 24 38 02 00 00 F3 0F 5C 84 24 30 02 00 00");
        auto* frozenScene = Code::Find("Frozen scene", "F3 0F 2C D0 89 55 9C E8 ?? ?? ?? ?? 89 85 C8 FE FF FF 33 C0 83 F8");
        auto* afterFrozenScene = Code::Find("Frozen scene end", "8B 8D 7C FE FF FF 8B 91 88 00 00 00 89 95 68 FE FF FF 83 BD 68 FE FF FF 03 7C 2E 83");
        if (!matrix || !matrixReader || !scissor || !scissorTest || !scaling || !draw || !worldToScreen || !minimap || !frozenScene || !afterFrozenScene || !FindClasses())
            return false;

        constexpr std::ptrdiff_t kDrawCall = 18;
        constexpr std::ptrdiff_t kAfterDraw = 26;
        constexpr std::ptrdiff_t kDeviceOperand = 6;
        constexpr std::ptrdiff_t kStateOperand = 11;
        constexpr std::ptrdiff_t kMultiply = 4;
        readMatrix = reinterpret_cast<decltype(readMatrix)>(matrixReader);
        Graphics::device = Code::Read<Graphics::GameDevice**>(scissorTest + kDeviceOperand);
        scissorTestState = Code::Read<const std::uint8_t*>(scissorTest + kStateOperand);
        scissorScaling = scaling + kMultiply;
        const bool hooked = Code::Hook("Clipping", scissorHook, scissor, Scissor)
            && Code::Hook("Clipping switch", scissorTestHook, scissorTest, ScissorTest)
            && Code::Hook("World markers", worldToScreenHook, worldToScreen, WorldToScreen)
            && Code::Hook("HUD matrix", matrixHook, matrix, SetMatrix);
        if (!hooked)
            return false;
        minimapHook = safetyhook::create_mid(minimap, PlaceMinimap);
        afterDraw = safetyhook::create_mid(draw + kAfterDraw, End);
        beforeDraw = safetyhook::create_mid(draw + kDrawCall, Begin);
        frozenSceneHook = safetyhook::create_mid(frozenScene, StretchFrozenScene);
        afterFrozenSceneHook = safetyhook::create_mid(afterFrozenScene, EndFrozenScene);
        return afterDraw && beforeDraw && minimapHook && frozenSceneHook && afterFrozenSceneHook;
    }
}

struct Vertex
{
    float x, y, z, u, v;
};

namespace Intro
{
    using OpenMovie = void*(__stdcall*)(const char*, std::uint32_t);

    OpenMovie openMovie = nullptr;
    SafetyHookMid logoHook;

    void* __stdcall SkipFirstMovie(const char* source, std::uint32_t flags)
    {
        static bool isFirst = true;
        if (!std::exchange(isFirst, false))
            return openMovie(source, flags);
        spdlog::info("Intro skipped.");
        return nullptr;
    }

    void FitLogo(SafetyHookContext& context)
    {
        constexpr std::uint32_t kVertices = 0x50;
        auto* vertices = reinterpret_cast<Vertex*>(context.ebp - kVertices);
        for (int i = 0; i < 4; ++i)
        {
            vertices[i].u = 0.5f + (vertices[i].u - 0.5f) * Screen::visibleX;
            vertices[i].v = 0.5f + (vertices[i].v - 0.5f) * Screen::visibleY;
        }
    }

    bool InstallSkip()
    {
        openMovie = reinterpret_cast<OpenMovie>(GetProcAddress(GetModuleHandleW(L"bink2w32.dll"), "_BinkOpen@8"));
        return openMovie && Memory::HookIAT(g_game, "bink2w32.dll", openMovie, SkipFirstMovie);
    }

    bool InstallLogo()
    {
        constexpr std::ptrdiff_t kDrawCall = 0x3B1;
        constexpr std::ptrdiff_t kVerticesReady = 0x1B7;
        auto* logo = Code::Find("Logo", "55 8B EC 81 EC 48 01 00 00 89 8D BC FE FF FF 8B 85 BC FE FF FF F3 0F 10 80 C0 00 00 00");
        auto* draw = logo ? Code::CallTarget(logo + kDrawCall) : nullptr;
        if (draw)
            logoHook = safetyhook::create_mid(draw + kVerticesReady, FitLogo);
        return static_cast<bool>(logoHook);
    }
}

namespace Movie
{
    SafetyHookMid quadHook;

    void BlackenBars()
    {
        const LONG width = Screen::size.width;
        const LONG height = Screen::size.height;
        const LONG barX = std::lround(width * 0.5f * (1.0f - 1.0f / Screen::visibleX));
        const LONG barY = std::lround(height * 0.5f * (1.0f - 1.0f / Screen::visibleY));
        const D3DRECT sides[]{ { 0, 0, barX, height }, { width - barX, 0, width, height } };
        const D3DRECT topAndBottom[]{ { 0, 0, width, barY }, { 0, height - barY, width, height } };
        auto* device = Graphics::Device();
        if (!device)
            return;
        if (barX > 0)
            device->Clear(2, sides, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
        if (barY > 0)
            device->Clear(2, topAndBottom, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
    }

    void Fit(SafetyHookContext& context)
    {
        BlackenBars();
        constexpr std::uint32_t kVertices = 0x58;
        auto* vertices = reinterpret_cast<Vertex*>(context.ebp - kVertices);
        for (int i = 0; i < 4; ++i)
        {
            vertices[i].x /= Screen::visibleX;
            vertices[i].y /= Screen::visibleY;
        }
    }

    bool Install()
    {
        constexpr std::ptrdiff_t kVerticesReady = 5;
        auto* site = Code::Find("Movie", "F3 0F 11 45 F4 51 89 A5 64 FF FF FF 8B 85 64 FF FF FF C7 00 00 00 00 00 E8");
        if (site)
            quadHook = safetyhook::create_mid(site + kVerticesReady, Fit);
        return static_cast<bool>(quadHook);
    }
}

namespace FlatEffects
{
    using Matrix = std::array<float, 16>;

    SafetyHookInline projectionHook;
    SafetyHookInline pictureHook;
    ULONGLONG lastCameraTime = 0;

    struct Camera
    {
        std::uint8_t unknown00[0x44];
        float projection[4][4];
        std::uint8_t unknown84[0x42];
        std::uint16_t changes;
    };
    static_assert(offsetof(Camera, changes) == 0xC6);

    void __fastcall UpdateProjection(Camera* camera)
    {
        constexpr std::uint16_t kProjectionChanges = 0x171;
        const bool isRebuilt = (camera->changes & kProjectionChanges) != 0;
        lastCameraTime = GetTickCount64();
        projectionHook.unsafe_thiscall<void>(camera);
        if (!isRebuilt)
            return;
        for (auto& row : camera->projection)
        {
            row[0] /= Screen::visibleX;
            row[1] /= Screen::visibleY;
        }
    }

    bool IsBackdrop(const Matrix& world)
    {
        const bool isCentered = world[12] == 0.0f && world[13] == 0.0f && world[14] == 0.0f;
        const bool isUpright = world[1] == 0.0f && world[4] == 0.0f;
        const bool isFlat = GetTickCount64() - lastCameraTime < 150;
        return isFlat && isCentered && isUpright;
    }

    void __fastcall DrawPicture(void* picture, void*, void* context, Matrix* world)
    {
        if (!IsBackdrop(*world))
            return pictureHook.unsafe_thiscall<void>(picture, context, world);
        const Matrix original = *world;
        (*world)[0] *= Screen::visibleX;
        (*world)[5] *= Screen::visibleY;
        pictureHook.unsafe_thiscall<void>(picture, context, world);
        *world = original;
    }

    bool Install()
    {
        return Code::Hook("Flat effects", projectionHook, Code::Find("Flat effects", "55 8B EC 83 E4 F0 83 EC 1C 56 8B F1 B8 71 01 00 00 66 85 86 C6 00 00 00 0F 84"), UpdateProjection)
            && Code::Hook("Backdrop", pictureHook, Code::Find("Backdrop", "56 8B F1 8B 4E 54 8B 01 8B 50 44 57 8B 7C 24 10 57 FF D2"), DrawPicture);
    }
}

namespace
{
    void InstallAll()
    {
        if (!Resolution::Install() || !Camera::Install())
        {
            spdlog::error("This game version is not supported.");
            return;
        }
        if (!Interface::Install())
            spdlog::error("The HUD is not adjusted.");
        if (!Movie::Install())
            spdlog::error("Movies are not adjusted.");
        if (!Intro::InstallLogo())
            spdlog::error("The logo is not adjusted.");
        if (Settings::skipIntro && !Intro::InstallSkip())
            spdlog::error("The intro is not skipped.");
        if (!FlatEffects::Install())
            spdlog::error("The title picture is not adjusted.");
        spdlog::info("Ready.");
    }

    LPSTR WINAPI CommandLine()
    {
        LPSTR original = Resolution::commandLineHook.unsafe_stdcall<LPSTR>();
        if (!Code::Section(".text").Contains(_ReturnAddress()))
            return original;
        if (Resolution::commandLine.empty())
        {
            Resolution::ReplaceLauncherChoice(original);
            InstallAll();
        }
        return Resolution::commandLine.data();
    }

    void OpenLog()
    {
        const auto path = g_folder / "FF13_ARFix.log";
        auto logger = std::make_shared<spdlog::logger>("FF13_ARFix", std::make_shared<spdlog::sinks::basic_file_sink_mt>(path.string(), true));
        logger->set_pattern("[%H:%M:%S.%e] [%l] %v");
        logger->flush_on(spdlog::level::info);
        spdlog::set_default_logger(logger);
        spdlog::info("FF13_ARFix {}.{}.{}", VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
    }

    void UseRealPixels()
    {
        using SetContext = BOOL(WINAPI*)(HANDLE);
        const auto setContext = reinterpret_cast<SetContext>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
        const auto perMonitorV2 = reinterpret_cast<HANDLE>(-4);
        if (!setContext || !setContext(perMonitorV2))
            SetProcessDPIAware();
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::filesystem::path path(exe);
    if (_wcsicmp(path.filename().c_str(), kGameExe) != 0)
        return TRUE;

    g_game = GetModuleHandleW(nullptr);
    g_folder = path.parent_path();
    OpenLog();
    UseRealPixels();
    UnpatchedExe::ShowToSteam();
    Settings::Load();
    Screen::Choose();
    Window::Install();
    Code::Hook("Command line", Resolution::commandLineHook, reinterpret_cast<std::uint8_t*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCommandLineA")), CommandLine);
    return TRUE;
}
