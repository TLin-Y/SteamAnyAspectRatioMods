#include "stdafx.h"
#include "helper.hpp"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

constexpr float originalAspect = 16.0f / 9.0f;
constexpr std::array<std::wstring_view, 2> gameExecutables{ L"KINGDOM HEARTS III.exe", L"KINGDOM HEARTS 0.2 Birth by Sleep.exe" };

std::wstring RunningGame()
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::filesystem::path(path).filename().wstring();
}

struct Size
{
    int width = 0;
    int height = 0;

    bool operator==(const Size&) const = default;
    bool IsValid() const { return width > 0 && height > 0; }
    float Aspect() const { return static_cast<float>(width) / static_cast<float>(height); }
};

template <typename Value>
class Temporary
{
public:
    Temporary(Value& target, Value value) : target(target), original(std::exchange(target, value)) {}
    ~Temporary() { target = original; }
    Temporary(const Temporary&) = delete;

private:
    Value& target;
    Value original;
};

template <typename Value>
Value& Field(void* object, std::size_t offset)
{
    return *reinterpret_cast<Value*>(static_cast<std::uint8_t*>(object) + offset);
}

Size Desktop()
{
    return { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}

namespace Settings
{
    constexpr float minMultiplier = 0.5f;
    constexpr float maxMultiplier = 2.0f;
    constexpr int maxDimension = 16384;
    constexpr ULONGLONG reloadIntervalMilliseconds = 1000;

    enum HudLayout : int
    {
        centered = 0,
        screenEdges = 1,
        centeredOnWideScreens = 2,
    };

    std::filesystem::path file;
    std::atomic<float> fovMultiplier = 1.0f;
    std::atomic<float> narrowScreenZoom = 0.5f;
    std::atomic<int> hudLayout = centeredOnWideScreens;
    bool skipIntro = true;
    bool replaceKeybladeMasters = true;
    Size customResolution;
    FILETIME loadedWriteTime{};

    float ReadMultiplier()
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"View", L"FOV", L"1.0", text, static_cast<DWORD>(std::size(text)), file.c_str());
        const float multiplier = std::wcstof(text, nullptr);
        if (multiplier >= minMultiplier && multiplier <= maxMultiplier)
            return multiplier;
        SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minMultiplier, maxMultiplier);
        return 1.0f;
    }

    float ReadNarrowScreenZoom()
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"View", L"NarrowScreenZoom", L"0.5", text, static_cast<DWORD>(std::size(text)), file.c_str());
        return std::clamp(std::wcstof(text, nullptr), 0.0f, 1.0f);
    }

    bool ReadSwitch(const wchar_t* section, const wchar_t* key)
    {
        wchar_t text[16]{};
        GetPrivateProfileStringW(section, key, L"true", text, static_cast<DWORD>(std::size(text)), file.c_str());
        return _wcsicmp(text, L"false") != 0 && std::wcscmp(text, L"0") != 0;
    }

    Size ReadResolution()
    {
        constexpr int useGameSize = 1;
        const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, file.c_str())),
                         static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, file.c_str())) };
        if (size.width == useGameSize)
            return {};
        if (!size.IsValid() || size.width > maxDimension || size.height > maxDimension)
            return Desktop();
        return size;
    }

    FILETIME WriteTime()
    {
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attributes))
            return {};
        return attributes.ftLastWriteTime;
    }

    void Read()
    {
        fovMultiplier = ReadMultiplier();
        narrowScreenZoom = ReadNarrowScreenZoom();
        customResolution = ReadResolution();
        hudLayout = GetPrivateProfileIntW(L"HUD", L"Layout", centeredOnWideScreens, file.c_str());
        skipIntro = ReadSwitch(L"Intro", L"Skip");
        replaceKeybladeMasters = ReadSwitch(L"Compatibility", L"ReplaceKeybladeMasters");
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), FOV multiplier {:.2f}, HUD layout {}, skip intro {}.",
                    customResolution.width, customResolution.height, fovMultiplier.load(), hudLayout.load(), skipIntro);
    }

    void Load(const std::filesystem::path& ini)
    {
        file = ini;
        loadedWriteTime = WriteTime();
        SPDLOG_INFO("{} {}.{}.{}", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        Read();
    }

    bool ReloadWhenChanged()
    {
        static ULONGLONG nextCheck = 0;
        if (GetTickCount64() < nextCheck)
            return false;
        nextCheck = GetTickCount64() + reloadIntervalMilliseconds;
        const FILETIME time = WriteTime();
        if (CompareFileTime(&time, &loadedWriteTime) == 0)
            return false;
        loadedWriteTime = time;
        Read();
        return true;
    }
}

namespace Game
{
    using Bytes = std::span<std::uint8_t>;

    Bytes image;
    std::vector<Bytes> code;
    std::vector<Bytes> data;

    struct Pattern
    {
        static constexpr int anyByte = -1;

        std::vector<int> bytes;

        Pattern(const char* text)
        {
            constexpr int hexadecimal = 16;
            std::istringstream words(text);
            for (std::string word; words >> word;)
                bytes.push_back(word == "?" ? anyByte : std::stoi(word, nullptr, hexadecimal));
        }

        Pattern(const void* value, std::size_t size)
        {
            const auto first = static_cast<const std::uint8_t*>(value);
            bytes.assign(first, first + size);
        }

        Pattern(std::initializer_list<Pattern> parts)
        {
            for (const Pattern& part : parts)
                bytes.insert(bytes.end(), part.bytes.begin(), part.bytes.end());
        }

        std::vector<std::uint8_t*> FindAll(Bytes area) const
        {
            const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == anyByte || wanted == actual; };
            std::vector<std::uint8_t*> found;
            for (auto from = area.begin();; ++from)
            {
                from = std::search(from, area.end(), bytes.begin(), bytes.end(), isSame);
                if (from == area.end())
                    return found;
                found.push_back(&*from);
            }
        }

        std::vector<std::uint8_t*> FindAll(const std::vector<Bytes>& areas) const
        {
            std::vector<std::uint8_t*> found;
            for (const Bytes area : areas)
                std::ranges::copy(FindAll(area), std::back_inserter(found));
            return found;
        }

        bool IsIn(Bytes area) const { return !FindAll(area).empty(); }
    };

    template <typename Value>
    Pattern Exactly(Value value)
    {
        return Pattern(&value, sizeof(value));
    }

    void Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        image = { base, nt->OptionalHeader.SizeOfImage };
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
        {
            const bool isCode = (section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
            (isCode ? code : data).push_back({ base + section.VirtualAddress, section.Misc.VirtualSize });
        }
    }

    bool IsUnpacked()
    {
        constexpr std::uint8_t paddingBetweenFunctions = 0xCC;
        constexpr std::ptrdiff_t minimumPaddingShare = 100;
        const Bytes text = code.front();
        return std::ranges::count(text, paddingBetweenFunctions) * minimumPaddingShare > std::ssize(text);
    }

    std::size_t Offset(const void* address)
    {
        return static_cast<const std::uint8_t*>(address) - image.data();
    }

    bool Contains(Bytes area, const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= area.data() && byte + size <= area.data() + area.size();
    }

    bool IsCode(const void* address, std::size_t size)
    {
        return std::ranges::any_of(code, [&](Bytes section) { return Contains(section, address, size); });
    }

    std::uint8_t* RipRelativeTarget(std::uint8_t* displacement)
    {
        return displacement + sizeof(std::int32_t) + Field<std::int32_t>(displacement, 0);
    }

    Bytes FunctionAt(std::uint8_t* address)
    {
        DWORD64 base = 0;
        const auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
        if (!entry)
            return {};
        const auto start = reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress);
        return { start, static_cast<std::size_t>(entry->EndAddress - entry->BeginAddress) };
    }

    std::uint8_t* FunctionStart(std::uint8_t* address)
    {
        constexpr std::uint8_t chained = UNW_FLAG_CHAININFO << 3;
        constexpr std::size_t headerSize = 4;
        DWORD64 base = 0;
        auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
        while (entry)
        {
            const auto unwind = reinterpret_cast<std::uint8_t*>(base + entry->UnwindData);
            if (!(unwind[0] & chained))
                return reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress);
            const std::size_t evenCodeCount = (unwind[2] + 1) & ~1;
            entry = reinterpret_cast<RUNTIME_FUNCTION*>(unwind + headerSize + evenCodeCount * sizeof(std::uint16_t));
        }
        return nullptr;
    }

    std::vector<std::uint8_t**> VirtualTableEntries(std::uint8_t* function)
    {
        std::vector<std::uint8_t**> entries;
        for (std::uint8_t* const match : Exactly(function).FindAll(data))
            if (reinterpret_cast<std::uintptr_t>(match) % sizeof(function) == 0)
                entries.push_back(reinterpret_cast<std::uint8_t**>(match));
        return entries;
    }

    std::vector<std::uint8_t*> TextLoads(const Pattern& loadText, std::wstring_view text)
    {
        constexpr std::size_t displacementOffset = 3;
        const std::size_t textBytes = (text.size() + 1) * sizeof(wchar_t);
        std::vector<std::uint8_t*> loads;
        for (std::uint8_t* const load : loadText.FindAll(code))
        {
            const auto target = reinterpret_cast<const wchar_t*>(RipRelativeTarget(load + displacementOffset));
            if (Contains(image, target, textBytes) && std::wstring_view(target, text.size()) == text &&
                target[text.size()] == L'\0')
                loads.push_back(load);
        }
        return loads;
    }

    template <typename Found>
    Found Only(const char* name, const std::set<Found>& found)
    {
        if (found.size() != 1)
        {
            SPDLOG_ERROR("{}: {} candidates.", name, found.size());
            return {};
        }
        if constexpr (std::is_pointer_v<Found>)
            SPDLOG_INFO("{} at game+0x{:X}.", name, Offset(*found.begin()));
        else
            SPDLOG_INFO("{} at +0x{:X}.", name, *found.begin());
        return *found.begin();
    }

    template <typename Replacement>
    bool Hook(SafetyHookInline& hook, std::uint8_t* function, Replacement replacement)
    {
        if (function)
            hook = safetyhook::create_inline(function, replacement, SafetyHookInline::StartDisabled);
        return hook && hook.enable();
    }
}

namespace Resolution
{
    enum WindowMode : int
    {
        windowedFullscreen = 1,
        windowed = 2,
    };

    constexpr ULONGLONG checkIntervalMilliseconds = 2000;
    constexpr int maxFailedAttempts = 10;

    SafetyHookInline requestHook;
    Size screen;

    Size Wanted()
    {
        const Size desktop = Desktop();
        Size wanted = Settings::customResolution;
        if (desktop.IsValid() && (wanted.width > desktop.width || wanted.height > desktop.height))
        {
            const float scale = (std::min)(static_cast<float>(desktop.width) / wanted.width,
                                           static_cast<float>(desktop.height) / wanted.height);
            wanted = { static_cast<int>(wanted.width * scale), static_cast<int>(wanted.height * scale) };
        }
        return wanted;
    }

    WindowMode ModeFor(Size size)
    {
        return size == Desktop() ? windowedFullscreen : windowed;
    }

    void Request(Size size)
    {
        SPDLOG_INFO("Resolution {}x{} -> {}x{}.", screen.width, screen.height, size.width, size.height);
        requestHook.call<void>(size.width, size.height, static_cast<int>(ModeFor(size)));
    }

    void Keep(Size viewport, bool settingsChanged)
    {
        static ULONGLONG nextCheck = 0;
        static int failedAttempts = 0;
        screen = viewport;
        if (settingsChanged)
        {
            nextCheck = 0;
            failedAttempts = 0;
        }
        if (!requestHook || !Settings::customResolution.IsValid() || GetTickCount64() < nextCheck)
            return;
        nextCheck = GetTickCount64() + checkIntervalMilliseconds;
        const Size wanted = Wanted();
        if (screen == wanted)
            failedAttempts = 0;
        else if (failedAttempts++ < maxFailedAttempts)
            Request(wanted);
    }

    void OnRequestChange(int width, int height, int mode)
    {
        if (Settings::customResolution.IsValid())
        {
            const Size wanted = Wanted();
            SPDLOG_INFO("Game asked for {}x{} mode {}; using {}x{}.", width, height, mode, wanted.width, wanted.height);
            width = wanted.width;
            height = wanted.height;
            mode = ModeFor(wanted);
        }
        requestHook.call<void>(width, height, mode);
    }

    std::uint8_t* FindRequestFunction()
    {
        const Game::Pattern shortModeSwitch("45 85 C0 74 ? 41 83 E8 01 74");
        const Game::Pattern longModeSwitch("45 85 C0 0F 84 ? ? ? ? 41 83 E8 01 74");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const load : Game::TextLoads("48 8D 15 ? ? ? ?", L"%dx%d%s"))
        {
            const Game::Bytes function = Game::FunctionAt(load);
            if (!function.empty() && (shortModeSwitch.IsIn(function) || longModeSwitch.IsIn(function)))
                functions.insert(function.data());
        }
        return Game::Only("RequestResolutionChange", functions);
    }

    bool Install()
    {
        return Game::Hook(requestHook, FindRequestFunction(), OnRequestChange);
    }
}

namespace Scene
{
    using Register = safetyhook::Xmm SafetyHookContext::*;

    struct Fit
    {
        const char* pattern;
        std::size_t shapeLoadedOffset;
        safetyhook::MidHookFn useScreenShape;
    };

    template <Register designedShape>
    void UseScreenShape(SafetyHookContext& context)
    {
        (context.*designedShape).f32[0] = context.xmm0.f32[0];
    }

    constexpr auto inXmm6 = UseScreenShape<&SafetyHookContext::xmm6>;
    constexpr auto inXmm7 = UseScreenShape<&SafetyHookContext::xmm7>;
    constexpr auto inXmm9 = UseScreenShape<&SafetyHookContext::xmm9>;

    constexpr std::array<Fit, 2> renderTargetFits{ {
        { "FF 90 50 01 00 00 F3 44 0F 10 0D ? ? ? ? F3 41 0F 5C C1", 15, inXmm9 },
        { "F3 44 0F 10 0D ? ? ? ? 41 0F 2F C1 73 ? 48 8B 40 18", 9, inXmm9 },
    } };
    constexpr std::array<Fit, 3> pictureFits{ {
        { "FF 90 50 01 00 00 F3 0F 10 3D ? ? ? ? F3 0F 5C C7 48 8B 03 48 8B CB 41 0F 2F C1", 14, inXmm7 },
        { "FF 92 50 01 00 00 48 8B 03 F3 0F 10 35 ? ? ? ? 0F 2F C6 73 ? 48 8B 40 18", 17, inXmm6 },
        { "FF 90 50 01 00 00 F3 0F 10 3D ? ? ? ? 48 8B CB 48 8B 03 F3 0F 5C C7 44 0F 28", 14, inXmm7 },
    } };

    std::vector<SafetyHookMid> hooks;

    bool Release(const char* name, std::span<const Fit> fits)
    {
        for (const Fit& fit : fits)
            for (std::uint8_t* const match : Game::Pattern(fit.pattern).FindAll(Game::code))
            {
                hooks.push_back(safetyhook::create_mid(match + fit.shapeLoadedOffset, fit.useScreenShape));
                SPDLOG_INFO("{} at game+0x{:X}: {}.", name, Game::Offset(match), static_cast<bool>(hooks.back()));
                return static_cast<bool>(hooks.back());
            }
        SPDLOG_WARN("{}: not found.", name);
        return false;
    }

    bool Install()
    {
        Release("Render target fit", renderTargetFits);
        return Release("Picture fit", pictureFits);
    }
}

namespace GummiShipHud
{
    struct ScriptValue
    {
        std::uint64_t neighbours[2]{};
        void* owner = nullptr;
        std::uint32_t type = 0;
        double number = 0.0;
        std::uint64_t extra = 0;
    };

    struct Coordinate
    {
        const char* path;
        bool isVertical;
        double direction;
        double designed = 0.0;
        std::optional<double> placed;
    };

    constexpr std::wstring_view movieName = L"HudGumi";
    constexpr double stageWidth = 1920.0;
    constexpr double stageHeight = 1080.0;
    constexpr double towardsStart = -1.0;
    constexpr double towardsEnd = 1.0;
    constexpr double tolerance = 0.1;
    constexpr std::uint32_t numberType = 5;
    constexpr std::size_t advanceSlot = 24;
    constexpr std::size_t scriptRootOffset = 0x18;
    constexpr std::size_t setVariableSlot = 48;
    constexpr std::size_t getVariableSlot = 49;

    std::array<Coordinate, 6> coordinates{ {
        { "root1.gumiHud.radar.x", false, towardsStart },
        { "root1.gumiHud.radar.y", true, towardsEnd },
        { "root1.gumiHud.gumiSet.x", false, towardsEnd },
        { "root1.gumiHud.gumiSet.y", true, towardsEnd },
        { "root1.gumiHud.level.x", false, towardsEnd },
        { "root1.gumiHud.level.y", true, towardsStart },
    } };
    std::atomic<void*> shipView = nullptr;
    SafetyHookInline hook;

    double RoomBeyondStage(bool isVertical)
    {
        const Size screen = Resolution::screen;
        if (!screen.IsValid() || Settings::hudLayout == Settings::centered)
            return 0.0;
        if (isVertical)
            return (std::max)(0.0, std::round((stageWidth / screen.Aspect() - stageHeight) / 2.0));
        if (Settings::hudLayout != Settings::screenEdges)
            return 0.0;
        return (std::max)(0.0, std::round((stageHeight * screen.Aspect() - stageWidth) / 2.0));
    }

    std::optional<double> Read(void* root, const char* path)
    {
        using GetVariable = bool (*)(void* root, ScriptValue* value, const char* path);
        ScriptValue value;
        if (!Field<GetVariable*>(root, 0)[getVariableSlot](root, &value, path) || value.type != numberType)
            return std::nullopt;
        return value.number;
    }

    void Write(void* root, const char* path, double number)
    {
        using SetVariable = bool (*)(void* root, const char* path, const ScriptValue* value, int kind);
        ScriptValue value;
        value.type = numberType;
        value.number = number;
        Field<SetVariable*>(root, 0)[setVariableSlot](root, path, &value, 0);
    }

    void Place(void* root, Coordinate& coordinate)
    {
        const auto current = Read(root, coordinate.path);
        if (!current)
            return;
        if (!coordinate.placed || std::abs(*current - *coordinate.placed) > tolerance)
            coordinate.designed = *current;
        coordinate.placed = coordinate.designed + coordinate.direction * RoomBeyondStage(coordinate.isVertical);
        if (std::abs(*current - *coordinate.placed) > tolerance)
            Write(root, coordinate.path, *coordinate.placed);
    }

    float Advance(void* view, float seconds, std::uint32_t catchUpFrames, bool capture)
    {
        if (view == shipView)
            for (Coordinate& coordinate : coordinates)
                Place(Field<void*>(view, scriptRootOffset), coordinate);
        return hook.unsafe_call<float>(view, seconds, catchUpFrames, capture);
    }

    void Remember(void* view, std::wstring_view name)
    {
        if (name != movieName)
        {
            if (view == shipView)
                shipView = nullptr;
            return;
        }
        shipView = view;
        if (hook)
            return;
        hook = safetyhook::create_inline(Field<void**>(view, 0)[advanceSlot], Advance);
        SPDLOG_INFO("Gummi ship HUD: {}.", static_cast<bool>(hook));
    }
}

namespace Hud
{
    enum class Edge
    {
        none,
        top,
        bottom,
        left,
        right,
    };

    struct Movie
    {
        std::wstring_view name;
        Edge vertical;
        Edge horizontal;
    };

    struct Viewport
    {
        int bufferWidth;
        int bufferHeight;
        int left;
        int top;
        int width;
        int height;
        int scissor[4];
        std::uint32_t flags;
        float scale;
        float pixelAspect;
    };

    struct Text
    {
        const wchar_t* characters;
        int length;
        int capacity;
    };

    constexpr std::array<Movie, 7> edgeMovies{ {
        { L"HudCommand", Edge::bottom, Edge::left },
        { L"HudXehanort", Edge::bottom, Edge::left },
        { L"HudUx", Edge::bottom, Edge::left },
        { L"HudStatus", Edge::bottom, Edge::right },
        { L"HudLeft", Edge::top, Edge::left },
        { L"HudRight", Edge::top, Edge::right },
        { L"NaviMapGra", Edge::top, Edge::right },
    } };
    constexpr std::array<std::wstring_view, 3> screenFilters{ L"ScreenFilter", L"Wipe", L"BlackFade" };
    constexpr std::array<std::wstring_view, 2> pictures{ L"/00_system/VideoPlayer", L"/Scaleform/11_title/Title" };
    constexpr std::wstring_view topAndBottomMovie = L"HudStatus";
    constexpr int topAndBottomInset = 1;
    constexpr std::size_t setScaleModeSlot = 14;
    constexpr std::size_t getScaleModeSlot = 15;
    constexpr int showWholeStage = 1;
    constexpr std::size_t setAlignmentSlot = 16;
    constexpr std::size_t getVisibleFrameSlot = 18;
    constexpr int keepScale = 0;
    constexpr int alignBottom = 2;
    constexpr std::size_t getOwnerSlot = 39;
    constexpr std::size_t ownerSearchLength = 0x200;
    constexpr std::size_t movieViewOffset = 0x70;

    SafetyHookInline hook;
    std::atomic<int> stretchedHeight = 0;
    float stageWidth = 0.0f;
    std::optional<int> originalScaleMode;
    bool canStretchMovies = false;

    template <typename Value>
    bool Read(const void* address, Value& value)
    {
        __try
        {
            value = *static_cast<const Value*>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    const std::uint8_t* MovieShownBy(void* view)
    {
        using GetOwner = const std::uint8_t* (*)(void* view);
        const auto owner = Field<GetOwner*>(view, 0)[getOwnerSlot](view);
        for (std::size_t offset = 0; owner && offset < ownerSearchLength; offset += sizeof(void*))
        {
            const std::uint8_t* movie = nullptr;
            void* shown = nullptr;
            if (Read(owner + offset, movie) && movie && Read(movie + movieViewOffset, shown) && shown == view)
                return movie;
        }
        return nullptr;
    }

    std::wstring_view PathOf(void* view)
    {
        const auto path = reinterpret_cast<const Text*>(MovieShownBy(view));
        if (!path || !path->characters)
            return {};
        return path->characters;
    }

    std::wstring_view NameIn(std::wstring_view path)
    {
        return path.substr(path.find_last_of(L"./") + 1);
    }

    int Shifted(int margin, Edge edge)
    {
        if (edge == Edge::top || edge == Edge::left)
            return 0;
        if (edge == Edge::bottom || edge == Edge::right)
            return margin;
        return margin / 2;
    }

    bool StartsWithAny(std::wstring_view name, std::span<const std::wstring_view> starts)
    {
        return std::ranges::any_of(starts, [name](std::wstring_view start) { return name.starts_with(start); });
    }

    bool IsPicture(std::wstring_view path)
    {
        return std::ranges::any_of(pictures, [path](std::wstring_view picture) { return path.find(picture) != std::wstring_view::npos; });
    }

    float StageWidth(void* view)
    {
        using GetVisibleFrame = void* (*)(void* view, float* edges);
        std::array<float, 4> edges{};
        Field<GetVisibleFrame*>(view, 0)[getVisibleFrameSlot](view, edges.data());
        return edges[2] - edges[0];
    }

    int ScaleModeOf(void* view)
    {
        using GetScaleMode = int (*)(void* view);
        return Field<GetScaleMode*>(view, 0)[getScaleModeSlot](view);
    }

    void SetScaleModeOf(void* view, int mode)
    {
        using SetScaleMode = void (*)(void* view, int mode);
        if (ScaleModeOf(view) != mode)
            Field<SetScaleMode*>(view, 0)[setScaleModeSlot](view, mode);
    }

    void StretchDownwards(void* view, const Viewport& wanted, Viewport& placed)
    {
        using SetAlignment = void (*)(void* view, int alignment);
        if (ScaleModeOf(view) != keepScale)
        {
            hook.call<void>(view, &wanted);
            stageWidth = StageWidth(view);
            originalScaleMode = ScaleModeOf(view);
            SetScaleModeOf(view, keepScale);
            Field<SetAlignment*>(view, 0)[setAlignmentSlot](view, alignBottom);
        }
        placed.top = topAndBottomInset;
        placed.height = placed.bufferHeight - 2 * topAndBottomInset;
        placed.scale = stageWidth / static_cast<float>(placed.width);
        stretchedHeight = placed.height;
    }

    void Place(void* view, const Viewport* wanted)
    {
        Viewport placed = *wanted;
        const std::wstring_view path = PathOf(view);
        const std::wstring_view name = NameIn(path);
        GummiShipHud::Remember(view, name);
        const auto movie = std::ranges::find_if(edgeMovies, [name](const Movie& entry) { return name.starts_with(entry.name); });
        const bool hasTopAndBottom = canStretchMovies && name.starts_with(topAndBottomMovie);
        const bool stretches = hasTopAndBottom && placed.height < placed.bufferHeight && Settings::hudLayout != Settings::centered;
        if (hasTopAndBottom && !stretches && originalScaleMode && ScaleModeOf(view) == keepScale)
            SetScaleModeOf(view, *originalScaleMode);
        if (StartsWithAny(name, screenFilters))
        {
            placed.left = 0;
            placed.top = 0;
            placed.width = placed.bufferWidth;
            placed.height = placed.bufferHeight;
        }
        else if (stretches)
            StretchDownwards(view, *wanted, placed);
        else if (movie != edgeMovies.end() && Settings::hudLayout != Settings::centered)
        {
            placed.top = Shifted(placed.bufferHeight - placed.height, movie->vertical);
            placed.left = Shifted(placed.bufferWidth - placed.width,
                                  Settings::hudLayout == Settings::screenEdges ? movie->horizontal : Edge::none);
        }
        else if (movie == edgeMovies.end() && !name.empty() && !IsPicture(path))
        {
            placed.left = 0;
            placed.top = 0;
            placed.width = placed.bufferWidth;
            placed.height = placed.bufferHeight;
            SetScaleModeOf(view, showWholeStage);
        }
        hook.call<void>(view, &placed);
    }

    bool Install()
    {
        const Game::Pattern setViewport("40 53 56 57 48 81 EC ? 00 00 00 48 8B ? 48 8D B1 ? ? 00 00 48 8B ? 48 8B D6 48 8B ? 41 B8 34 00 00 00 E8");
        const auto found = setViewport.FindAll(Game::code);
        return Game::Hook(hook, Game::Only("Movie viewport", std::set<std::uint8_t*>(found.begin(), found.end())), Place);
    }
}

namespace WorldMarkers
{
    struct Projection
    {
        RECT screen;
        float viewProjection[16];
        float stagePerPixelAcross;
        float stagePerPixelDown;
    };

    constexpr float stageHeight = 1080.0f;
    constexpr std::size_t projectionOnStack = 0x20;
    constexpr std::size_t searchLength = 0x68;
    constexpr std::uint8_t matrixStart = 0x30;
    constexpr std::uint8_t matrixLastRow = 0x60;

    SafetyHookMid hook;

    void FitStage(SafetyHookContext& context)
    {
        auto& projection = *reinterpret_cast<Projection*>(context.rsp + projectionOnStack);
        const float across = projection.stagePerPixelAcross;
        const float down = projection.stagePerPixelDown;
        if (!(across > 0.0f && down > 0.0f))
            return;
        const float scale = (std::max)(across, down);
        for (std::size_t row = 0; row < 4; ++row)
        {
            projection.viewProjection[row * 4] *= scale / across;
            projection.viewProjection[row * 4 + 1] *= scale / down;
        }
    }

    std::uint8_t* ProjectionReadyAfter(std::uint8_t* acrossStored)
    {
        const Game::Pattern loadHeight("F3 0F 10 0D");
        const Game::Pattern storeDown("F3 0F 11 4C 24 74");
        const Game::Pattern storeRow("0F 29 ? 24 ?");
        constexpr std::size_t loadLength = 8;
        constexpr std::size_t storeRowLength = 5;
        constexpr std::size_t matrixRows = 4;
        const Game::Bytes nearby{ acrossStored, searchLength };
        for (std::uint8_t* const load : loadHeight.FindAll(nearby))
        {
            float loaded = 0.0f;
            const auto constant = load + loadLength + Field<std::int32_t>(load, loadLength - sizeof(std::int32_t));
            if (!Hud::Read(constant, loaded) || loaded != stageHeight)
                continue;
            if (!storeDown.IsIn(nearby))
                continue;
            std::set<std::uint8_t> rows;
            for (std::uint8_t* const store : storeRow.FindAll(nearby))
            {
                const std::uint8_t offset = store[storeRowLength - 1];
                if (offset >= matrixStart && offset <= matrixLastRow)
                    rows.insert(offset);
                if (rows.size() == matrixRows)
                    return store + storeRowLength;
            }
        }
        return nullptr;
    }

    bool Install()
    {
        const Game::Pattern storeAcross("F3 0F 11 4C 24 70");
        std::set<std::uint8_t*> sites;
        for (std::uint8_t* const store : storeAcross.FindAll(Game::code))
            if (std::uint8_t* const ready = ProjectionReadyAfter(store))
                sites.insert(ready);
        if (std::uint8_t* const site = Game::Only("World markers", sites))
            hook = safetyhook::create_mid(site, FitStage);
        return static_cast<bool>(hook);
    }
}

namespace FullScreenShapes
{
    struct Row
    {
        float scale[2];
        float unused;
        float center;
    };

    struct Span
    {
        float low;
        float high;
    };

    constexpr float vertexReach = 32767.0f;
    constexpr float screenEdge = 1.0f;
    constexpr float inwardTolerance = 0.01f;
    constexpr float bleed = 0.03f;
    constexpr float textReach = 1.5f;

    SafetyHookMid hook;

    Span SpanOf(const Row& row)
    {
        const float half = (std::abs(row.scale[0]) + std::abs(row.scale[1])) * vertexReach;
        return { row.center - half, row.center + half };
    }

    bool Covers(Span span)
    {
        return span.low <= -screenEdge + inwardTolerance && span.high >= screenEdge - inwardTolerance;
    }

    bool IsText(Span span)
    {
        return span.low < -textReach || span.high > textReach;
    }

    bool IsAt(float edge, float stageEdge)
    {
        return edge >= stageEdge - inwardTolerance && edge <= stageEdge + bleed;
    }

    void Pull(Row& row, std::size_t axis, float stageEdge)
    {
        const Span drawn = SpanOf(row);
        const float low = IsAt(-drawn.low, stageEdge) ? -screenEdge : drawn.low;
        const float high = IsAt(drawn.high, stageEdge) ? screenEdge : drawn.high;
        row.scale[axis] = std::copysign((high - low) / (2.0f * vertexReach), row.scale[axis]);
        row.center = (low + high) / 2.0f;
    }

    void ReachScreenEdges(SafetyHookContext& context)
    {
        const Size screen = Resolution::screen;
        if (!screen.IsValid())
            return;
        auto* const rows = reinterpret_cast<Row*>(context.r9);
        Row& across = rows[0];
        Row& down = rows[1];
        if (across.scale[1] != 0.0f || down.scale[0] != 0.0f || IsText(SpanOf(across)) || IsText(SpanOf(down)))
            return;
        const float shape = screen.Aspect() / originalAspect;
        if (shape < 1.0f && Covers(SpanOf(across)))
            Pull(down, 1, shape);
        else if (shape > 1.0f && Covers(SpanOf(down)))
            Pull(across, 0, 1.0f / shape);
    }

    bool Install()
    {
        const Game::Pattern passMatrix("4C 8D 4D ? 33 DB 89 5C 24 28 C7 44 24 20 08 00 00 00 41 B8 10 00 00 00");
        constexpr std::size_t matrixLoadedOffset = 10;
        const auto found = passMatrix.FindAll(Game::code);
        if (std::uint8_t* const site = Game::Only("Shape matrix", std::set<std::uint8_t*>(found.begin(), found.end())))
            hook = safetyhook::create_mid(site + matrixLoadedOffset, ReachScreenEdges);
        return static_cast<bool>(hook);
    }
}

namespace TopOfStretchedMovie
{
    using FullScreenShapes::Row;

    std::vector<SafetyHookMid> hooks;

    float HeightOf(const Row* view, int width)
    {
        return static_cast<float>(width) * std::abs(view[0].scale[0] / view[1].scale[1]);
    }

    void RaiseUpperPart(SafetyHookContext& context)
    {
        constexpr float tolerance = 0.5f;
        const auto* const view = reinterpret_cast<const Row*>(context.rdx);
        const Size screen = Resolution::screen;
        const auto stretched = static_cast<float>(Hud::stretchedHeight.load());
        if (stretched == 0.0f || !screen.IsValid() || std::abs(HeightOf(view, screen.width) - stretched) > tolerance)
            return;
        Row& down = reinterpret_cast<Row*>(context.rax)[1];
        const float margin = (std::max)(0.0f, 1.0f - static_cast<float>(screen.width) / originalAspect / stretched);
        const float stageMiddle = -margin;
        if (down.center > stageMiddle)
            down.center += 2.0f * margin;
    }

    std::uint8_t* TargetOf(std::uint8_t* call)
    {
        constexpr std::size_t callSize = 5;
        return call + callSize + Field<std::int32_t>(call, 1);
    }

    bool Install()
    {
        const Game::Pattern placeCachedPicture("48 81 C2 E0 01 00 00 4D 03 C1 E8");
        const Game::Pattern placeFreshPicture("48 81 C2 E0 01 00 00 E8");
        constexpr std::size_t cachedCall = 10;
        constexpr std::size_t freshCall = 7;
        constexpr std::size_t callSize = 5;
        const auto cached = placeCachedPicture.FindAll(Game::code);
        if (cached.size() != 1)
            return false;
        std::vector<std::uint8_t*> calls{ cached.front() + cachedCall };
        for (std::uint8_t* const match : placeFreshPicture.FindAll(Game::code))
            if (TargetOf(match + freshCall) == TargetOf(calls.front()))
                calls.push_back(match + freshCall);
        if (calls.size() < 2)
            return false;
        for (std::uint8_t* const call : calls)
            hooks.push_back(safetyhook::create_mid(call + callSize, RaiseUpperPart));
        return std::ranges::all_of(hooks, [](const SafetyHookMid& hook) { return static_cast<bool>(hook); });
    }
}

namespace BootVideo
{
    constexpr std::array<std::wstring_view, 2> paths{ L"en/copyright", L"copyright" };
    constexpr std::ptrdiff_t searchedLength = 0x200;
    constexpr std::size_t skipJumpSize = 6;

    std::uint8_t* FindPathUse(std::wstring_view path)
    {
        const Game::Pattern text(path.data(), (path.size() + 1) * sizeof(wchar_t));
        const Game::Pattern loadByAddress("48 8D 15");
        const Game::Pattern loadByValue("0F 10 05");
        const auto texts = text.FindAll(Game::data);
        if (texts.empty())
            return nullptr;
        for (const Game::Pattern& load : { loadByAddress, loadByValue })
            for (std::uint8_t* const match : load.FindAll(Game::code))
                if (Game::RipRelativeTarget(match + load.bytes.size()) == texts.front())
                    return match;
        return nullptr;
    }

    std::uint8_t* FindSkipJump(std::uint8_t* use)
    {
        for (std::uint8_t* at = use - skipJumpSize; at > use - searchedLength; --at)
            if (at[0] == 0x0F && at[1] == 0x84)
            {
                const std::uint8_t* const target = Game::RipRelativeTarget(at + 2);
                if (target > use && target < use + 4 * searchedLength)
                    return at;
            }
        return nullptr;
    }

    bool Skip()
    {
        if (!Settings::skipIntro)
            return true;
        std::uint8_t* use = nullptr;
        for (const std::wstring_view path : paths)
            use = use ? use : FindPathUse(path);
        std::uint8_t* const jump = use ? FindSkipJump(use) : nullptr;
        if (!jump)
        {
            SPDLOG_WARN("Boot video: not found.");
            return false;
        }
        std::array<std::uint8_t, skipJumpSize> always{ 0xE9, 0, 0, 0, 0, 0x90 };
        Field<std::int32_t>(always.data(), 1) = Field<std::int32_t>(jump, 2) + 1;
        Memory::PatchBytes(jump, reinterpret_cast<const char*>(always.data()), static_cast<unsigned int>(always.size()));
        SPDLOG_INFO("Boot video skipped at game+0x{:X}.", Game::Offset(jump));
        return true;
    }
}

namespace Camera
{
    constexpr std::size_t fovOffset = 0x18;
    constexpr std::size_t flagsOffset = 0x38;
    constexpr std::size_t viewRectOffset = 0x90;
    constexpr std::uint8_t constrainAspectRatio = 1;
    constexpr std::uint8_t maintainXFov = 1;

    SafetyHookInline hook;

    float WidenedFov(float fov, float widening)
    {
        constexpr float maxFov = 170.0f;
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float scaled = (std::min)(fov * Settings::fovMultiplier, maxFov);
        return (std::min)(std::atan(std::tan(scaled * halfRadians) * widening) / halfRadians, maxFov);
    }

    float WideningFor(float shape)
    {
        return shape >= 1.0f ? shape : std::pow(shape, Settings::narrowScreenZoom.load());
    }

    void OnCalculateProjection(void* view, const std::uint8_t* axis, void* viewport, void* data)
    {
        const RECT rect = Field<RECT>(data, viewRectOffset);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());
        if (!screen.IsValid())
            return hook.call<void>(view, axis, viewport, data);
        auto& fov = Field<float>(view, fovOffset);
        auto& flags = Field<std::uint8_t>(view, flagsOffset);
        const Temporary fullScreen(flags, static_cast<std::uint8_t>(flags & ~constrainAspectRatio));
        const Temporary newFov(fov, WidenedFov(fov, WideningFor(screen.Aspect() / originalAspect)));
        hook.call<void>(view, &maintainXFov, viewport, data);
    }

    bool Install()
    {
        const Game::Pattern body("49 81 C1 90 00 00 00 F6 41 38 01 48 8B D9");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : body.FindAll(Game::code))
            if (std::uint8_t* const start = Game::FunctionStart(match))
                functions.insert(start);
        return Game::Hook(hook, Game::Only("Camera projection", functions), OnCalculateProjection);
    }
}

namespace KeybladeMasters
{
    constexpr wchar_t fileName[] = L"KH3-UW.asi";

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
            SPDLOG_WARN("Keyblade Masters Ultrawide is installed and ReplaceKeybladeMasters is false: this mod stays off");
        else if (!SwitchOff(folder))
            SPDLOG_ERROR("Keyblade Masters Ultrawide could not be switched off (error {}): remove its .asi file, this mod stays off", GetLastError());
        else if (loaded)
            SPDLOG_WARN("Keyblade Masters Ultrawide is switched off from the next start, this mod stays off until then");
        else
        {
            SPDLOG_INFO("Keyblade Masters Ultrawide is switched off");
            return false;
        }
        return true;
    }
}

void InstallHooks()
{
    const bool resolutionKept = Resolution::Install();
    const bool sceneFills = Scene::Install();
    const bool hudPlaced = Hud::Install();
    const bool markersFollow = WorldMarkers::Install();
    const bool shapesReach = FullScreenShapes::Install();
    Hud::canStretchMovies = TopOfStretchedMovie::Install();
    const bool introSkipped = BootVideo::Skip();
    const bool cameraFixed = Camera::Install();
    SPDLOG_INFO("Resolution {}, scene {}, HUD {}, world markers {}, full-screen shapes {}, enemy gauge {}, intro skip {}, camera {}.", resolutionKept, sceneFills, hudPlaced, markersFollow, shapesReach, Hud::canStretchMovies, introSkipped, cameraFixed);
}

DWORD WINAPI InstallWhenUnpacked(void*)
{
    constexpr DWORD retryMilliseconds = 5;
    constexpr ULONGLONG timeoutMilliseconds = 60000;
    const ULONGLONG start = GetTickCount64();
    while (!Game::IsUnpacked() && GetTickCount64() - start < timeoutMilliseconds)
        Sleep(retryMilliseconds);
    InstallHooks();
    return 0;
}

std::filesystem::path FindSettings(const std::filesystem::path& folder)
{
    const auto own = folder / (sFixName + ".ini");
    const auto collection = folder.parent_path().parent_path().parent_path() / L"KH_ARFix.ini";
    std::error_code error;
    return !std::filesystem::exists(own, error) && std::filesystem::exists(collection, error) ? collection : own;
}

bool IsGameProcess()
{
    const std::wstring name = RunningGame();
    return std::ranges::find(gameExecutables, std::wstring_view(name)) != gameExecutables.end();
}

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    if (!IsGameProcess())
        return TRUE;
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    const auto folder = std::filesystem::path(path).parent_path();
    try
    {
        spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, (folder / (sFixName + ".log")).string(), true));
        spdlog::flush_on(spdlog::level::info);
    }
    catch (const spdlog::spdlog_ex& error)
    {
        OutputDebugStringA(error.what());
    }
    Settings::Load(FindSettings(folder));
    if (KeybladeMasters::OwnsThisRun(folder, Settings::replaceKeybladeMasters))
        return TRUE;
    Game::Load();
    if (Game::IsUnpacked())
        InstallHooks();
    else if (const HANDLE thread = CreateThread(nullptr, 0, InstallWhenUnpacked, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
