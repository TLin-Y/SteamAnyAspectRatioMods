#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 4, "Build for Windows x86.");

namespace
{
    constexpr int stockWidth = 240;
    constexpr int stockHeight = 160;
    constexpr int widestPicture = 1024;
    constexpr int tallestPicture = 256;

    struct Size
    {
        int width = 0;
        int height = 0;

        bool operator==(const Size&) const = default;
    };

    HMODULE thisModule = nullptr;

    void ReportFailure(const char* message)
    {
        SPDLOG_ERROR("{}", message);
        MessageBoxA(nullptr, message, sFixName.c_str(), MB_OK | MB_ICONERROR);
    }

    std::filesystem::path ModulePath(HMODULE module)
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        return path;
    }

    template <typename Detour>
    bool InstallHook(SafetyHookInline& hook, void* target, Detour detour, const char* name)
    {
        if (!target)
        {
            SPDLOG_ERROR("{} not found.", name);
            return false;
        }
        auto created = SafetyHookInline::create(target, reinterpret_cast<void*>(detour), SafetyHookInline::StartDisabled);
        if (!created)
        {
            SPDLOG_ERROR("Cannot hook {}: error {}.", name, static_cast<int>(created.error().type));
            return false;
        }
        hook = std::move(*created);
        if (!hook.enable())
        {
            SPDLOG_ERROR("Cannot enable {} hook.", name);
            return false;
        }
        SPDLOG_INFO("Hooked {} at {}.", name, target);
        return true;
    }

    bool InstallMidHook(SafetyHookMid& hook, void* target, safetyhook::MidHookFn detour, const char* name)
    {
        if (!target)
        {
            SPDLOG_ERROR("{} not found.", name);
            return false;
        }
        auto created = SafetyHookMid::create(target, detour, SafetyHookMid::StartDisabled);
        if (!created)
        {
            SPDLOG_ERROR("Cannot hook {}: error {}.", name, static_cast<int>(created.error().type));
            return false;
        }
        hook = std::move(*created);
        if (!hook.enable())
        {
            SPDLOG_ERROR("Cannot enable {} hook.", name);
            return false;
        }
        SPDLOG_INFO("Hooked {} at {}.", name, target);
        return true;
    }

    template <typename T>
    T Read(const void* address)
    {
        T value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    }
}

namespace Settings
{
    namespace
    {
        struct Values
        {
            Size resolution{ 1280, 800 };
            bool isWide = true;
            bool showNeighbours = true;
            bool skipIntro = true;
            int startGame = 0;
            bool doesStickLook = true;
            int lookDistance = 50;
        };

        std::mutex valuesMutex;
        Values values;
        std::filesystem::path file;
        std::filesystem::file_time_type fileTime;

        Values Get()
        {
            const std::scoped_lock lock(valuesMutex);
            return values;
        }

        bool Load()
        {
            std::ifstream stream(file);
            if (!stream)
                return false;
            inipp::Ini<char> ini;
            ini.parse(stream);
            ini.strip_trailing_comments();

            Values loaded;
            inipp::get_value(ini.sections["Resolution"], "Width", loaded.resolution.width);
            inipp::get_value(ini.sections["Resolution"], "Height", loaded.resolution.height);
            inipp::get_value(ini.sections["View"], "Wide", loaded.isWide);
            inipp::get_value(ini.sections["View"], "ShowNeighbours", loaded.showNeighbours);
            inipp::get_value(ini.sections["Intro"], "Skip", loaded.skipIntro);
            inipp::get_value(ini.sections["Start"], "Game", loaded.startGame);
            inipp::get_value(ini.sections["RightStick"], "LookAround", loaded.doesStickLook);
            inipp::get_value(ini.sections["RightStick"], "LookDistance", loaded.lookDistance);
            loaded.lookDistance = std::clamp(loaded.lookDistance, 0, 100);
            if (loaded.startGame < 0 || loaded.startGame > 4)
                loaded.startGame = 0;

            const std::scoped_lock lock(valuesMutex);
            values = loaded;
            SPDLOG_INFO("Settings: {}x{}, wide {}, skip intro {}, start game {}.", values.resolution.width,
                        values.resolution.height, values.isWide, values.skipIntro, values.startGame);
            return true;
        }

        bool ReloadWhenChanged()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(file, error);
            if (error || time == fileTime || !Load())
                return false;
            fileTime = time;
            return true;
        }
    }
}

namespace GameWindow
{
    namespace
    {
        HWND window = nullptr;
        SafetyHookInline createWindowHook;
        SafetyHookInline setWindowLongHook;
        SafetyHookInline setWindowPosHook;
        SafetyHookInline showWindowHook;

        RECT TargetRect()
        {
            MONITORINFO monitor{ sizeof(MONITORINFO) };
            const HMONITOR handle = window ? MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY)
                                           : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
            GetMonitorInfoW(handle, &monitor);
            const RECT& area = monitor.rcMonitor;
            const Size desktop{ area.right - area.left, area.bottom - area.top };
            Size size = Settings::Get().resolution;
            if (size.width <= 0 || size.height <= 0)
                size = desktop;
            const float scale = std::min({ 1.0f, static_cast<float>(desktop.width) / size.width,
                                           static_cast<float>(desktop.height) / size.height });
            size = { static_cast<int>(std::lround(size.width * scale)), static_cast<int>(std::lround(size.height * scale)) };
            const LONG left = area.left + (desktop.width - size.width) / 2;
            const LONG top = area.top + (desktop.height - size.height) / 2;
            return { left, top, left + size.width, top + size.height };
        }

        LONG BorderlessStyle(LONG style)
        {
            return static_cast<LONG>((static_cast<DWORD>(style) & (WS_VISIBLE | WS_CLIPCHILDREN)) | WS_POPUP);
        }

        HWND WINAPI OnCreateWindow(DWORD extendedStyle, LPCWSTR className, LPCWSTR title, DWORD style, int x, int y,
                                   int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter)
        {
            const bool isGameWindow =
                !window && !parent && instance == GetModuleHandleW(nullptr) && (style & WS_SYSMENU) != 0;
            if (isGameWindow)
            {
                const RECT target = TargetRect();
                style = static_cast<DWORD>(BorderlessStyle(static_cast<LONG>(style)));
                x = target.left;
                y = target.top;
                width = target.right - target.left;
                height = target.bottom - target.top;
            }
            const HWND created = createWindowHook.unsafe_stdcall<HWND>(extendedStyle, className, title, style, x, y, width,
                                                                       height, parent, menu, instance, parameter);
            if (isGameWindow && created)
            {
                window = created;
                SPDLOG_INFO("Game window {}x{} at {},{}.", width, height, x, y);
            }
            return created;
        }

        LONG WINAPI OnSetWindowLong(HWND target, int index, LONG value)
        {
            if (target == window && index == GWL_STYLE)
                value = BorderlessStyle(value);
            return setWindowLongHook.unsafe_stdcall<LONG>(target, index, value);
        }

        BOOL WINAPI OnSetWindowPos(HWND target, HWND after, int x, int y, int width, int height, UINT flags)
        {
            if (target == window && window)
            {
                const RECT rect = TargetRect();
                x = rect.left;
                y = rect.top;
                width = rect.right - rect.left;
                height = rect.bottom - rect.top;
                flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
            }
            return setWindowPosHook.unsafe_stdcall<BOOL>(target, after, x, y, width, height, flags);
        }

        BOOL WINAPI OnShowWindow(HWND target, int command)
        {
            if (target == window && command == SW_SHOWMAXIMIZED)
                command = SW_SHOW;
            return showWindowHook.unsafe_stdcall<BOOL>(target, command);
        }

        void ApplyResolution()
        {
            if (window)
                SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }

        bool Install()
        {
            const HMODULE user32 = GetModuleHandleW(L"user32.dll");
            const auto find = [user32](const char* name) { return reinterpret_cast<void*>(GetProcAddress(user32, name)); };
            using SetAwareness = BOOL(WINAPI*)(HANDLE);
            const auto setAwareness = reinterpret_cast<SetAwareness>(find("SetProcessDpiAwarenessContext"));
            const HANDLE perMonitorV2 = reinterpret_cast<HANDLE>(-4);
            if (!setAwareness || !setAwareness(perMonitorV2))
                SetProcessDPIAware();
            return InstallHook(createWindowHook, find("CreateWindowExW"), OnCreateWindow, "CreateWindowExW") &&
                   InstallHook(setWindowLongHook, find("SetWindowLongA"), OnSetWindowLong, "SetWindowLongA") &&
                   InstallHook(setWindowPosHook, find("SetWindowPos"), OnSetWindowPos, "SetWindowPos") &&
                   InstallHook(showWindowHook, find("ShowWindow"), OnShowWindow, "ShowWindow");
        }
    }
}

namespace GameCode
{
    namespace
    {
        std::span<std::uint8_t> Section(const char* name)
        {
            auto* const base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            const auto* const headers =
                reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(headers);
            for (int i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
                if (std::strncmp(reinterpret_cast<const char*>(section->Name), name, sizeof(section->Name)) == 0)
                    return { base + section->VirtualAddress, section->Misc.VirtualSize };
            return {};
        }

        std::uint8_t* FindPattern(std::string_view pattern)
        {
            std::vector<int> bytes;
            for (std::size_t i = 0; i + 1 < pattern.size(); i += 3)
                bytes.push_back(pattern[i] == '?' ? -1 : std::stoi(std::string(pattern.substr(i, 2)), nullptr, 16));
            const auto code = Section(".text");
            const auto matches = [](std::uint8_t a, int b) { return b < 0 || a == b; };
            const auto found = std::search(code.begin(), code.end(), bytes.begin(), bytes.end(), matches);
            if (found == code.end() || std::search(found + 1, code.end(), bytes.begin(), bytes.end(), matches) != code.end())
                return nullptr;
            return &*found;
        }

        const std::uint8_t* FindString(std::string_view text)
        {
            const std::string terminated = '\0' + std::string(text) + '\0';
            const auto data = Section(".rdata");
            const auto found = std::search(data.begin(), data.end(), terminated.begin(), terminated.end(),
                                           [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); });
            return found == data.end() ? nullptr : &*found + 1;
        }

        std::uint8_t* FindStringPush(std::string_view text, std::span<const int> following = {})
        {
            constexpr std::uint8_t pushOpcode = 0x68;
            const std::uint8_t* const value = FindString(text);
            const auto code = Section(".text");
            for (std::size_t i = 0; value && i + 5 + following.size() < code.size(); ++i)
            {
                if (code[i] != pushOpcode || Read<const std::uint8_t*>(&code[i + 1]) != value)
                    continue;
                const auto matches = [](int b, std::uint8_t a) { return b < 0 || a == b; };
                if (std::equal(following.begin(), following.end(), code.begin() + static_cast<std::ptrdiff_t>(i + 5), matches))
                    return &code[i];
            }
            return nullptr;
        }

        bool IsCode(const std::uint8_t* address)
        {
            const auto code = Section(".text");
            return address >= code.data() && address < code.data() + code.size();
        }

        std::uint8_t* FindScriptLoader()
        {
            constexpr std::uint8_t padding = 0xCC;
            constexpr std::uintptr_t alignment = 16;
            std::uint8_t* at = FindStringPush("Unrecognozed ecoding");
            while (at && (reinterpret_cast<std::uintptr_t>(at) % alignment != 0 || at[-1] != padding))
                --at;
            return at;
        }

        std::uint8_t* FindMemoryWriter()
        {
            constexpr std::array<std::uint8_t, 2> storeLocal{ 0xC7, 0x45 };
            constexpr int searchedBytes = 24;
            const std::uint8_t* const at = FindStringPush("setRamValue");
            for (int back = 7; at && back < searchedBytes; ++back)
            {
                if (std::memcmp(at - back, storeLocal.data(), storeLocal.size()) != 0)
                    continue;
                auto* const function = Read<std::uint8_t*>(at - back + 3);
                if (IsCode(function))
                    return function;
            }
            return nullptr;
        }

        std::uint8_t* FindSettingReader()
        {
            constexpr std::array<int, 8> buildNameThenRead{ 0xE8, -1, -1, -1, -1, 0x8B, 0xCE, 0xE8 };
            constexpr int readCall = 12;
            std::uint8_t* const at = FindStringPush("LAST_CLIENT_SIZE_ENABLED", buildNameThenRead);
            return at ? at + readCall + 5 + Read<std::int32_t>(at + readCall + 1) : nullptr;
        }
    }
}

namespace GameSettings
{
    namespace
    {
        struct RawString
        {
            union
            {
                char local[16];
                const char* heap;
            };
            std::uint32_t length;
            std::uint32_t capacity;

            std::string_view View() const
            {
                return { capacity < sizeof(local) ? local : heap, length };
            }
        };
        static_assert(sizeof(RawString) == 24);

        SafetyHookInline readSettingHook;

        std::optional<int> Override(std::string_view name)
        {
            const RECT target = GameWindow::TargetRect();
            if (name == "WINDOW_W" || name == "LAST_CLIENT_SIZE_X")
                return target.right - target.left;
            if (name == "WINDOW_H" || name == "LAST_CLIENT_SIZE_Y")
                return target.bottom - target.top;
            if (name == "LAST_CLIENT_SIZE_ENABLED")
                return 1;
            if (name == "FULLSCREEN_MODE" || name == "FULLSCREEN_TYPE_PURE" || name == "BOOT_FULLSCREEN" ||
                name == "LAST_WINDOW_POS_ENABLED")
                return 0;
            return std::nullopt;
        }

        int __fastcall OnReadSetting(void* settings, void*, RawString name, int fallback)
        {
            const std::optional<int> value = Override(name.View());
            const int original = readSettingHook.unsafe_thiscall<int>(settings, name, fallback);
            return value.value_or(original);
        }

        bool Install()
        {
            return InstallHook(readSettingHook, GameCode::FindSettingReader(), OnReadSetting, "setting reader");
        }
    }
}

namespace Look
{
    namespace
    {
        constexpr int stickMessage = 0x4B4F4F4C;
        constexpr float stickScale = 1000.0f;

        struct Range
        {
            int first = 0;
            int last = 0;
        };

        SafetyHookInline writeMemoryHook;
        std::atomic<int> stickX = 0;
        std::atomic<int> stickY = 0;
        int x = 0;
        int y = 0;

        bool IsActive()
        {
            return x != 0 || y != 0;
        }

        float Direction(int value)
        {
            constexpr float deadZone = 0.15f;
            const float direction = std::clamp(static_cast<float>(value) / stickScale, -1.0f, 1.0f);
            return std::abs(direction) < deadZone ? 0.0f : (direction - std::copysign(deadZone, direction)) / (1.0f - deadZone);
        }

        void Update(bool canLook, Size screen, Range horizontal, Range vertical)
        {
            using Clock = std::chrono::steady_clock;
            constexpr float slowestFrame = 0.05f;
            constexpr float settlingSeconds = 0.12f;
            static Clock::time_point lastTime;
            static float exactX = 0.0f;
            static float exactY = 0.0f;
            const Settings::Values settings = Settings::Get();
            const Clock::time_point now = Clock::now();
            const float seconds = std::min(std::chrono::duration<float>(now - std::exchange(lastTime, now)).count(), slowestFrame);
            const float step = 1.0f - std::exp(-seconds / settlingSeconds);
            const auto move = [&](float& exact, int stick, int size, Range range)
            {
                const float first = static_cast<float>(std::min(range.first, 0));
                const float last = static_cast<float>(std::max(range.last, 0));
                const float wanted = settings.doesStickLook ? Direction(stick) * settings.lookDistance / 100.0f * size : 0.0f;
                exact = canLook ? std::clamp(std::lerp(exact, std::clamp(wanted, first, last), step), first, last) : 0.0f;
                return static_cast<int>(std::lround(exact));
            };
            x = move(exactX, stickX, screen.width, horizontal);
            y = move(exactY, stickY, screen.height, vertical);
        }

        void __fastcall OnWriteMemory(void* task, void*, int size, int address, int value)
        {
            if (size != stickMessage)
                return writeMemoryHook.unsafe_thiscall<void>(task, size, address, value);
            stickX = address;
            stickY = value;
        }

        bool Install()
        {
            return InstallHook(writeMemoryHook, GameCode::FindMemoryWriter(), OnWriteMemory, "stick messages");
        }
    }
}

namespace Cartridge
{
    namespace
    {
        enum class Game
        {
            Other,
            Circle,
            Harmony,
            Aria
        };

        struct Region
        {
            std::uint8_t* base;
            std::uint32_t reserved;
            std::uint32_t clearedBits;
            std::array<std::uint32_t, 2> handlers;
        };
        static_assert(sizeof(Region) == 20);

        constexpr std::uint32_t romAddress = 0x08000000;
        constexpr std::uint32_t romSize = 0x800000;
        constexpr std::size_t workMemoryOffset = 0x18;

        std::uint8_t* machine = nullptr;
        std::uint8_t* rom = nullptr;
        Game game = Game::Other;

        bool IsReadable(const void* address, std::size_t size)
        {
            MEMORY_BASIC_INFORMATION info;
            if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
                (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                return false;
            return static_cast<const std::uint8_t*>(address) + size <=
                   static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize;
        }

        bool IsCartridge(const std::uint8_t* image)
        {
            constexpr std::size_t fixedHeaderByte = 0xB2;
            constexpr std::uint8_t fixedHeaderValue = 0x96;
            return IsReadable(image, romSize) && image[fixedHeaderByte] == fixedHeaderValue;
        }

        std::uint8_t* FindRom()
        {
            constexpr int romRegion = romAddress >> 24;
            constexpr int machineParts = 5;
            for (int i = 1; i < machineParts; ++i)
            {
                const auto* const regions = Read<const Region*>(machine + i * sizeof(void*));
                if (IsReadable(regions, sizeof(Region) * (romRegion + 1)) && IsCartridge(regions[romRegion].base))
                    return regions[romRegion].base;
            }
            return nullptr;
        }

        Game Identify(const std::uint8_t* image)
        {
            const std::string_view title(reinterpret_cast<const char*>(image) + 0xA0, 12);
            const std::string_view code(reinterpret_cast<const char*>(image) + 0xAC, 3);
            SPDLOG_INFO("Cartridge {} ({}).", title.substr(0, title.find('\0')), code);
            if (code == "AAM")
                return Game::Circle;
            if (code == "ACH")
                return Game::Harmony;
            return code == "A2C" ? Game::Aria : Game::Other;
        }

        bool Attach()
        {
            static std::uint32_t code = 0;
            constexpr std::size_t codeOffset = 0xAC;
            std::uint8_t* const image = FindRom();
            const std::uint32_t imageCode = image ? Read<std::uint32_t>(image + codeOffset) : 0;
            if (image == rom && imageCode == code)
                return false;
            rom = image;
            code = imageCode;
            game = rom ? Identify(rom) : Game::Other;
            return true;
        }

        const std::uint8_t* Rom(std::uint32_t address, std::size_t size)
        {
            const std::uint32_t offset = address - romAddress;
            return rom && offset < romSize && size <= romSize - offset ? rom + offset : nullptr;
        }

        std::uint32_t WorkMemory(std::uint32_t offset)
        {
            return Read<std::uint32_t>(machine + workMemoryOffset + offset);
        }

        const std::uint8_t* WorkMemoryBlock(std::uint32_t address, std::size_t size)
        {
            constexpr std::uint32_t workMemoryAddress = 0x02000000;
            constexpr std::uint32_t workMemorySize = 0x40000;
            const std::uint32_t offset = address - workMemoryAddress;
            return machine && offset < workMemorySize && size <= workMemorySize - offset
                       ? machine + workMemoryOffset + offset
                       : nullptr;
        }
    }
}

namespace Video
{
    namespace
    {
        constexpr std::size_t spriteOffset = 0x20000;
        constexpr std::size_t paletteOffset = 0x20400;
        constexpr std::size_t affineXOffset = 0x21FD0;
        constexpr std::size_t affineYOffset = 0x21FD8;
        constexpr std::size_t affineReloadOffset = 0x21FE4;
        constexpr std::size_t registerOffset = 0x21FE8;
        constexpr std::size_t forcedBlankOffset = 0x22054;
        constexpr std::uint8_t forcedBlankBit = 0x80;

        const std::uint8_t* state = nullptr;

        std::uint16_t Register(std::size_t offset)
        {
            return Read<std::uint16_t>(state + registerOffset + offset);
        }

        std::uint16_t BackgroundControl(int background)
        {
            return Register(0x08 + background * 2);
        }

        int ScrollX(int background)
        {
            return static_cast<std::int16_t>(Register(0x10 + background * 4));
        }

        int ScrollY(int background)
        {
            return static_cast<std::int16_t>(Register(0x12 + background * 4));
        }

        int MapBase(std::uint16_t control)
        {
            return (control >> 8 & 31) * 0x800;
        }

        std::uint16_t MapEntry(int background, int tileX, int tileY)
        {
            const std::uint16_t control = BackgroundControl(background);
            const int size = control >> 14;
            const int columns = size & 1 ? 64 : 32;
            const int rows = size & 2 ? 64 : 32;
            const int x = tileX & (columns - 1);
            const int y = tileY & (rows - 1);
            const int block = (x >> 5) + (y >> 5) * (size == 3 ? 2 : 1);
            return Read<std::uint16_t>(state + ((MapBase(control) + block * 0x800 + ((y & 31) * 32 + (x & 31)) * 2) & 0xFFFF));
        }

        int TileColorFrom(const std::uint8_t* tiles, std::size_t size, std::uint16_t control, std::uint16_t entry, int x, int y)
        {
            const int column = entry & 0x400 ? 7 - (x & 7) : x & 7;
            const int row = entry & 0x800 ? 7 - (y & 7) : y & 7;
            const int tile = entry & 0x3FF;
            if (control & 0x80)
            {
                const std::size_t offset = static_cast<std::size_t>(tile) * 64 + row * 8 + column;
                const int index = offset < size ? tiles[offset] : 0;
                return index ? index : -1;
            }
            const std::size_t offset = static_cast<std::size_t>(tile) * 32 + row * 4 + column / 2;
            const int pair = offset < size ? tiles[offset] : 0;
            const int index = column & 1 ? pair >> 4 : pair & 15;
            return index ? index + (entry >> 12) * 16 : -1;
        }

        bool IsEmptyTile(std::uint16_t control, std::uint16_t entry)
        {
            constexpr std::size_t backgroundMemory = 0x10000;
            const std::size_t bytes = control & 0x80 ? 64 : 32;
            const std::size_t offset = (control >> 2 & 3) * 0x4000u + (entry & 0x3FF) * bytes;
            return offset + bytes > backgroundMemory ||
                   std::all_of(state + offset, state + offset + bytes, [](std::uint8_t value) { return value == 0; });
        }

        int TileColor(std::uint16_t control, std::uint16_t entry, int x, int y)
        {
            constexpr std::size_t backgroundMemory = 0x10000;
            const std::size_t base = (control >> 2 & 3) * 0x4000u;
            return TileColorFrom(state + base, backgroundMemory - base, control, entry, x, y);
        }
    }
}

namespace Room
{
    namespace
    {
        constexpr int layerCount = 3;
        constexpr int tilesPerScreen = 32;
        constexpr int tilesPerBlock = 4;
        constexpr std::uint32_t circleRoom = 0x10000;

        struct Map
        {
            int columns = 0;
            int rows = 0;
            std::vector<std::uint16_t> entries;
            int drawnColumns = 0;
        };

        struct Format
        {
            std::uint32_t currentRoom;
            int layerSize;
            int metaOffset;
        };

        enum class Motion
        {
            Parallax,
            Fixed,
            WithRoom
        };

        struct View
        {
            bool isActive = false;
            bool hasMainLayer = false;
            int left = 0;
            int right = 0;
            int scrollY = 0;
            int height = 0;
            std::uint32_t room = 0;
            std::array<const Map*, 4> maps{};
            std::array<bool, 4> isBackdrop{};
            std::array<bool, 4> isRepeated{};
            std::array<Motion, 4> motions{};
        };

        std::map<std::uint32_t, Map> maps;
        std::array<Map, layerCount> shownMaps;
        std::array<std::uint32_t, layerCount> shownSources{};
        std::uint32_t shownRoom = 0;
        bool areCircleTablesKnown = false;
        View view;

        std::optional<Format> CurrentFormat()
        {
            if (Cartridge::game == Cartridge::Game::Aria)
                return Format{ 0x88, 12, 8 };
            if (Cartridge::game == Cartridge::Game::Harmony)
                return Format{ 0x68, 8, 4 };
            return std::nullopt;
        }

        std::vector<std::uint8_t> Unpack(std::uint32_t address)
        {
            constexpr std::uint8_t packedMark = 0x10;
            constexpr std::uint32_t largestBlockSet = 0x10000;
            const std::uint8_t* source = Cartridge::Rom(address, 4);
            if (!source || source[0] != packedMark)
                return {};
            const std::uint32_t size = Read<std::uint32_t>(source) >> 8;
            const std::uint8_t* const end = Cartridge::rom + Cartridge::romSize;
            if (size > largestBlockSet)
                return {};
            source += 4;
            std::vector<std::uint8_t> output;
            output.reserve(size);
            while (output.size() < size && source < end)
            {
                const int flags = *source++;
                for (int bit = 0x80; bit && output.size() < size && source + 1 < end; bit >>= 1)
                {
                    if (!(flags & bit))
                    {
                        output.push_back(*source++);
                        continue;
                    }
                    const int token = source[0] << 8 | source[1];
                    source += 2;
                    const std::size_t distance = (token & 0xFFF) + 1u;
                    if (distance > output.size())
                        return {};
                    for (int i = 0; i < (token >> 12) + 3 && output.size() < size; ++i)
                        output.push_back(output[output.size() - distance]);
                }
            }
            return output;
        }

        Map Assemble(int blockColumns, int blockRows, const std::uint8_t* layout, const std::uint8_t* blocks,
                     std::size_t blockCount)
        {
            constexpr std::size_t blockBytes = tilesPerBlock * tilesPerBlock * sizeof(std::uint16_t);
            Map map{ blockColumns * tilesPerBlock, blockRows * tilesPerBlock, {} };
            map.entries.resize(static_cast<std::size_t>(map.columns) * map.rows);
            for (int y = 0; y < map.rows; ++y)
            {
                for (int x = 0; x < map.columns; ++x)
                {
                    const int cell = y / tilesPerBlock * blockColumns + x / tilesPerBlock;
                    const auto block = Read<std::uint16_t>(layout + cell * 2);
                    const std::size_t index = block & 0x3FFF;
                    if (index >= blockCount)
                        continue;
                    const int column = block & 0x4000 ? tilesPerBlock - 1 - x % tilesPerBlock : x % tilesPerBlock;
                    const int row = block & 0x8000 ? tilesPerBlock - 1 - y % tilesPerBlock : y % tilesPerBlock;
                    const std::size_t tile = index * blockBytes + (row * tilesPerBlock + column) * 2;
                    const int flips = (block & 0x4000 ? 0x400 : 0) ^ (block & 0x8000 ? 0x800 : 0);
                    map.entries[static_cast<std::size_t>(y) * map.columns + x] =
                        static_cast<std::uint16_t>(Read<std::uint16_t>(blocks + tile) ^ flips);
                }
            }
            return map;
        }

        Map Build(std::uint32_t meta)
        {
            constexpr int blocksPerScreen = 8;
            constexpr int largestRoom = 32;
            constexpr std::size_t blockSetHeader = 4;
            constexpr std::size_t blockBytes = tilesPerBlock * tilesPerBlock * sizeof(std::uint16_t);
            const std::uint8_t* const record = Cartridge::Rom(meta, 16);
            if (!record || record[0] == 0 || record[1] == 0 || record[0] > largestRoom || record[1] > largestRoom)
                return {};
            const int blockColumns = record[0] * blocksPerScreen;
            const int blockRows = record[1] * blocksPerScreen;
            std::vector<std::uint8_t> blocks = Unpack(Read<std::uint32_t>(record + 4));
            const std::uint8_t* const layout =
                Cartridge::Rom(Read<std::uint32_t>(record + 12), static_cast<std::size_t>(blockColumns) * blockRows * 2);
            if (!layout || blocks.size() <= blockSetHeader)
                return {};
            blocks.erase(blocks.begin(), blocks.begin() + blockSetHeader);
            blocks.insert(blocks.begin(), blockBytes, 0);
            return Assemble(blockColumns, blockRows, layout, blocks.data(), blocks.size() / blockBytes);
        }

        const Map* Find(std::uint32_t meta)
        {
            const auto [entry, isNew] = maps.try_emplace(meta);
            if (isNew)
                entry->second = Build(meta);
            return entry->second.entries.empty() ? nullptr : &entry->second;
        }

        bool IsShown(const Map& map, int background)
        {
            constexpr int visibleColumns = stockWidth / 8;
            constexpr int visibleRows = stockHeight / 8;
            constexpr int requiredPercent = 60;
            const int firstColumn = Video::ScrollX(background) >> 3;
            const int firstRow = Video::ScrollY(background) >> 3;
            int compared = 0;
            int equal = 0;
            for (int y = 0; y < visibleRows; ++y)
            {
                for (int x = 0; x < visibleColumns; ++x)
                {
                    const int column = firstColumn + x;
                    const int row = firstRow + y;
                    if (column < 0 || row < 0 || column >= map.columns || row >= map.rows)
                        continue;
                    ++compared;
                    equal += map.entries[static_cast<std::size_t>(row) * map.columns + column] ==
                             Video::MapEntry(background, column, row);
                }
            }
            return compared > 0 && equal * 100 >= compared * requiredPercent;
        }

        void AddLayer(View& found, int background, const Map* map, int singleScreenWidth, Motion motion)
        {
            const bool isMain = !found.hasMainLayer && map;
            const bool isOneScreen = map && map->columns == tilesPerScreen && map->rows == tilesPerScreen;
            const bool isWithRoom = isMain || motion == Motion::WithRoom;
            found.hasMainLayer = found.hasMainLayer || isMain;
            found.isBackdrop[background] = !map || (isOneScreen && !isWithRoom);
            found.isRepeated[background] = map && map->columns == tilesPerScreen && !isWithRoom;
            found.maps[background] = found.isBackdrop[background] ? nullptr : map;
            found.motions[background] = isMain ? Motion::WithRoom : motion;
            if (!isMain || !IsShown(*map, background))
                return;
            found.isActive = true;
            found.left = -Video::ScrollX(background);
            found.scrollY = Video::ScrollY(background);
            found.height = map->rows * 8;
            found.right = found.left + (map->columns == tilesPerScreen ? singleScreenWidth : map->columns * 8);
        }

        int DrawnColumns(const Map& map)
        {
            const auto isBlank = [&map](int column)
            {
                for (int row = 0; row < map.rows; ++row)
                    if (map.entries[static_cast<std::size_t>(row) * map.columns + column] != 0)
                        return false;
                return true;
            };
            int columns = map.columns;
            while (columns > 0 && isBlank(columns - 1))
                --columns;
            return columns;
        }

        const Map* ShownMap(int index, std::uint32_t meta)
        {
            const Map* const original = Find(meta);
            if (!original)
                return nullptr;
            if (shownSources[index] != meta)
            {
                shownMaps[index] = *original;
                shownMaps[index].drawnColumns = DrawnColumns(*original);
                shownSources[index] = meta;
            }
            return &shownMaps[index];
        }

        void KeepChangedTiles()
        {
            for (int i = 0; i < layerCount; ++i)
            {
                const int background = i + 1;
                Map& map = shownMaps[i];
                if (view.maps[background] != &map || !IsShown(map, background))
                    continue;
                const int firstColumn = std::max((Video::ScrollX(background) + 7) >> 3, 0);
                const int firstRow = std::max((Video::ScrollY(background) + 7) >> 3, 0);
                const int endColumn = std::min((Video::ScrollX(background) + stockWidth) >> 3, map.columns);
                const int endRow = std::min((Video::ScrollY(background) + stockHeight) >> 3, map.rows);
                for (int row = firstRow; row < endRow; ++row)
                    for (int column = firstColumn; column < endColumn; ++column)
                        map.entries[static_cast<std::size_t>(row) * map.columns + column] =
                            Video::MapEntry(background, column, row);
            }
        }

        View InspectRecord(const Format& format)
        {
            constexpr int fixedMotion = 0;
            constexpr int roomMotion = 1;
            View found;
            const std::uint32_t room = Cartridge::WorkMemory(format.currentRoom);
            if (room != shownRoom)
            {
                shownRoom = room;
                shownSources = {};
            }
            const std::uint8_t* const record = Cartridge::Rom(room, 0x24);
            const std::uint8_t* const layers =
                record ? Cartridge::Rom(Read<std::uint32_t>(record + 8), layerCount * format.layerSize) : nullptr;
            for (int i = 0; layers && i < layerCount; ++i)
            {
                const std::uint8_t* const layer = layers + i * format.layerSize;
                const int background = i + 1;
                if (Video::MapBase(Read<std::uint16_t>(layer + 2)) == Video::MapBase(Video::BackgroundControl(background)))
                    AddLayer(found, background, ShownMap(i, Read<std::uint32_t>(layer + format.metaOffset)), stockWidth,
                             layer[1] == fixedMotion ? Motion::Fixed : layer[1] == roomMotion ? Motion::WithRoom : Motion::Parallax);
                if (i == 0 && found.isActive)
                    found.room = room;
            }
            return found;
        }

        struct CircleLayer
        {
            std::uint16_t flags;
            std::uint16_t control;
            std::uint32_t blocks;
            std::uint32_t collision;
            std::uint32_t layout;
            std::uint16_t columns;
            std::uint16_t rows;
            std::uint32_t target;
            std::array<std::uint32_t, 10> scroll;
        };
        static_assert(sizeof(CircleLayer) == 0x40);

        struct CircleCache
        {
            CircleLayer source{};
            std::vector<std::uint8_t> layout;
            Map map;
        };

        const Map* FindCircleLayer(const CircleLayer& layer, CircleCache& cache)
        {
            constexpr std::size_t largestLayout = 0x8000;
            constexpr std::size_t blockBytes = tilesPerBlock * tilesPerBlock * sizeof(std::uint16_t);
            constexpr std::size_t largestBlockCount = 0x1000;
            const std::size_t size = static_cast<std::size_t>(layer.columns) * layer.rows * 2;
            const std::uint8_t* const blocks = Cartridge::Rom(layer.blocks, blockBytes);
            const std::uint8_t* const layout = size && size <= largestLayout ? Cartridge::WorkMemoryBlock(layer.layout, size)
                                                                            : nullptr;
            if (!blocks || !layout)
                return nullptr;
            const bool isCurrent = cache.source.blocks == layer.blocks && cache.source.columns == layer.columns &&
                                   cache.layout.size() == size && std::memcmp(cache.layout.data(), layout, size) == 0;
            if (!isCurrent)
            {
                const auto remaining = static_cast<std::size_t>(Cartridge::rom + Cartridge::romSize - blocks) / blockBytes;
                cache.source = layer;
                cache.layout.assign(layout, layout + size);
                cache.map = Assemble(layer.columns, layer.rows, layout, blocks, std::min(remaining, largestBlockCount));
            }
            return &cache.map;
        }

        struct CircleTables
        {
            std::uint32_t rooms = 0;
            std::uint32_t layers = 0;
            std::uint32_t state = 0;
        };

        std::uint32_t LiteralLoadedAt(std::size_t instruction)
        {
            const std::size_t address = ((instruction + 4) & ~std::size_t{ 3 }) + Cartridge::rom[instruction] * 4u;
            return Read<std::uint32_t>(Cartridge::rom + address);
        }

        const CircleTables& FindCircleTables()
        {
            static CircleTables tables;
            if (areCircleTablesKnown)
                return tables;
            areCircleTablesKnown = true;
            tables = {};
            constexpr std::array<std::uint16_t, 5> roomLookup{ 0x0050, 0x1880, 0x0140, 0x6809, 0x180D };
            constexpr std::size_t codeSize = 0xD0000;
            constexpr std::size_t roomLiteral = 0x0A;
            constexpr std::size_t stateLiteral = 0x3A;
            constexpr std::size_t layerLiteral = 0x42;
            for (std::size_t at = stateLiteral; at < codeSize; at += 2)
            {
                if (std::memcmp(Cartridge::rom + at, roomLookup.data(), sizeof(roomLookup)) != 0)
                    continue;
                tables = { LiteralLoadedAt(at - roomLiteral), LiteralLoadedAt(at + layerLiteral), LiteralLoadedAt(at - stateLiteral) };
                break;
            }
            SPDLOG_INFO("Room tables {:x}, layers {:x}, state {:x}.", tables.rooms, tables.layers, tables.state);
            return tables;
        }

        std::uint32_t CurrentCircleRoom()
        {
            const std::uint8_t* const state = Cartridge::WorkMemoryBlock(FindCircleTables().state, 0x60);
            return state ? circleRoom | static_cast<std::uint32_t>(state[0x50] << 8 | state[0x51]) : 0;
        }

        View InspectCircle()
        {
            constexpr std::uint32_t firstLayer = 0x02023130;
            static std::array<CircleCache, layerCount> caches;
            View found;
            for (int i = 0; i < layerCount; ++i)
            {
                const int background = i + 1;
                const auto layer = Read<CircleLayer>(
                    Cartridge::WorkMemoryBlock(firstLayer + i * sizeof(CircleLayer), sizeof(CircleLayer)));
                if (layer.target && Video::MapBase(layer.control) == Video::MapBase(Video::BackgroundControl(background)))
                {
                    const bool isWithRoom = layer.columns == caches[0].source.columns && layer.rows == caches[0].source.rows &&
                                            Video::ScrollX(background) == Video::ScrollX(1) &&
                                            Video::ScrollY(background) == Video::ScrollY(1);
                    AddLayer(found, background, FindCircleLayer(layer, caches[i]), stockWidth,
                             isWithRoom ? Motion::WithRoom : Motion::Parallax);
                }
            }
            if (found.isActive)
                found.room = CurrentCircleRoom();
            return found;
        }

        View Inspect()
        {
            if (Cartridge::game == Cartridge::Game::Circle)
                return InspectCircle();
            const std::optional<Format> format = CurrentFormat();
            return format ? InspectRecord(*format) : View{};
        }

        void Forget()
        {
            maps.clear();
            shownRoom = 0;
            view = {};
            areCircleTablesKnown = false;
        }

        void Update()
        {
            const bool wasActive = view.isActive;
            const int previousWidth = view.right - view.left;
            view = Inspect();
            if (view.room && CurrentFormat())
                KeepChangedTiles();
            if (view.isActive != wasActive || view.right - view.left != previousWidth)
                SPDLOG_INFO("Room view {} ({} to {}).", view.isActive ? "on" : "off", view.left, view.right);
        }
    }
}

namespace Neighbours
{
    namespace
    {
        constexpr int cellSize = 256;
        constexpr std::uint16_t painted = 0x8000;

        struct RoomRecord
        {
            std::uint32_t display;
            std::uint32_t otherState;
            std::uint32_t layers;
            std::uint32_t graphics;
            std::array<std::uint32_t, 4> lists;
            std::uint16_t reserved;
            std::uint16_t position;
        };
        static_assert(sizeof(RoomRecord) == 0x24);

        struct Cell
        {
            int x = 0;
            int y = 0;
        };

        struct Picture
        {
            Size size;
            std::vector<std::uint16_t> pixels;
            std::vector<std::uint16_t> backdrop;
            bool isLeftAligned = true;
        };

        struct Link
        {
            std::uint32_t room;
            int left;
            int top;
        };

        struct Placed
        {
            const Picture* room;
            int left;
            int top;
        };

        std::map<std::pair<std::uint32_t, bool>, Picture> pictures;
        std::vector<Placed> placed;
        std::uint32_t placedAround = 0;

        bool IsHarmony()
        {
            return Cartridge::game == Cartridge::Game::Harmony;
        }

        const std::uint8_t* Layer(const RoomRecord& record, int index)
        {
            const int size = ::Room::CurrentFormat()->layerSize;
            return Cartridge::Rom(record.layers + index * size, size);
        }

        std::uint32_t LayerMeta(const std::uint8_t* layer)
        {
            return Read<std::uint32_t>(layer + ::Room::CurrentFormat()->metaOffset);
        }

        std::optional<RoomRecord> ReadRoom(std::uint32_t address)
        {
            const std::uint8_t* const data = address % 4 == 0 ? Cartridge::Rom(address, sizeof(RoomRecord)) : nullptr;
            if (!data)
                return std::nullopt;
            const auto record = Read<RoomRecord>(data);
            const std::uint8_t* const layer = Cartridge::Rom(record.layers, 12) ? Layer(record, 0) : nullptr;
            const std::uint8_t* const meta = layer ? Cartridge::Rom(LayerMeta(layer), 16) : nullptr;
            const bool isRoom = meta && Cartridge::Rom(record.graphics, 8) && meta[0] > 0 && meta[0] <= 32 && meta[1] > 0 &&
                                meta[1] <= 32;
            return isRoom ? std::optional(record) : std::nullopt;
        }

        Cell Position(const RoomRecord& record)
        {
            return { record.position & 0x7F, record.position >> 7 & 0x7F };
        }

        Cell SizeOf(const RoomRecord& record)
        {
            const std::uint8_t* const meta = Cartridge::Rom(LayerMeta(Layer(record, 0)), 16);
            return { meta[0], meta[1] };
        }

        int WidthOf(int cells)
        {
            return cells == 1 ? stockWidth : cells * cellSize;
        }

        int LeftOf(int origin, int cells, int target, int targetCells)
        {
            if (target >= origin + cells)
                return WidthOf(cells) + (target - origin - cells) * cellSize;
            if (target + targetCells <= origin)
                return -WidthOf(targetCells) - (origin - target - targetCells) * cellSize;
            return (target - origin) * cellSize;
        }

        std::vector<Link> Connected(const RoomRecord& record)
        {
            constexpr int mostDoors = 24;
            const int doorSize = IsHarmony() ? 12 : 16;
            const std::uint32_t list = record.lists[IsHarmony() ? 3 : 2];
            const int count = IsHarmony() ? mostDoors : std::min<int>(record.lists[3] & 0xFF, mostDoors);
            const Cell origin = Position(record);
            const Cell extent = SizeOf(record);
            std::vector<Link> connected;
            for (int i = 0; i < count; ++i)
            {
                const std::uint8_t* const door = Cartridge::Rom(list + i * doorSize, doorSize);
                if (!door)
                    break;
                const auto target = Read<std::uint32_t>(door);
                const std::optional<RoomRecord> room = ReadRoom(target);
                if (!room)
                    break;
                const Cell cell{ origin.x + static_cast<std::int8_t>(door[4]), origin.y + static_cast<std::int8_t>(door[5]) };
                const Cell start = Position(*room);
                const Cell size = SizeOf(*room);
                if (cell.x >= start.x && cell.x < start.x + size.x && cell.y >= start.y && cell.y < start.y + size.y)
                    connected.push_back({ target, LeftOf(origin.x, extent.x, start.x, size.x), (start.y - origin.y) * cellSize });
            }
            return connected;
        }

        void LoadTiles(std::vector<std::uint8_t>& memory, std::uint32_t wrapper, std::size_t target)
        {
            constexpr std::size_t header = 4;
            const std::uint8_t* const description = Cartridge::Rom(wrapper, 8);
            if (!description)
                return;
            const std::vector<std::uint8_t> data = ::Room::Unpack(Read<std::uint32_t>(description + 4));
            if (data.size() > header && target < memory.size())
                std::memcpy(memory.data() + target, data.data() + header, std::min(data.size() - header, memory.size() - target));
        }

        std::vector<std::uint8_t> LoadGraphics(const RoomRecord& record)
        {
            constexpr std::size_t backgroundMemory = 0x10000;
            constexpr int slots = 8;
            std::vector<std::uint8_t> memory(backgroundMemory);
            for (int i = 0; i < slots; ++i)
            {
                if (IsHarmony())
                {
                    const std::uint32_t entry = record.graphics + i * 4;
                    if (i > 2 || entry >= record.lists[0] || !Cartridge::Rom(entry, 4))
                        break;
                    LoadTiles(memory, Read<std::uint32_t>(Cartridge::Rom(entry, 4)), i * 0x2000);
                    continue;
                }
                const std::uint8_t* const entry = Cartridge::Rom(record.graphics + i * 8, 8);
                if (!entry || !Cartridge::Rom(Read<std::uint32_t>(entry), 8))
                    break;
                LoadTiles(memory, Read<std::uint32_t>(entry), Read<std::uint16_t>(entry + 4) * 0x800);
            }
            return memory;
        }

        void CopyPalette(std::array<std::uint16_t, 256>& colors, std::uint32_t address, int target, int source, int count)
        {
            constexpr int rowBytes = 32;
            const std::uint8_t* const header = Cartridge::Rom(address, 4);
            const int available = header ? Read<std::uint16_t>(header + 2) : 0;
            count = std::min({ count, available - source, 16 - target });
            const std::uint8_t* const rows =
                count > 0 ? Cartridge::Rom(address + 4 + source * rowBytes, static_cast<std::size_t>(count) * rowBytes) : nullptr;
            if (rows)
                std::memcpy(&colors[target * 16], rows, static_cast<std::size_t>(count) * rowBytes);
        }

        std::array<std::uint16_t, 256> LoadPalette(const RoomRecord& record)
        {
            constexpr int mostEntries = 8;
            std::array<std::uint16_t, 256> colors{};
            const std::uint32_t list = record.lists[IsHarmony() ? 1 : 0];
            if (IsHarmony())
            {
                if (const std::uint8_t* const first = Cartridge::Rom(list + 4, 4))
                    CopyPalette(colors, Read<std::uint32_t>(first), 0, 0, 16);
                return colors;
            }
            for (int i = 0; i < mostEntries; ++i)
            {
                const std::uint8_t* const entry = Cartridge::Rom(list + i * 8, 8);
                if (!entry || !Cartridge::Rom(Read<std::uint32_t>(entry), 4))
                    break;
                CopyPalette(colors, Read<std::uint32_t>(entry), entry[4], entry[5], entry[6]);
            }
            return colors;
        }

        std::uint16_t Mix(std::uint16_t first, std::uint16_t second)
        {
            constexpr std::uint16_t withoutLowBits = 0x7BDE;
            return static_cast<std::uint16_t>(((first & withoutLowBits) >> 1) + ((second & withoutLowBits) >> 1));
        }

        void PaintTile(std::uint16_t* target, int stride, const std::uint8_t* tiles, std::size_t size, std::uint16_t control,
                       std::uint16_t entry, const std::array<std::uint16_t, 256>& colors, bool isTransparent)
        {
            const bool isFullPalette = control & 0x80;
            const std::size_t bytes = isFullPalette ? 64 : 32;
            const std::size_t offset = (entry & 0x3FF) * bytes;
            if (offset + bytes > size)
                return;
            const std::uint8_t* const tile = tiles + offset;
            const int palette = isFullPalette ? 0 : (entry >> 12) * 16;
            for (int y = 0; y < 8; ++y)
            {
                const int row = entry & 0x800 ? 7 - y : y;
                for (int x = 0; x < 8; ++x)
                {
                    const int column = entry & 0x400 ? 7 - x : x;
                    const int index = isFullPalette ? tile[row * 8 + column] : tile[row * 4 + column / 2] >> (column & 1) * 4 & 15;
                    if (!index)
                        continue;
                    std::uint16_t& pixel = target[y * stride + x];
                    const std::uint16_t color = colors[palette + index];
                    pixel = painted | (isTransparent && pixel ? Mix(color, pixel) : color);
                }
            }
        }

        void PaintLayer(Picture& room, const ::Room::Map* map, std::uint16_t control, const std::vector<std::uint8_t>& tiles,
                        const std::array<std::uint16_t, 256>& colors, bool isTransparent = false)
        {
            if (!map || map->entries.empty())
                return;
            const int width = room.size.width;
            const int height = room.size.height;
            const bool isSingleScreen = map->columns == ::Room::tilesPerScreen && width < cellSize;
            const int shift = room.isLeftAligned || isSingleScreen ? 0 : map->columns - width / 8;
            const int tileBase = (control >> 2 & 3) * 0x4000;
            const std::uint8_t* const source = tiles.data() + tileBase;
            const std::size_t sourceSize = tiles.size() - tileBase;
            for (int row = 0; row < height / 8; ++row)
            {
                for (int column = 0; column < width / 8; ++column)
                {
                    const int mapColumn = ((column + shift) % map->columns + map->columns) % map->columns;
                    const std::uint16_t entry =
                        map->entries[static_cast<std::size_t>(row % map->rows) * map->columns + mapColumn];
                    PaintTile(&room.pixels[static_cast<std::size_t>(row) * 8 * width + column * 8], width, source, sourceSize,
                              control, entry, colors, isTransparent);
                }
            }
        }

        bool IsBlended(const RoomRecord& record, int layer)
        {
            constexpr int alphaEffect = 1;
            const std::uint32_t control = IsHarmony() ? 0 : record.lists[3] >> 16;
            return (control >> 6 & 3) == alphaEffect && control >> (layer + 1) & 1;
        }

        bool IsBackdrop(const Picture& picture, const std::uint8_t* layer, const ::Room::Map& map)
        {
            constexpr int firstDepthBehindRoom = 0x1A;
            constexpr int fixedToScreen = 0;
            const bool isOneScreen = map.columns == ::Room::tilesPerScreen && map.rows == ::Room::tilesPerScreen;
            const bool isSmallerThanRoom = picture.size.width > cellSize || picture.size.height > cellSize;
            return layer[0] >= firstDepthBehindRoom && isOneScreen && (isSmallerThanRoom || layer[1] == fixedToScreen);
        }

        void Paint(Picture& picture, const RoomRecord& record)
        {
            const std::vector<std::uint8_t> tiles = LoadGraphics(record);
            const auto colors = LoadPalette(record);
            const bool hasAffineLayer = (record.display & 7) == 1;
            std::vector<const std::uint8_t*> layers;
            for (int i = 0; i < ::Room::layerCount; ++i)
                if (const std::uint8_t* const layer = Layer(record, i); layer && !(hasAffineLayer && i > 0))
                    layers.push_back(layer);
            std::ranges::stable_sort(layers, [](const std::uint8_t* a, const std::uint8_t* b) { return a[0] > b[0]; });
            for (const std::uint8_t* const layer : layers)
            {
                const ::Room::Map* const map = ::Room::Find(LayerMeta(layer));
                const auto control = Read<std::uint16_t>(layer + 2);
                const bool isTransparent = IsBlended(record, static_cast<int>((layer - Layer(record, 0)) / (Layer(record, 1) - Layer(record, 0))));
                if (!map || !IsBackdrop(picture, layer, *map))
                {
                    PaintLayer(picture, map, control, tiles, colors, isTransparent);
                    continue;
                }
                Picture backdrop{ { cellSize, cellSize }, std::move(picture.backdrop), {}, true };
                backdrop.pixels.resize(static_cast<std::size_t>(cellSize) * cellSize);
                PaintLayer(backdrop, map, control, tiles, colors);
                picture.backdrop = std::move(backdrop.pixels);
            }
        }

        struct CircleRoomRecord
        {
            struct Transfer
            {
                std::uint32_t source;
                std::uint32_t target;
                std::uint32_t size;
            };
            struct LayerLink
            {
                std::uint32_t index;
                std::uint32_t reserved;
                std::uint32_t layout;
                std::uint32_t layoutSize;
            };
            std::array<Transfer, 3> graphics;
            Transfer palette;
            std::array<LayerLink, 2> layers;
            std::uint32_t reserved;
            std::uint32_t backdrop;
            std::uint32_t effects;
            std::uint32_t exits;
        };
        static_assert(sizeof(CircleRoomRecord) == 0x60);

        struct CircleExit
        {
            std::uint32_t room;
            int direction;
            int column;
            int row;
        };

        struct CircleRoom
        {
            Size size;
            std::vector<CircleExit> exits;
        };

        std::map<std::uint32_t, CircleRoom> circleRooms;

        std::uint32_t CircleId(int sector, int room)
        {
            return ::Room::circleRoom | static_cast<std::uint32_t>(sector << 8 | room);
        }

        std::optional<CircleRoomRecord> ReadCircleRoom(std::uint32_t id)
        {
            constexpr std::uint32_t sectorCount = 16;
            const std::uint32_t sector = id >> 8 & 0xFF;
            const std::uint8_t* const list =
                sector < sectorCount ? Cartridge::Rom(::Room::FindCircleTables().rooms + sector * 4, 4) : nullptr;
            const std::uint8_t* const record =
                list ? Cartridge::Rom(Read<std::uint32_t>(list) + (id & 0xFF) * sizeof(CircleRoomRecord), sizeof(CircleRoomRecord))
                     : nullptr;
            return record ? std::optional(Read<CircleRoomRecord>(record)) : std::nullopt;
        }

        std::optional<::Room::CircleLayer> ReadCircleLayer(const CircleRoomRecord::LayerLink& link)
        {
            constexpr std::uint32_t mostLayers = 0x400;
            const std::uint8_t* const data =
                link.index < mostLayers ? Cartridge::Rom(::Room::FindCircleTables().layers + link.index * sizeof(::Room::CircleLayer),
                                                         sizeof(::Room::CircleLayer))
                                        : nullptr;
            if (!data)
                return std::nullopt;
            const auto layer = Read<::Room::CircleLayer>(data);
            const std::size_t size = static_cast<std::size_t>(layer.columns) * layer.rows * 2;
            const bool isUsable = size > 0 && size <= link.layoutSize && Cartridge::Rom(link.layout, size) &&
                                  Cartridge::Rom(layer.blocks, 32);
            return isUsable ? std::optional(layer) : std::nullopt;
        }

        ::Room::Map CircleMap(const CircleRoomRecord::LayerLink& link, const ::Room::CircleLayer& layer)
        {
            constexpr std::size_t blockBytes = 32;
            const std::uint8_t* const blocks = Cartridge::Rom(layer.blocks, blockBytes);
            const auto remaining = static_cast<std::size_t>(Cartridge::rom + Cartridge::romSize - blocks) / blockBytes;
            return ::Room::Assemble(layer.columns, layer.rows, Cartridge::Rom(link.layout, 2), blocks, remaining);
        }

        Size CircleSize(const ::Room::CircleLayer& layer)
        {
            constexpr int blockSize = 32;
            constexpr int singleScreen = 8;
            return { layer.columns == singleScreen ? stockWidth : layer.columns * blockSize, layer.rows * blockSize };
        }

        std::vector<CircleExit> CircleExits(const CircleRoomRecord& record, const ::Room::CircleLayer& layer)
        {
            constexpr int firstMarker = 0x18;
            constexpr int mostExits = 8;
            constexpr int tilesPerBlock = ::Room::tilesPerBlock;
            constexpr int cellsPerBlock = tilesPerBlock * tilesPerBlock;
            std::array<std::optional<Cell>, mostExits> found;
            const std::uint8_t* const layout = Cartridge::Rom(record.layers[0].layout, 2);
            for (int row = 0; row < layer.rows; ++row)
            {
                for (int column = 0; column < layer.columns; ++column)
                {
                    const auto block = Read<std::uint16_t>(layout + (row * layer.columns + column) * 2);
                    const std::uint8_t* const cells =
                        Cartridge::Rom(layer.collision + (block & 0x3FFF) * cellsPerBlock, cellsPerBlock);
                    for (int i = 0; cells && i < cellsPerBlock; ++i)
                    {
                        const int marker = cells[i] - firstMarker;
                        if (marker < 0 || marker >= mostExits)
                            continue;
                        const int x = block & 0x4000 ? tilesPerBlock - 1 - i % tilesPerBlock : i % tilesPerBlock;
                        const int y = block & 0x8000 ? tilesPerBlock - 1 - i / tilesPerBlock : i / tilesPerBlock;
                        const Cell cell{ column * tilesPerBlock + x, row * tilesPerBlock + y };
                        auto& exit = found[marker];
                        exit = exit ? Cell{ std::min(exit->x, cell.x), std::min(exit->y, cell.y) } : cell;
                    }
                }
            }
            std::vector<CircleExit> exits;
            for (int i = 0; i < mostExits; ++i)
            {
                const std::uint8_t* const exit = Cartridge::Rom(record.exits + i * 8, 8);
                if (found[i] && exit && exit[2] >= 1 && exit[2] <= 4)
                    exits.push_back({ CircleId(exit[0], exit[1]), exit[2], found[i]->x, found[i]->y });
            }
            return exits;
        }

        const CircleRoom* FindCircleRoom(std::uint32_t id)
        {
            const auto [entry, isNew] = circleRooms.try_emplace(id);
            if (isNew)
            {
                const std::optional<CircleRoomRecord> record = ReadCircleRoom(id);
                const auto layer = record ? ReadCircleLayer(record->layers[0]) : std::nullopt;
                if (layer)
                    entry->second = { CircleSize(*layer), CircleExits(*record, *layer) };
            }
            return entry->second.size.width > 0 ? &entry->second : nullptr;
        }

        std::vector<Link> CircleLinks(std::uint32_t id)
        {
            constexpr std::array<int, 5> opposite{ 0, 2, 1, 4, 3 };
            enum Direction
            {
                Right = 1,
                Left,
                Up,
                Down
            };
            std::vector<Link> links;
            const CircleRoom* const room = FindCircleRoom(id);
            if (!room)
                return links;
            for (std::size_t i = 0; i < room->exits.size(); ++i)
            {
                const CircleExit& exit = room->exits[i];
                const CircleRoom* const target = FindCircleRoom(exit.room);
                if (!target)
                    continue;
                auto position = std::count_if(room->exits.begin(), room->exits.begin() + static_cast<std::ptrdiff_t>(i),
                                              [&](const CircleExit& other)
                                              { return other.room == exit.room && other.direction == exit.direction; });
                for (const CircleExit& back : target->exits)
                {
                    if (back.room != id || back.direction != opposite[exit.direction] || position-- > 0)
                        continue;
                    int left = (exit.column - back.column) * 8;
                    int top = (exit.row - back.row) * 8;
                    if (exit.direction == Right)
                        left = room->size.width;
                    else if (exit.direction == Left)
                        left = -target->size.width;
                    else if (exit.direction == Up)
                        top = -target->size.height;
                    else
                        top = room->size.height;
                    links.push_back({ exit.room, left, top });
                    break;
                }
            }
            return links;
        }

        void PaintCircle(Picture& picture, const CircleRoomRecord& record)
        {
            constexpr std::uint32_t videoMemory = 0x06000000;
            constexpr std::uint32_t colorMemory = 0x05000000;
            std::vector<std::uint8_t> tiles(0x10000);
            for (const auto& graphics : record.graphics)
            {
                const std::vector<std::uint8_t> data = ::Room::Unpack(graphics.source);
                const std::size_t target = graphics.target - videoMemory;
                if (target < tiles.size())
                    std::memcpy(tiles.data() + target, data.data(), std::min(data.size(), tiles.size() - target));
            }
            std::array<std::uint16_t, 256> colors{};
            const std::size_t colorOffset = record.palette.target - colorMemory;
            const std::uint8_t* const palette = Cartridge::Rom(record.palette.source, record.palette.size);
            if (palette && colorOffset < sizeof(colors))
                std::memcpy(reinterpret_cast<std::uint8_t*>(colors.data()) + colorOffset, palette,
                            std::min<std::size_t>(record.palette.size, sizeof(colors) - colorOffset));
            for (std::size_t i = record.layers.size(); i-- > 0;)
            {
                const auto layer = ReadCircleLayer(record.layers[i]);
                if (!layer)
                    continue;
                const ::Room::Map map = CircleMap(record.layers[i], *layer);
                PaintLayer(picture, &map, layer->control, tiles, colors);
            }
        }

        bool IsCircle(std::uint32_t id)
        {
            return Cartridge::game == Cartridge::Game::Circle && id & ::Room::circleRoom;
        }

        std::optional<Size> SizeOfRoom(std::uint32_t id)
        {
            if (IsCircle(id))
            {
                const CircleRoom* const room = FindCircleRoom(id);
                return room ? std::optional(room->size) : std::nullopt;
            }
            const std::optional<RoomRecord> record = ReadRoom(id);
            if (!record)
                return std::nullopt;
            const Cell size = SizeOf(*record);
            return Size{ WidthOf(size.x), size.y * cellSize };
        }

        std::vector<Link> Links(std::uint32_t id)
        {
            if (IsCircle(id))
                return CircleLinks(id);
            const std::optional<RoomRecord> record = ReadRoom(id);
            return record ? Connected(*record) : std::vector<Link>{};
        }

        const Picture* Find(std::uint32_t id, Size size, bool isLeftAligned)
        {
            const auto [entry, isNew] = pictures.try_emplace({ id, isLeftAligned });
            Picture& picture = entry->second;
            if (isNew)
            {
                picture.size = size;
                picture.isLeftAligned = isLeftAligned;
                picture.pixels.assign(static_cast<std::size_t>(size.width) * size.height, 0);
                if (IsCircle(id))
                    PaintCircle(picture, *ReadCircleRoom(id));
                else
                    Paint(picture, *ReadRoom(id));
            }
            return &picture;
        }

        int LeftFrom(std::uint32_t center, std::uint32_t room)
        {
            const std::optional<RoomRecord> from = ReadRoom(center);
            const std::optional<RoomRecord> to = ReadRoom(room);
            return from && to ? LeftOf(Position(*from).x, SizeOf(*from).x, Position(*to).x, SizeOf(*to).x) : 0;
        }

        void Place(std::uint32_t center, int margin, int marginY)
        {
            constexpr std::size_t mostPlaced = 24;
            constexpr std::size_t mostVisited = 200;
            placed.clear();
            placedAround = center;
            if (pictures.size() > mostPlaced)
                pictures.clear();
            const std::optional<Size> size = SizeOfRoom(center);
            if (!size)
                return;
            std::vector<std::uint32_t> seen{ center };
            if (!IsCircle(center))
                seen.push_back(ReadRoom(center)->otherState);
            std::vector<Link> waiting = Links(center);
            for (std::size_t i = 0; i < waiting.size() && i < mostVisited && placed.size() < mostPlaced; ++i)
            {
                Link link = waiting[i];
                if (!IsCircle(center))
                    link.left = LeftFrom(center, link.room);
                if (std::ranges::find(seen, link.room) != seen.end())
                    continue;
                seen.push_back(link.room);
                const std::optional<Size> extent = SizeOfRoom(link.room);
                if (!extent)
                    continue;
                const bool isBeside = link.top < size->height + marginY && link.top + extent->height > -marginY;
                const bool isOverCenter = link.top < size->height && link.top + extent->height > 0 && link.left < size->width &&
                                          link.left + extent->width > 0;
                const bool isNear = link.left < size->width + margin && link.left + extent->width > -margin;
                if (isOverCenter || !isNear)
                    continue;
                for (const Link& next : Links(link.room))
                    waiting.push_back({ next.room, link.left + next.left, link.top + next.top });
                if (isBeside)
                    placed.push_back({ Find(link.room, *extent, link.left >= size->width), link.left, link.top });
            }
        }

        void Clear()
        {
            placed.clear();
            placedAround = 0;
        }

        void Forget()
        {
            Clear();
            pictures.clear();
            circleRooms.clear();
        }

        void Update(int margin, int marginY)
        {
            const std::uint32_t room = ::Room::view.room;
            if (!room || room == placedAround)
                return;
            LARGE_INTEGER start;
            LARGE_INTEGER end;
            LARGE_INTEGER frequency;
            QueryPerformanceCounter(&start);
            Place(room, margin, marginY);
            QueryPerformanceCounter(&end);
            QueryPerformanceFrequency(&frequency);
            SPDLOG_INFO("Room {:x}: {} neighbours painted in {:.1f} ms.", room, placed.size(),
                        static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
        }

        int BackdropScroll()
        {
            constexpr int centered = (cellSize - stockHeight) / 2;
            for (int background = 3; background > 0; --background)
                if (::Room::view.isBackdrop[background])
                    return Video::ScrollY(background);
            return centered;
        }

        std::uint16_t Color(int roomX, int roomY, int screenX, int line)
        {
            for (const auto& [room, left, top] : placed)
            {
                const int x = roomX - left;
                const int y = roomY - top;
                const int width = room->size.width;
                if (x < 0 || y < 0 || x >= width || y >= room->size.height)
                    continue;
                const std::uint16_t pixel = room->pixels[static_cast<std::size_t>(y) * width + x];
                if (pixel || room->backdrop.empty())
                    return pixel & ~painted;
                const std::size_t row = (line + BackdropScroll()) & (cellSize - 1);
                return room->backdrop[row * cellSize + (screenX & (cellSize - 1))] & ~painted;
            }
            return 0;
        }
    }
}

namespace SpriteRange
{
    namespace
    {
        constexpr int firstLeftPosition = 376;
        constexpr int widestSprite = 64;
        constexpr int widestMargin = 104;
        constexpr std::size_t testSize = 6;

        using RangeTest = std::array<std::uint16_t, testSize>;

        constexpr RangeTest originalTest{ 0x0060, 0x1818, 0x2800, 0xDD1C, 0x2BEF, 0xDC1A };

        std::uint8_t* romTest = nullptr;
        std::uint8_t* fastTest = nullptr;

        RangeTest WiderTest(int margin)
        {
            constexpr std::uint16_t loadOffset = 0x2000;
            constexpr std::uint16_t addPosition = 0x1818;
            constexpr std::uint16_t divideByEight = 0x08C0;
            constexpr std::uint16_t compare = 0x2800;
            constexpr std::uint16_t skipWhenHigher = 0xD81B;
            constexpr std::uint16_t nothing = 0x46C0;
            const int offset = std::min(margin, widestMargin) + widestSprite;
            const int last = (stockWidth + offset + std::min(margin, widestMargin)) / 8;
            return { static_cast<std::uint16_t>(loadOffset | offset), addPosition,     divideByEight,
                     static_cast<std::uint16_t>(compare | last),      skipWhenHigher, nothing };
        }

        std::uint8_t* FindTest(std::uint8_t* memory, std::size_t size)
        {
            for (std::size_t i = 0; i + sizeof(RangeTest) <= size; i += 2)
                if (std::memcmp(memory + i, originalTest.data(), sizeof(RangeTest)) == 0)
                    return memory + i;
            return nullptr;
        }

        void Widen(std::uint8_t* test, const RangeTest& wider)
        {
            if (test && std::memcmp(test, originalTest.data(), sizeof(RangeTest)) == 0)
                std::memcpy(test, wider.data(), sizeof(RangeTest));
        }

        void Forget()
        {
            romTest = nullptr;
            fastTest = nullptr;
        }

        void Update(int margin)
        {
            constexpr std::size_t codeSize = 0xD0000;
            constexpr std::size_t fastMemoryOffset = 0x40018;
            constexpr std::size_t fastMemorySize = 0x8000;
            if (Cartridge::game != Cartridge::Game::Circle)
                return;
            const RangeTest wider = WiderTest(margin);
            if (!romTest)
            {
                romTest = FindTest(Cartridge::rom, codeSize);
                SPDLOG_INFO("Sprite range test {}.", romTest ? "widened" : "not found");
            }
            if (romTest && !fastTest)
                fastTest = FindTest(Cartridge::machine + fastMemoryOffset, fastMemorySize);
            Widen(romTest, wider);
            Widen(fastTest, wider);
        }
    }
}

namespace SideColumns
{
    namespace
    {
        constexpr int transparent = -1;
        constexpr int lowestPriority = 4;
        constexpr int spriteLayer = 4;
        constexpr int backdropLayer = 5;
        constexpr int spritePalette = 256;

        struct Sprite
        {
            int color = transparent;
            int priority = lowestPriority;
            bool isSemiTransparent = false;
            bool isWindow = false;
        };

        using SpriteLine = std::array<Sprite, widestPicture>;

        int margin = 0;
        int marginY = 0;
        std::array<std::array<std::uint16_t, widestPicture>, tallestPicture> picture;

        bool IsStockLine(int line)
        {
            return line >= 0 && line < stockHeight;
        }

        Size drawn;

        void MeasureDrawnSize()
        {
            drawn = {};
            for (int background = 1; background < 4; ++background)
            {
                const Room::Map* const map = Room::view.maps[background];
                if (!map || Room::view.motions[background] != Room::Motion::WithRoom)
                    continue;
                const std::uint16_t control = Video::BackgroundControl(background);
                const auto isEmpty = [&](int column, int row)
                { return Video::IsEmptyTile(control, map->entries[static_cast<std::size_t>(row) * map->columns + column]); };
                const auto isEmptyColumn = [&](int column)
                {
                    for (int row = 0; row < map->rows; ++row)
                        if (!isEmpty(column, row))
                            return false;
                    return true;
                };
                const auto isEmptyRow = [&](int row)
                {
                    for (int column = 0; column < map->columns; ++column)
                        if (!isEmpty(column, row))
                            return false;
                    return true;
                };
                int columns = map->columns;
                int rows = map->rows;
                while (columns > 1 && isEmptyColumn(columns - 1))
                    --columns;
                while (rows > 1 && isEmptyRow(rows - 1))
                    --rows;
                drawn = { std::max(drawn.width, columns * 8), std::max(drawn.height, rows * 8) };
            }
        }

        struct Rows
        {
            int top = 0;
            int bottom = 0;
        };

        std::array<Rows, 4> usedRows;

        Rows CameraRows(int height)
        {
            constexpr int screen = Room::tilesPerScreen * 8;
            constexpr int ariaBorder = (screen - stockHeight) / 2;
            if (Cartridge::game == Cartridge::Game::Aria)
                return { ariaBorder, height - ariaBorder };
            if (Cartridge::game == Cartridge::Game::Harmony && height == screen)
                return { 0, stockHeight };
            return { 0, height };
        }

        template <typename Entry>
        Rows FindUsedRows(int columns, int rows, int scrollY, bool isWithRoom, Entry entry)
        {
            const int spareRows = Cartridge::game == Cartridge::Game::Harmony ? 1 : 2;
            constexpr int largestShake = 8;
            const int height = rows * 8;
            Rows camera = CameraRows(height);
            if (isWithRoom && drawn.height >= scrollY + stockHeight)
                camera.bottom = std::min(camera.bottom, std::max(drawn.height, camera.top + stockHeight));
            if (scrollY < camera.top - largestShake || scrollY + stockHeight > camera.bottom + largestShake)
                return { std::min(0, scrollY - stockHeight), std::max(height, scrollY + 2 * stockHeight) };
            const auto isDrawn = [&](int row)
            {
                row = (row % rows + rows) % rows;
                for (int column = 1; column < columns; ++column)
                    if (entry(column, row) != entry(0, row))
                        return true;
                return false;
            };
            const bool hasSpareRows = camera.bottom - camera.top < height;
            int first = camera.top / 8;
            int last = camera.bottom / 8 - 1;
            for (int i = 0; hasSpareRows && i < spareRows && isDrawn(first - 1); ++i)
                --first;
            for (int i = 0; hasSpareRows && i < spareRows && isDrawn(last + 1); ++i)
                ++last;
            return { first * 8, (last + 1) * 8 };
        }

        int RowToDraw(int y, Rows used)
        {
            return y < used.top ? 2 * used.top - 1 - y : y >= used.bottom ? 2 * used.bottom - 1 - y : y;
        }

        void PrepareRows()
        {
            for (int background = 1; (marginY > 0 || Look::IsActive()) && background < 4; ++background)
            {
                const int scrollY = Video::ScrollY(background);
                if (const Room::Map* const map = Room::view.maps[background]; map && !map->entries.empty())
                    usedRows[background] = FindUsedRows(map->columns, map->rows, scrollY, Room::view.motions[background] == Room::Motion::WithRoom, [map](int column, int row)
                                                        { return map->entries[static_cast<std::size_t>(row) * map->columns + column]; });
                else
                    usedRows[background] = FindUsedRows(Room::tilesPerScreen, Room::tilesPerScreen, scrollY, false,
                                                        [background](int column, int row)
                                                        { return Video::MapEntry(background, column, row); });
            }
        }

        struct Offset
        {
            int x = 0;
            int y = 0;
        };

        struct Affine
        {
            int x;
            int y;
        };

        Affine AffineStart(int background)
        {
            const int index = background - 2;
            const std::size_t registers = 0x20 + index * 0x10;
            const auto parameter = [registers](int i) { return static_cast<std::int16_t>(Video::Register(registers + i * 2)); };
            const auto reload = Read<std::uint32_t>(Video::state + Video::affineReloadOffset) >> (index * 2);
            const auto start = [registers](int i)
            {
                const std::uint32_t raw = Video::Register(registers + 8 + i * 4) | Video::Register(registers + 10 + i * 4) << 16;
                return static_cast<int>(raw << 4) >> 4;
            };
            const int x = reload & 1 ? start(0) : Read<int>(Video::state + Video::affineXOffset + index * 4) + parameter(1);
            const int y = reload & 2 ? start(1) : Read<int>(Video::state + Video::affineYOffset + index * 4) + parameter(3);
            return { x, y };
        }

        int AffineColor(int background, Affine start, int screenX)
        {
            const std::size_t registers = 0x20 + (background - 2) * 0x10;
            const std::uint16_t control = Video::BackgroundControl(background);
            const int size = 128 << (control >> 14);
            const bool isRepeated = control & 0x2000;
            int x = start.x + static_cast<std::int16_t>(Video::Register(registers)) * screenX >> 8;
            int y = start.y + static_cast<std::int16_t>(Video::Register(registers + 4)) * screenX >> 8;
            if (!isRepeated && (x < 0 || y < 0 || x >= size || y >= size))
                return transparent;
            x &= size - 1;
            y &= size - 1;
            const int tile = Video::state[(Video::MapBase(control) + y / 8 * (size / 8) + x / 8) & 0xFFFF];
            const int index = Video::state[((control >> 2 & 3) * 0x4000 + tile * 64 + (y & 7) * 8 + (x & 7)) & 0xFFFF];
            return index ? index : transparent;
        }

        struct Parallax
        {
            Offset start;
            std::optional<float> x;
            std::optional<float> y;
        };

        std::array<Parallax, 4> parallaxes;

        void MeasureParallax()
        {
            constexpr int reliableDistance = 64;
            static std::uint32_t room = 0;
            static Offset start;
            static Offset previous;
            const Offset main{ -Room::view.left, Room::view.scrollY };
            const bool isNewRoom = !Room::view.isActive || Room::view.room != room;
            const auto measure = [](std::optional<float>& ratio, int moved, int movedLayer, bool isMoving)
            {
                if (isMoving && std::abs(moved) >= reliableDistance)
                    ratio = std::clamp(static_cast<float>(movedLayer) / static_cast<float>(moved), 0.0f, 1.0f);
            };
            for (int background = 1; background < 4; ++background)
            {
                const Offset layer{ Video::ScrollX(background), Video::ScrollY(background) };
                Parallax& parallax = parallaxes[background];
                if (isNewRoom)
                    parallax = { layer, std::nullopt, std::nullopt };
                measure(parallax.x, main.x - start.x, layer.x - parallax.start.x, main.x != previous.x);
                measure(parallax.y, main.y - start.y, layer.y - parallax.start.y, main.y != previous.y);
            }
            if (isNewRoom)
                start = main;
            room = Room::view.isActive ? Room::view.room : 0;
            previous = main;
        }

        Offset LayerLook(int background)
        {
            const Room::Motion motion = Room::view.motions[background];
            if (!Look::IsActive() || motion == Room::Motion::Fixed)
                return {};
            if (motion == Room::Motion::WithRoom)
                return { Look::x, Look::y };
            const auto bySize = [](int size, int roomSize, int screen)
            { return roomSize > screen ? static_cast<float>(std::clamp(size - screen, 0, roomSize - screen)) / (roomSize - screen) : 0.0f; };
            const Room::Map* const map = Room::view.maps[background];
            const float x = map ? bySize(map->columns * 8, Room::view.right - Room::view.left, stockWidth) : 0.0f;
            const float y = map ? bySize(map->rows * 8, Room::view.height, stockHeight) : 0.0f;
            const Parallax& parallax = parallaxes[background];
            return { static_cast<int>(std::lround(Look::x * parallax.x.value_or(x))),
                     static_cast<int>(std::lround(Look::y * parallax.y.value_or(y))) };
        }

        int StatusColor(int screenX, int line)
        {
            if (screenX < 0 || screenX >= stockWidth || !IsStockLine(line))
                return transparent;
            const int x = screenX + Video::ScrollX(0);
            const int y = line + Video::ScrollY(0);
            return Video::TileColor(Video::BackgroundControl(0), Video::MapEntry(0, x >> 3, y >> 3), x, y);
        }

        int ParallaxWidth(const Room::Map& map, int scrollX)
        {
            const int drawn = map.drawnColumns * 8;
            const bool isEndOutOfSight = drawn >= scrollX + stockWidth;
            return isEndOutOfSight ? drawn : map.columns * 8;
        }

        int MirroredInside(int position, int size)
        {
            return position < 0 ? -1 - position : position >= size ? 2 * size - 1 - position : position;
        }

        int TextColor(int background, int screenX, int line)
        {
            if (background == 0)
                return StatusColor(screenX, line);
            const std::uint16_t control = Video::BackgroundControl(background);
            const int scrollX = Video::ScrollX(background);
            const int scrollY = Video::ScrollY(background);
            const Offset look = LayerLook(background);
            int x = screenX + scrollX + look.x;
            int y = line + scrollY + look.y;
            const Room::Map* const map = Room::view.maps[background];
            if (!IsStockLine(line) || look.y != 0)
                y = RowToDraw(y, usedRows[background]);
            if (!map)
                return Room::view.isBackdrop[background]
                           ? Video::TileColor(control, Video::MapEntry(background, x >> 3, y >> 3), x, y)
                           : transparent;
            if (y < 0)
                y += map->rows * 8;
            if (Room::view.motions[background] == Room::Motion::Parallax && !Room::view.isRepeated[background])
                x = MirroredInside(x, ParallaxWidth(*map, scrollX));
            const int column = Room::view.isRepeated[background] ? x >> 3 & (Room::tilesPerScreen - 1) : x >> 3;
            const int row = y >> 3;
            if (column < 0 || y < 0 || column >= map->columns || row >= map->rows)
                return transparent;
            return Video::TileColor(control, map->entries[static_cast<std::size_t>(row) * map->columns + column], x, y);
        }

        void DrawSprite(SpriteLine& sprites, int index, int line, std::uint16_t display)
        {
            constexpr std::array<std::array<Size, 4>, 3> sizes{ { { { { 8, 8 }, { 16, 16 }, { 32, 32 }, { 64, 64 } } },
                                                                  { { { 16, 8 }, { 32, 8 }, { 32, 16 }, { 64, 32 } } },
                                                                  { { { 8, 16 }, { 8, 32 }, { 16, 32 }, { 32, 64 } } } } };
            constexpr int parkedPosition = 0x1E0;
            constexpr int firstTopPosition = 216;
            const std::uint8_t* const table = Video::state + Video::spriteOffset;
            const auto first = Read<std::uint16_t>(table + index * 8);
            const auto second = Read<std::uint16_t>(table + index * 8 + 2);
            const auto third = Read<std::uint16_t>(table + index * 8 + 4);
            const bool isAffine = first & 0x100;
            const int shape = first >> 14;
            if ((!isAffine && first & 0x200) || shape == 3 || (first == 0 && second == parkedPosition && third == 0))
                return;
            const Size size = sizes[shape][second >> 14];
            const int scale = isAffine && first & 0x200 ? 2 : 1;
            const Size box{ size.width * scale, size.height * scale };
            const bool isStatus = Cartridge::game != Cartridge::Game::Circle && !(third >> 10 & 3);
            const Offset look = isStatus ? Offset{} : Offset{ Look::x, Look::y };
            const int storedTop = first & 0xFF;
            const int top = storedTop >= firstTopPosition || storedTop + box.height > 256 ? storedTop - 256 : storedTop;
            const int boxY = line + look.y - top;
            if (boxY < 0 || boxY >= box.height)
                return;
            const int position = second & 0x1FF;
            const int left = (position >= SpriteRange::firstLeftPosition ? position - 512 : position) - look.x;
            const bool isStockLine = IsStockLine(line) && !Look::IsActive();
            if (isStockLine && left >= 0 && left + box.width <= stockWidth)
                return;

            std::array<int, 4> matrix{ 256, 0, 0, 256 };
            if (isAffine)
                for (int i = 0; i < 4; ++i)
                    matrix[i] = Read<std::int16_t>(table + (second >> 9 & 31) * 32 + 6 + i * 8);
            const bool isFullPalette = first & 0x2000;
            const int tileStep = isFullPalette ? 2 : 1;
            const int rowStep = display & 0x40 ? size.width / 8 * tileStep : 32;
            const int mode = first >> 10 & 3;
            const int priority = third >> 10 & 3;
            const int width = stockWidth + margin * 2;
            for (int boxX = 0; boxX < box.width; ++boxX)
            {
                const int column = left + boxX + margin;
                if (column < 0 || column >= width || (isStockLine && column >= margin && column < margin + stockWidth))
                    continue;
                int x = boxX;
                int y = boxY;
                if (isAffine)
                {
                    const int offsetX = boxX - box.width / 2;
                    const int offsetY = boxY - box.height / 2;
                    x = (matrix[0] * offsetX + matrix[1] * offsetY >> 8) + size.width / 2;
                    y = (matrix[2] * offsetX + matrix[3] * offsetY >> 8) + size.height / 2;
                    if (x < 0 || x >= size.width || y < 0 || y >= size.height)
                        continue;
                }
                else
                {
                    if (second & 0x1000)
                        x = size.width - 1 - x;
                    if (second & 0x2000)
                        y = size.height - 1 - y;
                }
                const int tile = ((third & 0x3FF) + y / 8 * rowStep + x / 8 * tileStep) & 0x3FF;
                const std::uint8_t* const tiles = Video::state + 0x10000;
                int color;
                if (isFullPalette)
                {
                    color = tiles[(tile * 32 + (y & 7) * 8 + (x & 7)) & 0x7FFF];
                    if (!color)
                        continue;
                }
                else
                {
                    const int pair = tiles[(tile * 32 + (y & 7) * 4 + (x & 7) / 2) & 0x7FFF];
                    color = x & 1 ? pair >> 4 : pair & 15;
                    if (!color)
                        continue;
                    color += (third >> 12) * 16;
                }
                Sprite& target = sprites[column];
                if (mode == 2)
                {
                    target.isWindow = true;
                    continue;
                }
                if (priority < target.priority)
                {
                    target.color = color + spritePalette;
                    target.priority = priority;
                    target.isSemiTransparent = mode == 1;
                }
            }
        }

        bool IsInWindow(int window, int x, int line)
        {
            line = std::clamp(line, 0, stockHeight - 1);
            const std::uint16_t horizontal = Video::Register(0x40 + window * 2);
            const std::uint16_t vertical = Video::Register(0x44 + window * 2);
            const int left = horizontal >> 8;
            const int right = horizontal & 0xFF;
            const int top = vertical >> 8;
            const int bottom = vertical & 0xFF;
            const bool isInRows = top <= bottom ? line >= top && line < bottom : line >= top || line < bottom;
            const bool isAfterLeft = left == 0 || x >= left;
            const bool isBeforeRight = right >= stockWidth || x < right;
            return isInRows && (left <= right ? isAfterLeft && isBeforeRight : isAfterLeft || isBeforeRight);
        }

        int WindowMask(std::uint16_t display, int x, int line, bool isSpriteWindow)
        {
            constexpr int everything = 0x3F;
            if (!(display & 0xE000))
                return everything;
            for (int window = 0; window < 2; ++window)
                if (display & 0x2000 << window && IsInWindow(window, x, line))
                    return Video::Register(0x48) >> (window * 8) & everything;
            if (display & 0x8000 && isSpriteWindow)
                return Video::Register(0x4A) >> 8 & everything;
            return Video::Register(0x4A) & everything;
        }

        struct Pixel
        {
            int color = 0;
            int layer = backdropLayer;
        };

        template <typename Operation>
        std::uint16_t PerChannel(std::uint16_t first, std::uint16_t second, Operation operation)
        {
            int result = 0;
            for (int shift = 0; shift < 15; shift += 5)
                result |= std::clamp(operation(first >> shift & 31, second >> shift & 31), 0, 31) << shift;
            return static_cast<std::uint16_t>(result);
        }

        std::uint16_t Blend(Pixel top, Pixel below, bool hasEffects, bool isSemiTransparent)
        {
            const std::uint8_t* const palette = Video::state + Video::paletteOffset;
            const auto topColor = Read<std::uint16_t>(palette + top.color * 2);
            const std::uint16_t control = Video::Register(0x50);
            const std::uint16_t weights = Video::Register(0x52);
            const int effect = control >> 6 & 3;
            const bool isFirstTarget = control >> top.layer & 1;
            const bool isSecondTarget = control >> (8 + below.layer) & 1;
            const bool isForced = top.layer == spriteLayer && isSemiTransparent;
            if (isSecondTarget && (isForced || (hasEffects && isFirstTarget && effect == 1)))
            {
                const int topWeight = std::min(weights & 31, 16);
                const int belowWeight = std::min(weights >> 8 & 31, 16);
                return PerChannel(topColor, Read<std::uint16_t>(palette + below.color * 2),
                                  [=](int a, int b) { return (a * topWeight + b * belowWeight) >> 4; });
            }
            const int strength = std::min(Video::Register(0x54) & 31, 16);
            if (hasEffects && isFirstTarget && effect == 2)
                return PerChannel(topColor, 0, [=](int a, int) { return a + ((31 - a) * strength >> 4); });
            if (hasEffects && isFirstTarget && effect == 3)
                return PerChannel(topColor, 0, [=](int a, int) { return a - (a * strength >> 4); });
            return topColor;
        }

        std::uint16_t Fade(std::uint16_t color)
        {
            const std::uint16_t control = Video::Register(0x50);
            const int strength = std::min(Video::Register(0x54) & 31, 16);
            const int effect = control >> 6 & 3;
            const bool isMainLayerFaded = control >> 1 & 1;
            if (!isMainLayerFaded || effect < 2)
                return color;
            return PerChannel(color, 0, [=](int a, int)
                              { return effect == 2 ? a + ((31 - a) * strength >> 4) : a - (a * strength >> 4); });
        }

        void DrawLine(int line)
        {
            constexpr std::uint16_t white = 0x7FFF;
            auto& output = picture[line + marginY];
            const bool isStockLine = IsStockLine(line) && !Look::IsActive();
            const int width = stockWidth + margin * 2;
            const std::uint16_t display = Video::Register(0);
            if (Video::state[Video::forcedBlankOffset] & Video::forcedBlankBit)
            {
                std::fill_n(output.begin(), width, Room::view.isActive ? white : std::uint16_t{});
                return;
            }
            const int mode = display & 7;
            if (!Room::view.isActive || mode > 2)
            {
                std::fill_n(output.begin(), width, std::uint16_t{});
                return;
            }

            static SpriteLine sprites;
            std::fill_n(sprites.begin(), width, Sprite{});
            if (display & 0x1000)
                for (int i = 0; i < 128; ++i)
                    DrawSprite(sprites, i, line, display);

            std::array<int, 4> order{ 3, 2, 1, 0 };
            std::ranges::stable_sort(order, [](int a, int b)
                                     { return (Video::BackgroundControl(a) & 3) > (Video::BackgroundControl(b) & 3); });
            std::array<Affine, 4> starts{};
            std::array<bool, 4> isAffine{};
            for (int background = 2; background < 4; ++background)
            {
                isAffine[background] = mode == 2 || (mode == 1 && background == 2);
                if (!isAffine[background])
                    continue;
                starts[background] = AffineStart(background);
                const int distance = line - std::clamp(line, 0, stockHeight - 1);
                const std::size_t registers = 0x20 + (background - 2) * 0x10;
                starts[background].x += distance * static_cast<std::int16_t>(Video::Register(registers + 2));
                starts[background].y += distance * static_cast<std::int16_t>(Video::Register(registers + 6));
            }

            for (int column = 0; column < width; ++column)
            {
                if (isStockLine && column == margin)
                    column += stockWidth;
                if (column >= width)
                    break;
                const int x = column - margin;
                const int roomX = x + Look::x - Room::view.left;
                const int roomY = line + Look::y + Room::view.scrollY;
                const bool isOutside = roomX < 0 || roomX >= Room::view.right - Room::view.left;
                const bool isAboveOrBelow = !isStockLine && Cartridge::game == Cartridge::Game::Circle &&
                                            (roomY < 0 || roomY >= Room::view.height);
                const bool isInRoom = !isOutside && !(isAboveOrBelow && Neighbours::Color(roomX, roomY, x, line));
                const bool isStatus = !isInRoom && display >> 8 & 1 && StatusColor(x, line) != transparent;
                if (!isInRoom && !isStatus)
                {
                    const std::uint16_t color = Neighbours::Color(roomX, roomY, x, line);
                    output[column] = color ? Fade(color) : color;
                    continue;
                }
                const Sprite& sprite = sprites[column];
                const int mask = WindowMask(display, x, line, sprite.isWindow);
                Pixel top;
                Pixel below;
                const auto push = [&](int color, int layer)
                {
                    if (color == transparent)
                        return;
                    below = top;
                    top = { color, layer };
                };
                int nextSpritePriority = sprite.color != transparent && mask >> spriteLayer & 1 ? sprite.priority : lowestPriority;
                for (const int background : order)
                {
                    const int priority = Video::BackgroundControl(background) & 3;
                    if (nextSpritePriority < lowestPriority && nextSpritePriority > priority)
                    {
                        push(sprite.color, spriteLayer);
                        nextSpritePriority = lowestPriority;
                    }
                    const bool isMissing = mode == 2 ? background < 2 : mode == 1 && background == 3;
                    if (isMissing || !(display >> (8 + background) & 1) || !(mask >> background & 1))
                        continue;
                    if (!isAffine[background])
                        push(TextColor(background, x, line), background);
                    else if (Room::view.isBackdrop[background] || Room::view.maps[background])
                        push(AffineColor(background, starts[background], x), background);
                }
                if (nextSpritePriority < lowestPriority)
                    push(sprite.color, spriteLayer);
                output[column] = Blend(top, below, mask >> 5 & 1, sprite.isSemiTransparent);
            }
        }
    }
}

namespace Emulator
{
    namespace
    {
        struct Target
        {
            std::array<std::uint32_t, 6> reserved;
            int pixelStep;
            int rowStep;
            std::array<std::uint32_t, 6> reservedAfter;
            std::uint8_t* pixels;
        };
        static_assert(offsetof(Target, pixelStep) == 0x18 && offsetof(Target, pixels) == 0x38);

        SafetyHookMid createFrameHook;
        SafetyHookMid machineHook;
        SafetyHookInline drawLineHook;
        SafetyHookInline copyFrameHook;
        std::mutex drawMutex;

        Size PictureSize()
        {
            if (!Settings::Get().isWide)
                return { stockWidth, stockHeight };
            const RECT target = GameWindow::TargetRect();
            const float aspect = static_cast<float>(target.right - target.left) / static_cast<float>(target.bottom - target.top);
            const int width = static_cast<int>(std::lround(stockHeight * aspect / 2.0f)) * 2;
            const int height = static_cast<int>(std::lround(stockWidth / aspect / 2.0f)) * 2;
            return { std::clamp(width, stockWidth, widestPicture), std::clamp(height, stockHeight, tallestPicture) };
        }

        void OnCreateFrame(SafetyHookContext& context)
        {
            if (context.esi != stockWidth || context.ebx != stockHeight)
                return;
            const Size size = PictureSize();
            SideColumns::margin = (size.width - stockWidth) / 2;
            SideColumns::marginY = (size.height - stockHeight) / 2;
            context.esi = static_cast<std::uintptr_t>(size.width);
            context.ecx = context.esi;
            context.ebx = static_cast<std::uintptr_t>(size.height);
            SPDLOG_INFO("Game picture {}x{}.", size.width, size.height);
        }

        void OnMachineEvent(SafetyHookContext& context)
        {
            Cartridge::machine = reinterpret_cast<std::uint8_t*>(context.ecx);
        }

        void StartFrame()
        {
            if (Cartridge::Attach())
            {
                Room::Forget();
                Neighbours::Forget();
                SpriteRange::Forget();
            }
            if (!Cartridge::rom)
                return;
            SpriteRange::Update(SideColumns::margin);
            Room::Update();
            const Room::View& view = Room::view;
            const SideColumns::Rows rows = SideColumns::CameraRows(view.height);
            SideColumns::MeasureDrawnSize();
            const Size drawn = SideColumns::drawn;
            const int right = std::min(view.right, view.left + drawn.width);
            const int bottom = std::min(rows.bottom, drawn.height);
            Look::Update(view.isActive, { stockWidth, stockHeight }, { view.left, right - stockWidth },
                         { rows.top - view.scrollY, bottom - stockHeight - view.scrollY });
            if (Settings::Get().showNeighbours)
                Neighbours::Update(SideColumns::margin, SideColumns::marginY);
            else
                Neighbours::Clear();
        }

        void __fastcall OnDrawLine(std::uint8_t* video, int line)
        {
            const bool isExtended = Settings::Get().isWide;
            if (isExtended && SideColumns::IsStockLine(line) && Cartridge::machine)
            {
                Video::state = video;
                if (line == 0)
                {
                    StartFrame();
                    SideColumns::MeasureParallax();
                    SideColumns::PrepareRows();
                    for (int above = -SideColumns::marginY; above < 0; ++above)
                        SideColumns::DrawLine(above);
                }
                if (SideColumns::margin > 0 || Look::IsActive())
                    SideColumns::DrawLine(line);
                if (line == stockHeight - 1)
                    for (int below = 0; below < SideColumns::marginY; ++below)
                        SideColumns::DrawLine(stockHeight + below);
            }
            drawLineHook.unsafe_fastcall<void>(video, line);
        }

        void __fastcall OnCopyFrame(std::uint8_t* video, Target* target)
        {
            const int margin = SideColumns::margin;
            const int marginY = SideColumns::marginY;
            std::uint8_t* const pixels = target->pixels;
            target->pixels = pixels + margin * target->pixelStep + marginY * target->rowStep;
            copyFrameHook.unsafe_fastcall<void>(video, target);
            target->pixels = pixels;
            const int width = stockWidth + margin * 2;
            const int height = stockHeight + marginY * 2;
            for (int row = 0; row < height; ++row)
            {
                const bool isStockLine = SideColumns::IsStockLine(row - marginY) && !Look::IsActive();
                for (int column = 0; column < width; ++column)
                {
                    if (isStockLine && column == margin)
                        column += stockWidth;
                    if (column < width)
                        std::memcpy(pixels + row * target->rowStep + column * target->pixelStep, &SideColumns::picture[row][column],
                                    sizeof(std::uint16_t));
                }
            }
        }

        bool Install()
        {
            constexpr int frameSizeReady = 12;
            std::uint8_t* const createFrame = GameCode::FindPattern("81 E3 A0 00 00 00 81 C3 A0 00 00 00 8B D3 E8");
            return InstallMidHook(createFrameHook, createFrame ? createFrame + frameSizeReady : nullptr, OnCreateFrame,
                                  "frame creation") &&
                   InstallMidHook(machineHook,
                                  GameCode::FindPattern("55 8B EC 83 E4 F8 81 EC 80 00 00 00 53 55 56 57 8B F9 8B 07 8B 5F 10 0F B7 "
                                                        "88 04 08 02 00"),
                                  OnMachineEvent, "machine events") &&
                   InstallHook(drawLineHook,
                               GameCode::FindPattern("56 8B F1 57 8B FA 83 BE 58 20 02 00 00 0F B7 86 E8 1F 02 00"), OnDrawLine,
                               "line drawing") &&
                   InstallHook(copyFrameHook, GameCode::FindPattern("83 EC 2C 8B 42 38 53 55 8B 6A 18 56"), OnCopyFrame,
                               "frame copy");
        }
    }
}

namespace DraculaX
{
    namespace
    {
        constexpr int stockWidth = 256;
        constexpr int stockHeight = 224;
        constexpr int bufferRows = 240;
        constexpr int widestPicture = 1056;
        constexpr int layerCount = 3;
        constexpr int transparent = -1;
        constexpr int spriteLayer = 4;
        constexpr int backdropLayer = 5;
        constexpr int tilesPerBlock = 4;
        constexpr int blocksPerRow = 128;
        constexpr int blockRows = 32;

        struct Scroll
        {
            int x = 0;
            int y = 0;
        };

        struct TileRow
        {
            int column = 0;
            int priority = 0;
            std::array<int, 8> colors{};
        };

        struct Layer
        {
            int map = 0;
            int tiles = 0;
            int columns = 32;
            int rows = 32;
            int bitsPerPixel = 4;
            bool hasLayout = false;
            bool isRepeated = false;
            Scroll camera;
            Scroll scroll;
            Scroll look;
            bool hasTile = false;
            TileRow tile;
        };

        struct Bounds
        {
            int left = 0;
            int right = 0;
        };

        struct Dot
        {
            int color = transparent;
            int priority = 0;
        };

        struct Shown
        {
            int color = 0;
            int layer = backdropLayer;
        };

        using SpriteLine = std::array<Dot, widestPicture>;

        const std::uint8_t* machine = nullptr;
        const std::uint8_t* video = nullptr;
        const std::uint8_t* brightnessTables = nullptr;
        int margin = 0;
        bool isActive = false;
        float parallaxX = 1.0f;
        float parallaxY = 1.0f;
        Bounds room;
        constexpr int unseen = -1;
        std::array<std::array<int, blocksPerRow * blockRows * tilesPerBlock * tilesPerBlock>, 2> seenEntries;
        std::array<Layer, layerCount> layers;
        std::array<std::array<std::uint16_t, widestPicture>, bufferRows> picture;

        int WorkMemory(std::size_t address)
        {
            constexpr std::size_t offset = 0x1A0;
            return Read<std::uint16_t>(machine + offset + address);
        }

        const std::uint8_t* WorkMemoryBlock(std::size_t address)
        {
            constexpr std::size_t offset = 0x1A0;
            return machine + offset + address;
        }

        int Register(int address)
        {
            constexpr std::size_t offset = 0x401A0;
            return machine[offset + address - 0x2100];
        }

        int VideoValue(std::size_t offset, int background)
        {
            return Read<int>(video + offset + background * sizeof(int));
        }

        std::uint16_t VideoWord(int address)
        {
            return Read<std::uint16_t>(video + (address & 0xFFFE));
        }

        std::uint16_t MapEntry(const Layer& layer, int column, int row)
        {
            column &= layer.columns - 1;
            row &= layer.rows - 1;
            const int screen = (column >> 5) + (row >> 5) * (layer.columns == 64 ? 2 : 1);
            return VideoWord(layer.map + screen * 0x800 + ((row & 31) * 32 + (column & 31)) * 2);
        }

        std::uint16_t LayoutEntry(int background, int column, int row)
        {
            constexpr std::size_t blockSets = 0x10000;
            constexpr std::size_t blockSetSize = 0x2000;
            constexpr std::size_t layouts = 0x14000;
            constexpr std::size_t layoutSize = 0x1000;
            const int cell = row / tilesPerBlock * blocksPerRow + column / tilesPerBlock;
            const int block = *WorkMemoryBlock(layouts + background * layoutSize + cell);
            const int entry = block * tilesPerBlock * tilesPerBlock + row % tilesPerBlock * tilesPerBlock + column % tilesPerBlock;
            return static_cast<std::uint16_t>(WorkMemory(blockSets + background * blockSetSize + entry * 2));
        }

        int& SeenEntry(int background, int column, int row)
        {
            return seenEntries[background][static_cast<std::size_t>(row) * blocksPerRow * tilesPerBlock + column];
        }

        TileRow DecodeTile(const Layer& layer, std::uint16_t entry, int y)
        {
            const int row = entry & 0x8000 ? 7 - (y & 7) : y & 7;
            const int address = layer.tiles + (entry & 0x3FF) * layer.bitsPerPixel * 8 + row * 2;
            const int low = VideoWord(address);
            const int high = layer.bitsPerPixel == 4 ? VideoWord(address + 16) : 0;
            const int palette = (entry >> 10 & 7) << layer.bitsPerPixel;
            TileRow tile;
            tile.priority = entry >> 13 & 1;
            for (int x = 0; x < 8; ++x)
            {
                const int bit = entry & 0x4000 ? x : 7 - x;
                const int index = (low >> bit & 1) | (low >> (bit + 8) & 1) << 1 | (high >> bit & 1) << 2 | (high >> (bit + 8) & 1) << 3;
                tile.colors[x] = index ? palette + index : transparent;
            }
            return tile;
        }

        int NearestScroll(int registerValue, int camera)
        {
            constexpr int scrollRange = 0x400;
            const int difference = (registerValue - camera) & (scrollRange - 1);
            return camera + (difference >= scrollRange / 2 ? difference - scrollRange : difference);
        }

        template <typename Visit>
        void ForVisibleTiles(const Layer& layer, Visit visit)
        {
            const int firstColumn = (layer.camera.x + 7) / 8;
            const int firstRow = (layer.camera.y + 7) / 8;
            const int endColumn = std::min((layer.camera.x + stockWidth) / 8, blocksPerRow * tilesPerBlock);
            const int endRow = std::min((layer.camera.y + stockHeight) / 8, blockRows * tilesPerBlock);
            for (int row = firstRow; row < endRow; ++row)
                for (int column = firstColumn; column < endColumn; ++column)
                    visit(column, row);
        }

        bool IsLayoutShown(const Layer& layer, int background)
        {
            constexpr int requiredPercent = 75;
            int compared = 0;
            int equal = 0;
            ForVisibleTiles(layer,
                            [&](int column, int row)
                            {
                                ++compared;
                                equal += MapEntry(layer, column, row) == LayoutEntry(background, column, row);
                            });
            return compared > 0 && equal * 100 >= compared * requiredPercent;
        }

        void RememberVisibleTiles(const Layer& layer, int background)
        {
            ForVisibleTiles(layer, [&](int column, int row) { SeenEntry(background, column, row) = MapEntry(layer, column, row); });
        }

        bool IsSecondHalfBlank(const Layer& layer)
        {
            const std::uint16_t first = MapEntry(layer, 32, 0);
            for (int row = 0; row < 32; ++row)
                for (int column = 32; column < 64; ++column)
                    if (MapEntry(layer, column, row) != first)
                        return false;
            return true;
        }

        void ReadLayer(int background)
        {
            constexpr std::size_t mapOffset = 0x239A0;
            constexpr std::size_t sizeOffset = 0x239B0;
            constexpr std::size_t tilesOffset = 0x239C0;
            Layer& layer = layers[background];
            const int size = VideoValue(sizeOffset, background);
            layer.map = VideoValue(mapOffset, background);
            layer.tiles = VideoValue(tilesOffset, background);
            layer.columns = size & 1 ? 64 : 32;
            layer.rows = size & 2 ? 64 : 32;
            layer.bitsPerPixel = background == 2 ? 2 : 4;
        }

        void MeasureParallax(bool isNewRoom)
        {
            constexpr int reliableDistance = 64;
            static std::array<Scroll, 2> start;
            const Scroll main = layers[0].camera;
            const Scroll behind = layers[1].camera;
            if (isNewRoom)
            {
                start = { main, behind };
                parallaxX = 1.0f;
                parallaxY = main.y == behind.y ? 1.0f : 0.0f;
            }
            const auto measure = [](float& parallax, int moved, int movedBehind)
            {
                if (std::abs(moved) >= reliableDistance)
                    parallax = std::clamp(static_cast<float>(movedBehind) / static_cast<float>(moved), 0.0f, 1.0f);
            };
            measure(parallaxX, main.x - start[0].x, behind.x - start[1].x);
            measure(parallaxY, main.y - start[0].y, behind.y - start[1].y);
        }

        Scroll LayerLook(int background)
        {
            if (background == 0)
                return { Look::x, Look::y };
            if (!layers[background].hasLayout)
                return {};
            return { static_cast<int>(std::lround(Look::x * parallaxX)), static_cast<int>(std::lround(Look::y * parallaxY)) };
        }

        void StartFrame()
        {
            constexpr std::size_t cameras = 0x1DB4;
            constexpr std::size_t roomRight = 0x1D50;
            constexpr std::size_t roomLeft = 0x1D52;
            const bool wasActive = isActive;
            const Bounds previous = room;
            isActive = false;
            for (int background = 0; background < layerCount; ++background)
                ReadLayer(background);
            for (int background = 0; background < 2; ++background)
            {
                Layer& layer = layers[background];
                layer.camera = { WorkMemory(cameras + background * 4), WorkMemory(cameras + 2 + background * 4) };
                layer.hasLayout = IsLayoutShown(layer, background);
            }
            for (Layer& layer : layers)
                layer.isRepeated = !layer.hasLayout && (layer.columns == 32 || IsSecondHalfBlank(layer));
            room = { WorkMemory(roomLeft), WorkMemory(roomRight) + stockWidth };
            const int camera = layers[0].camera.x;
            isActive = (Register(0x2105) & 7) == 1 && layers[0].hasLayout && camera >= room.left && camera + stockWidth <= room.right;
            const bool isNewRoom = !isActive || !wasActive || room.left != previous.left || room.right != previous.right;
            MeasureParallax(isNewRoom);
            if (isNewRoom)
                for (auto& entries : seenEntries)
                    entries.fill(unseen);
            for (int background = 0; isActive && background < 2; ++background)
                if (layers[background].hasLayout)
                    RememberVisibleTiles(layers[background], background);
            constexpr std::size_t roomBottom = 0x1D54;
            constexpr std::size_t roomTop = 0x1D56;
            const int cameraY = layers[0].camera.y;
            Look::Update(isActive, { stockWidth, stockHeight }, { room.left - camera, room.right - stockWidth - camera },
                         { WorkMemory(roomTop) - cameraY, WorkMemory(roomBottom) - cameraY });
            if (isActive != wasActive || (isActive && (room.left != previous.left || room.right != previous.right)))
                SPDLOG_INFO("Dracula X view {} ({} to {}), background layout {}.", isActive ? "on" : "off", room.left, room.right,
                            layers[1].hasLayout);
        }

        void StartLine()
        {
            constexpr std::size_t scrollXOffset = 0x23980;
            constexpr std::size_t scrollYOffset = 0x23990;
            for (int background = 0; background < layerCount; ++background)
            {
                ReadLayer(background);
                Layer& layer = layers[background];
                layer.hasTile = false;
                layer.look = LayerLook(background);
                layer.scroll = { VideoValue(scrollXOffset, background), VideoValue(scrollYOffset, background) + 1 };
                if (layer.hasLayout)
                    layer.scroll = { NearestScroll(layer.scroll.x, layer.camera.x), NearestScroll(layer.scroll.y, layer.camera.y) };
            }
        }

        TileRow FindTile(const Layer& layer, int background, int column, int y)
        {
            constexpr int statusRows = 6;
            TileRow blank;
            blank.colors.fill(transparent);
            const int row = y >> 3;
            if (layer.hasLayout)
            {
                if (y < 0 || column < 0 || column >= blocksPerRow * tilesPerBlock || row >= blockRows * tilesPerBlock)
                    return blank;
                const int seen = SeenEntry(background, column, row);
                return DecodeTile(layer, seen == unseen ? LayoutEntry(background, column, row) : static_cast<std::uint16_t>(seen), y);
            }
            const bool isOutside = column * 8 < layer.scroll.x || column * 8 >= layer.scroll.x + stockWidth;
            if (background == 2 && (row & 31) < statusRows && isOutside)
                return blank;
            return DecodeTile(layer, MapEntry(layer, layer.isRepeated ? column & 31 : column, row), y);
        }

        Dot BackgroundColor(int background, int screenX, int line)
        {
            Layer& layer = layers[background];
            int x = screenX + layer.scroll.x + layer.look.x;
            if (layer.hasLayout && x < room.left && layer.camera.x >= room.left)
                x = 2 * room.left - 1 - x;
            const int column = x >> 3;
            if (!layer.hasTile || layer.tile.column != column)
            {
                layer.tile = FindTile(layer, background, column, line + layer.scroll.y + layer.look.y);
                layer.tile.column = column;
                layer.hasTile = true;
            }
            return { layer.tile.colors[x & 7], layer.tile.priority };
        }

        void DrawSprite(SpriteLine& sprites, int index, int line)
        {
            constexpr std::size_t spriteOffset = 0x20000;
            constexpr std::size_t highTable = 0x200;
            constexpr std::size_t sizeOffset = 0x239F4;
            constexpr std::size_t heightOffset = 0x239FC;
            constexpr std::size_t tilesOffset = 0x23A04;
            constexpr std::size_t secondTilesOffset = 0x23A08;
            constexpr int firstLeftPosition = 384;
            constexpr int firstTopPosition = 224;
            constexpr int parkedPosition = 384;
            constexpr int parkedTop = 128;
            const std::uint8_t* const sprite = video + spriteOffset + index * 4;
            const int extra = video[spriteOffset + highTable + index / 4] >> index % 4 * 2;
            const int width = VideoValue(sizeOffset, extra >> 1 & 1) * 8;
            const int height = VideoValue(heightOffset, extra >> 1 & 1) * 8;
            const int top = sprite[1] >= firstTopPosition ? sprite[1] - 256 : sprite[1];
            int row = line + Look::y - top;
            if (row < 0 || row >= height)
                return;
            const int position = sprite[0] | (extra & 1) << 8;
            if (position == parkedPosition && sprite[1] == parkedTop)
                return;
            const int left = (position >= firstLeftPosition ? position - 512 : position) - Look::x;
            if (!Look::IsActive() && left >= 0 && left + width <= stockWidth)
                return;
            const int attributes = sprite[3];
            if (attributes & 0x80)
                row = height - 1 - row;
            const int base = VideoValue(tilesOffset, 0) + (attributes & 1 ? 0x2000 + VideoValue(secondTilesOffset, 0) : 0);
            for (int i = 0; i < width; ++i)
            {
                const int column = left + i + margin;
                if (column < 0 || column >= stockWidth + margin * 2 || sprites[column].color != transparent)
                    continue;
                const int x = attributes & 0x40 ? width - 1 - i : i;
                const int tile = ((sprite[2] & 0xF0) + (row / 8 << 4) & 0xF0) | (sprite[2] + x / 8 & 0x0F);
                const int address = base + tile * 32 + (row & 7) * 2;
                const int low = VideoWord(address);
                const int high = VideoWord(address + 16);
                const int bit = 7 - (x & 7);
                const int color = (low >> bit & 1) | (low >> (bit + 8) & 1) << 1 | (high >> bit & 1) << 2 | (high >> (bit + 8) & 1) << 3;
                if (color)
                    sprites[column] = { 128 + (attributes >> 1 & 7) * 16 + color, attributes >> 4 & 3 };
            }
        }

        bool IsInWindows(int selection, int logic, int x)
        {
            const bool usesFirst = selection & 2;
            const bool usesSecond = selection & 8;
            const auto isInside = [x](int window) { return x >= Register(0x2126 + window * 2) && x <= Register(0x2127 + window * 2); };
            const bool first = isInside(0) != static_cast<bool>(selection & 1);
            const bool second = isInside(1) != static_cast<bool>(selection & 4);
            if (!usesFirst || !usesSecond)
                return usesFirst ? first : usesSecond && second;
            switch (logic & 3)
            {
            case 0:
                return first || second;
            case 1:
                return first && second;
            case 2:
                return first != second;
            default:
                return first == second;
            }
        }

        struct WindowMask
        {
            int hidden = 0;
            bool isColor = false;
        };

        WindowMask FindWindowMask(int x)
        {
            WindowMask mask;
            const int backgrounds = Register(0x2123) | Register(0x2124) << 8;
            const int others = Register(0x2125);
            for (int background = 0; background < layerCount; ++background)
                if (IsInWindows(backgrounds >> background * 4, Register(0x212A) >> background * 2, x))
                    mask.hidden |= 1 << background;
            if (IsInWindows(others, Register(0x212B), x))
                mask.hidden |= 1 << spriteLayer;
            mask.isColor = IsInWindows(others >> 4, Register(0x212B) >> 2, x);
            return mask;
        }

        Shown FrontColor(const std::array<Dot, layerCount>& backgrounds, Dot sprite, int enabled)
        {
            struct Entry
            {
                int layer;
                int priority;
            };
            constexpr std::array<Entry, 10> order{ { { spriteLayer, 3 },
                                                     { 0, 1 },
                                                     { 1, 1 },
                                                     { spriteLayer, 2 },
                                                     { 0, 0 },
                                                     { 1, 0 },
                                                     { spriteLayer, 1 },
                                                     { 2, 1 },
                                                     { spriteLayer, 0 },
                                                     { 2, 0 } } };
            const auto isShown = [&](int layer, int priority)
            {
                const Dot dot = layer == spriteLayer ? sprite : backgrounds[layer];
                return enabled >> layer & 1 && dot.color != transparent && dot.priority == priority;
            };
            if (Register(0x2105) & 8 && isShown(2, 1))
                return { backgrounds[2].color, 2 };
            for (const auto& [layer, priority] : order)
                if (isShown(layer, priority))
                    return { layer == spriteLayer ? sprite.color : backgrounds[layer].color, layer };
            return {};
        }

        std::uint16_t PaletteColor(int index)
        {
            constexpr std::size_t paletteOffset = 0x20220;
            return Read<std::uint16_t>(video + paletteOffset + index * 2);
        }

        bool AppliesTo(int region, bool isInWindow)
        {
            return region == 3 || (region == 1 && !isInWindow) || (region == 2 && isInWindow);
        }

        std::uint16_t Mix(Shown front, Shown behind, bool isInColorWindow)
        {
            constexpr int fixedColor = 256;
            constexpr int firstMixedSpriteColor = 192;
            const int selection = Register(0x2130);
            const int math = Register(0x2131);
            const bool isBlack = AppliesTo(selection >> 6 & 3, isInColorWindow);
            const int color = isBlack ? 0 : PaletteColor(front.color);
            const bool isMixed = math >> front.layer & 1 && (front.layer != spriteLayer || front.color >= firstMixedSpriteColor) &&
                                 !AppliesTo(selection >> 4 & 3, isInColorWindow);
            if (!isMixed)
                return static_cast<std::uint16_t>(color);
            const bool usesSubscreen = selection & 2;
            const bool isSubscreenEmpty = behind.layer == backdropLayer;
            const int other = PaletteColor(usesSubscreen && !isSubscreenEmpty ? behind.color : fixedColor);
            const bool isHalved = math & 0x40 && !isBlack && !(usesSubscreen && isSubscreenEmpty);
            int result = 0;
            for (int shift = 0; shift < 15; shift += 5)
            {
                const int a = color >> shift & 31;
                const int b = other >> shift & 31;
                const int sum = math & 0x80 ? std::max(a - b, 0) : a + b;
                result |= std::min(isHalved ? sum / 2 : sum, 31) << shift;
            }
            return static_cast<std::uint16_t>(result);
        }

        std::uint16_t Dim(std::uint16_t color)
        {
            constexpr std::size_t brightnessOffset = 0x23930;
            constexpr std::size_t tableSize = 0x20000;
            return Read<std::uint16_t>(brightnessTables + VideoValue(brightnessOffset, 0) * tableSize + color * 2);
        }

        std::uint16_t ColorAt(const SpriteLine& sprites, const WindowMask& mask, int x, int line)
        {
            const bool isSubscreenMixed = Register(0x2131) & 0x3F && Register(0x2130) & 2;
            std::array<Dot, layerCount> backgrounds;
            for (int background = 0; background < layerCount; ++background)
                backgrounds[background] = BackgroundColor(background, x, line);
            const Dot sprite = sprites[x + margin];
            const Shown front = FrontColor(backgrounds, sprite, Register(0x212C) & ~(mask.hidden & Register(0x212E)));
            const Shown behind = isSubscreenMixed ? FrontColor(backgrounds, sprite, Register(0x212D) & ~(mask.hidden & Register(0x212F))) : Shown{};
            return Dim(Mix(front, behind, mask.isColor));
        }

        int InsideRoom(int x)
        {
            constexpr int widestMirror = 32;
            const int left = room.left - layers[0].camera.x - Look::x;
            const int right = room.right - layers[0].camera.x - Look::x;
            if (x >= left && x < right)
                return x;
            if (margin > widestMirror)
                return -margin - 1;
            return x < left ? 2 * left - 1 - x : 2 * right - 1 - x;
        }

        void DrawLine(int line)
        {
            constexpr std::size_t blankOffset = 0x2392C;
            auto& output = picture[line];
            const int width = stockWidth + margin * 2;
            std::fill_n(output.begin(), width, std::uint16_t{});
            if (!isActive || VideoValue(blankOffset, 0))
                return;
            StartLine();
            static SpriteLine sprites;
            std::fill_n(sprites.begin(), width, Dot{});
            for (int i = 0; i < 128; ++i)
                DrawSprite(sprites, i, line);
            const WindowMask leftMask = FindWindowMask(0);
            const WindowMask rightMask = FindWindowMask(stockWidth - 1);
            for (int column = 0; column < width; ++column)
            {
                if (column == margin && !Look::IsActive())
                    column += stockWidth;
                if (column >= width)
                    break;
                const int x = InsideRoom(column - margin);
                if (x >= -margin)
                    output[column] = ColorAt(sprites, x < stockWidth / 2 ? leftMask : rightMask, x, line);
            }
        }

        struct Target
        {
            Size size;
            std::array<int, 2> shownPosition;
            Size shownSize;
            int pixelStep;
            int rowStep;
            std::array<std::uint32_t, 5> reserved;
            std::uint8_t* pixels;
        };
        static_assert(offsetof(Target, shownSize) == 0x10 && offsetof(Target, pixels) == 0x34);

        SafetyHookMid createFrameHook;
        SafetyHookMid showFrameHook;
        SafetyHookMid machineHook;
        SafetyHookInline drawLineHook;
        SafetyHookInline copyFrameHook;
        const int* isCopySkipped = nullptr;

        int PictureWidth()
        {
            constexpr float pixelAspect = 8.0f / 7.0f;
            if (!Settings::Get().isWide)
                return stockWidth;
            const RECT target = GameWindow::TargetRect();
            const float aspect = static_cast<float>(target.right - target.left) / static_cast<float>(target.bottom - target.top);
            return std::clamp(static_cast<int>(std::lround(stockHeight * aspect / pixelAspect / 2.0f)) * 2, stockWidth, widestPicture);
        }

        void OnCreateFrame(SafetyHookContext& context)
        {
            const int width = PictureWidth();
            margin = (width - stockWidth) / 2;
            context.ecx = static_cast<std::uintptr_t>(width) * 2;
            SPDLOG_INFO("Dracula X picture {}x{}.", width, stockHeight);
        }

        void OnShowFrame(SafetyHookContext& context)
        {
            reinterpret_cast<Target*>(context.ecx)->shownSize.width = (stockWidth + margin * 2) * 2;
        }

        void OnMachine(SafetyHookContext& context)
        {
            machine = reinterpret_cast<const std::uint8_t*>(context.esi);
        }

        void __fastcall OnDrawLine(std::uint8_t* state)
        {
            constexpr std::size_t lineOffset = 0x20624;
            const int line = Read<int>(state + lineOffset);
            if (Settings::Get().isWide && machine && line >= 0 && line < stockHeight)
            {
                video = state;
                if (line == 0)
                    StartFrame();
                if (margin > 0 || Look::IsActive())
                    DrawLine(line);
            }
            drawLineHook.unsafe_fastcall<void>(state);
        }

        void __fastcall OnCopyFrame(std::uint8_t* state, Target* target)
        {
            constexpr std::size_t frameIndexOffset = 0x5FAA8;
            constexpr std::size_t framesOffset = 0x23AA8;
            if (margin == 0 && !Look::IsActive())
                return copyFrameHook.unsafe_fastcall<void>(state, target);
            const int frame = Read<int>(state + frameIndexOffset);
            const std::uint8_t* const stock = state + framesOffset + frame * stockWidth * bufferRows * sizeof(std::uint16_t);
            const int width = stockWidth + margin * 2;
            for (int row = 0; !*isCopySkipped && row < stockHeight; ++row)
            {
                if (!Look::IsActive())
                    std::memcpy(&picture[row][margin], stock + row * stockWidth * sizeof(std::uint16_t), stockWidth * sizeof(std::uint16_t));
                std::uint8_t* const line = target->pixels + row * 2 * target->rowStep;
                for (int column = 0; column < width * 2; ++column)
                    std::memcpy(line + column * target->pixelStep, &picture[row][column / 2], sizeof(std::uint16_t));
                std::memcpy(line + target->rowStep, line, width * 2 * static_cast<std::size_t>(target->pixelStep));
            }
            const int nextFrame = frame ^ 1;
            std::memcpy(state + frameIndexOffset, &nextFrame, sizeof(nextFrame));
        }

        bool Install()
        {
            constexpr int frameSizeReady = 8;
            constexpr int shownSizeReady = 14;
            constexpr int skipFlagOperand = 5;
            constexpr int tableOperand = 10;
            std::uint8_t* const createFrame = GameCode::FindPattern("BA E0 01 00 00 8D 4A 20 E8");
            std::uint8_t* const showFrame = GameCode::FindPattern("C7 41 10 00 02 00 00 C7 41 14 C0 01 00 00 89 41 38");
            std::uint8_t* const copyFrame = GameCode::FindPattern("83 EC 0C 83 3D ?? ?? ?? ?? 00 55 8B E9 89 6C 24 0C 75");
            const std::uint8_t* const brightness = GameCode::FindPattern(
                "8B 83 30 39 02 00 C1 E0 11 05 ?? ?? ?? ?? 89 54 24 20 89 44 24 1C 69 83 A8 FA 05 00 00 F0 00 00 89 74 24 10 03 C8 "
                "8D 1C 4B 81 C3 A8 3A 02 00 8B 8F");
            if (!createFrame || !showFrame || !copyFrame || !brightness)
                return false;
            isCopySkipped = Read<const int*>(copyFrame + skipFlagOperand);
            brightnessTables = Read<const std::uint8_t*>(brightness + tableOperand);
            return InstallMidHook(machineHook, GameCode::FindPattern("8B 16 8B 8E 38 01 00 00 E8"), OnMachine, "Dracula X machine") &&
                   InstallHook(drawLineHook, GameCode::FindPattern("53 56 8B F1 57 83 BE 2C 39 02 00 00 8B BE 24 06 02 00"),
                               OnDrawLine, "Dracula X line drawing") &&
                   InstallHook(copyFrameHook, copyFrame, OnCopyFrame, "Dracula X frame copy") &&
                   InstallMidHook(showFrameHook, showFrame + shownSizeReady, OnShowFrame, "Dracula X shown size") &&
                   InstallMidHook(createFrameHook, createFrame + frameSizeReady, OnCreateFrame, "Dracula X frame creation");
        }
    }
}

namespace Scripts
{
    namespace
    {
        constexpr std::string_view readStickScript = R"(
function aar_read_stick()
{
  return ::g_input ? [::g_input.getRightAnalogStickX(), ::g_input.getRightAnalogStickY()] : [0.0, 0.0];
}

function aar_send_stick()
{
  while (true) {
    wait(0);
    if (!("g_emu_task" in getroottable()) || !::g_emu_task || !("g_input" in getroottable())) continue;
    local stick = ::aar_read_stick();
    ::g_emu_task.setRamValue({}, (stick[0] * 1000).tointeger(), (stick[1] * 1000).tointeger());
  }
}

::aar_stick_thread <- fork(::aar_send_stick);
)";

        constexpr std::string_view skipIntroScript = R"(
function check_bypass(can_menu_bypass, can_boot_attr=true)
{
  return true;
}
)";

        constexpr std::string_view skipTitleScript = R"(
::aar_title_shown <- false;
::aar_original_title_loop <- MenuModeTitleScreen._mainloop;
MenuModeTitleScreen._mainloop <- function()
{
  if (::aar_title_shown) return ::aar_original_title_loop.call(this);
  ::aar_title_shown = true;
  this._open();
  this._exec_main_internal(0);
  return false;
}
)";

        constexpr std::string_view startGameScript = R"(
::aar_start_game <- {};
::aar_original_select <- MenuGrandSelect.exec;
MenuGrandSelect.exec <- function()
{
  if (::aar_start_game < 0) return ::aar_original_select.call(this);
  local result = m_items[::aar_start_game];
  ::aar_start_game = -1;
  result["regionTag"] <- m_region;
  return result;
}
)";

        constexpr std::string_view fitMenuScript = R"(
function aar_menu_height()
{
  local bounds = System.getScreenBounds();
  local height = SCREEN_XSIZE.tofloat() * bounds.height / bounds.width;
  return height > SCREEN_YSIZE ? height : SCREEN_YSIZE;
}
)";
        constexpr std::string_view fillScreenScript = R"(
::aar_original_set2emu <- ::set2emu_screen_parameter;

function set2emu_screen_parameter(_systemdata, _emu_task)
{
  ::aar_original_set2emu(_systemdata, _emu_task);
  if (!_systemdata || !_emu_task || !_emu_task.initialized) return;
  local prof = ::get_current_title_prof();
  local isGba = "screen_setting_type_gba" in prof && prof["screen_setting_type_gba"];
  local pixelAspect = isGba ? 1.0 : 8.0 / 7.0;
  local bounds = System.getScreenBounds();
  local width = bounds.width.tofloat() / (_emu_task.getWidth() * pixelAspect);
  local height = bounds.height.tofloat() / _emu_task.getHeight();
  local scale = width < height ? width : height;
  _emu_task.scaleX = scale * pixelAspect;
  _emu_task.scaleY = scale;
  _emu_task.posX = 0;
  _emu_task.posY = 0;
}
)";
        constexpr std::string_view originalMenuFit = "::LayerFit.setFitHeight( SCREEN_YSIZE );";
        constexpr std::string_view narrowMenuFit = "::LayerFit.setFitHeight( ::aar_menu_height() );";

        SafetyHookMid loadScriptHook;

        std::string AdditionFor(std::string_view name)
        {
            const Settings::Values settings = Settings::Get();
            const auto isScript = [name](std::string_view file) { return name.find(file) != std::string_view::npos; };
            if (isScript("system/script/utils.nut"))
            {
                std::string script(readStickScript);
                script.replace(script.find("{}"), 2, std::to_string(Look::stickMessage));
                return std::string(fitMenuScript) + (Look::writeMemoryHook ? script : std::string());
            }
            if (isScript("setting_screen_sys.nut"))
                return std::string(fillScreenScript);
            if (isScript("init_specdepend.nut") && settings.skipIntro)
                return std::string(skipIntroScript);
            if (settings.startGame == 0)
                return {};
            if (isScript("script/mode_title.nut"))
                return std::string(skipTitleScript);
            if (isScript("mode_title_select_dra.nut"))
            {
                std::string script(startGameScript);
                script.replace(script.find("{}"), 2, std::to_string(settings.startGame - 1));
                return script;
            }
            return {};
        }

        void OnLoadScript(SafetyHookContext& context)
        {
            static std::string extended;
            auto* const arguments = reinterpret_cast<std::uintptr_t*>(context.esp) + 1;
            const auto* const text = reinterpret_cast<const char*>(context.edx);
            const int length = static_cast<int>(arguments[0]);
            const auto* const name = reinterpret_cast<const char*>(arguments[1]);
            const std::string addition = name && text && length > 0 ? AdditionFor(name) : std::string();
            if (addition.empty())
                return;
            extended = std::string(text, static_cast<std::size_t>(length)) + addition;
            if (const std::size_t fit = extended.find(originalMenuFit); fit != std::string::npos)
                extended.replace(fit, originalMenuFit.size(), narrowMenuFit);
            context.edx = reinterpret_cast<std::uintptr_t>(extended.data());
            arguments[0] = extended.size();
            SPDLOG_INFO("Extended script {}.", name);
        }

        bool Install()
        {
            return InstallMidHook(loadScriptHook, GameCode::FindScriptLoader(), OnLoadScript, "script loader");
        }
    }
}

namespace
{
    void InitializeLog()
    {
        const auto path = ModulePath(thisModule).replace_extension(L".log");
        auto logger = spdlog::basic_logger_mt(sFixName, path.string(), true);
        logger->flush_on(spdlog::level::info);
        spdlog::set_default_logger(std::move(logger));
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
        SPDLOG_INFO("{} v{} loaded.", sFixName, sFixVersion);
    }

    DWORD WINAPI WatchSettings(void*)
    {
        constexpr DWORD pollMilliseconds = 1000;
        while (true)
        {
            Sleep(pollMilliseconds);
            const Size previous = Settings::Get().resolution;
            if (Settings::ReloadWhenChanged() && Settings::Get().resolution != previous)
                GameWindow::ApplyResolution();
        }
    }

    bool IsGame()
    {
        const auto executable = ModulePath(nullptr);
        return _wcsicmp(executable.filename().c_str(), L"game.exe") == 0 &&
               std::filesystem::exists(executable.parent_path() / L"windata" / L"022");
    }

    void Initialize()
    {
        InitializeLog();
        Settings::file = ModulePath(thisModule).replace_extension(L".ini");
        if (!Settings::ReloadWhenChanged())
            SPDLOG_WARN("{} not readable, using the defaults.", Settings::file.filename().string());

        const bool isReady = Scripts::Install() && GameWindow::Install() && GameSettings::Install();
        if (!isReady)
        {
            ReportFailure("Unsupported game version.");
            return;
        }
        if (!Look::Install())
            SPDLOG_ERROR("The right stick camera is not available with this game version.");
        if (!DraculaX::Install())
            SPDLOG_ERROR("The wider Dracula X picture is not available with this game version.");
        if (!Emulator::Install())
            SPDLOG_ERROR("The wider picture is not available with this game version.");
        if (const HANDLE watcher = CreateThread(nullptr, 0, WatchSettings, nullptr, 0, nullptr))
            CloseHandle(watcher);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    thisModule = module;
    if (IsGame())
        Initialize();
    return TRUE;
}
