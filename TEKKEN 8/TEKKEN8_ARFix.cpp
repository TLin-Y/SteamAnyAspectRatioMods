#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <initializer_list>
#include <mutex>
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
constexpr wchar_t gameExecutable[] = L"Polaris-Win64-Shipping.exe";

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

    std::filesystem::path file;
    std::atomic<float> fovMultiplier = 1.0f;
    std::atomic<bool> topHud = true;
    Size customResolution;
    FILETIME loadedWriteTime{};

    float ReadMultiplier()
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"FOV", L"Multiplier", L"1.0", text, static_cast<DWORD>(std::size(text)), file.c_str());
        const float multiplier = std::wcstof(text, nullptr);
        if (multiplier >= minMultiplier && multiplier <= maxMultiplier)
            return multiplier;
        SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minMultiplier, maxMultiplier);
        return 1.0f;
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
        customResolution = ReadResolution();
        topHud = GetPrivateProfileIntW(L"HUD", L"Top", 1, file.c_str()) != 0;
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), FOV multiplier {:.2f}, HUD at top {}.", customResolution.width,
                    customResolution.height, fovMultiplier.load(), topHud.load());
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

        Pattern(std::initializer_list<int> values) : bytes(values) {}

        Pattern(const void* value, std::size_t size)
        {
            const auto first = static_cast<const std::uint8_t*>(value);
            bytes.assign(first, first + size);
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

    std::vector<std::uint8_t*> TextLoads(std::wstring_view text)
    {
        const Pattern loadText("48 8D 15 ? ? ? ?");
        const std::size_t textBytes = (text.size() + 1) * sizeof(wchar_t);
        std::vector<std::uint8_t*> loads;
        for (std::uint8_t* const load : loadText.FindAll(code))
        {
            const auto target = reinterpret_cast<const wchar_t*>(RipRelativeTarget(load + 3));
            if (Contains(image, target, textBytes) && std::wstring_view(target, text.size()) == text &&
                target[text.size()] == L'\0')
                loads.push_back(load);
        }
        return loads;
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
        if (!Settings::customResolution.IsValid() || GetTickCount64() < nextCheck)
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
        for (std::uint8_t* const load : Game::TextLoads(L"%dx%d%s"))
        {
            const Game::Bytes function = Game::FunctionAt(load);
            if (!function.empty() && (shortModeSwitch.IsIn(function) || longModeSwitch.IsIn(function)))
                functions.insert(function.data());
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("RequestResolutionChange: {} candidates.", functions.size());
            return nullptr;
        }
        SPDLOG_INFO("RequestResolutionChange at game+0x{:X}.", Game::Offset(*functions.begin()));
        return *functions.begin();
    }

    bool Install()
    {
        return Game::Hook(requestHook, FindRequestFunction(), OnRequestChange);
    }
}

namespace Camera
{
    struct PropertyFormat
    {
        std::size_t offsetField;
        std::size_t bitSetterField;
    };

    constexpr PropertyFormat propertyFormats[] = { { 0x38, 0x48 }, { 0x32, 0x38 } };

    struct ReflectedProperty
    {
        std::uint8_t* entry;
        PropertyFormat format;

        bool IsNamed(std::string_view name) const
        {
            const auto text = Field<const char*>(entry, 0);
            return Game::Contains(Game::image, text, name.size() + 1) && name == std::string_view(text);
        }

        std::size_t Offset() const { return Field<std::uint16_t>(entry, format.offsetField); }
        std::uint8_t* BitSetter() const { return Field<std::uint8_t*>(entry, format.bitSetterField); }
    };

    struct Layout
    {
        std::size_t fov = 0;
        std::size_t aspect = 0;
        std::size_t flags = 0;
        std::uint8_t constrainAspectBit = 0;

        bool IsSupported() const { return fov && aspect > fov && flags > aspect && constrainAspectBit; }
    };

    Layout layout;
    SafetyHookInline hook;

    void Read(ReflectedProperty property, Layout& found)
    {
        const Game::Pattern setBit("83 49 ? ? C3");
        const std::uint8_t* const setter = property.BitSetter();
        if (property.IsNamed("FOV"))
            found.fov = property.Offset();
        else if (property.IsNamed("AspectRatio"))
            found.aspect = property.Offset();
        else if (property.IsNamed("bConstrainAspectRatio") && Game::IsCode(setter, setBit.bytes.size()) &&
                 setBit.IsIn({ const_cast<std::uint8_t*>(setter), setBit.bytes.size() }))
        {
            found.flags = setter[2];
            found.constrainAspectBit = setter[3];
        }
    }

    Layout FindLayout()
    {
        constexpr std::string_view lastProperty("\0OffCenterProjectionOffset\0", 27);
        constexpr std::size_t tableLength = 0x800;
        const Game::Pattern lastName(lastProperty.data(), lastProperty.size());
        for (const PropertyFormat format : propertyFormats)
        {
            Layout found;
            for (std::uint8_t* const match : lastName.FindAll(Game::data))
            {
                const std::uint8_t* const name = match + 1;
                for (std::uint8_t* const last : Game::Pattern(&name, sizeof(name)).FindAll(Game::data))
                    for (std::uint8_t* entry = last - tableLength; entry < last; entry += sizeof(void*))
                        Read({ entry, format }, found);
            }
            if (found.IsSupported())
                return found;
        }
        return {};
    }

    std::set<std::uint8_t*> FindProjectionFunctions()
    {
        constexpr std::size_t maxStartDistance = 0x100;
        constexpr std::size_t searchedLength = 0x500;
        const Game::Pattern testConstrainAspect{ 0xF6, Game::Pattern::anyByte, static_cast<int>(layout.flags),
                                                 layout.constrainAspectBit };
        const Game::Pattern loadAndLimitFov{ 0xF3, 0x0F, 0x10, Game::Pattern::anyByte, static_cast<int>(layout.fov),
                                             0xF3, 0x0F, 0x5F };
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const test : testConstrainAspect.FindAll(Game::code))
        {
            std::uint8_t* const start = Game::FunctionStart(test);
            if (!start || start > test || test - start > maxStartDistance || !Game::IsCode(start, searchedLength))
                continue;
            if (loadAndLimitFov.IsIn({ start, searchedLength }))
                functions.insert(start);
        }
        return functions;
    }

    float HorPlusFov(float fov, float cameraAspect, float screenAspect)
    {
        constexpr float maxFov = 170.0f;
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float scaled = (std::min)(fov * Settings::fovMultiplier, maxFov);
        const float widening = (std::max)(1.0f, screenAspect / cameraAspect);
        return std::atan(std::tan(scaled * halfRadians) * widening) / halfRadians;
    }

    void OnCalculateProjection(void* view, std::uint8_t axisConstraint, void* rectangle, void* data)
    {
        constexpr std::uint8_t maintainXFov = 1;
        constexpr std::size_t dataViewRect = 0x120;
        const RECT rect = Field<RECT>(data, dataViewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());
        if (!screen.IsValid())
            return hook.call<void>(view, axisConstraint, rectangle, data);

        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<std::uint8_t>(view, layout.flags);
        const bool isConstrained = (flags & layout.constrainAspectBit) != 0;
        const float cameraAspect = isConstrained ? Field<float>(view, layout.aspect) : originalAspect;
        if (cameraAspect < 0.1f || cameraAspect > 10.0f)
            return hook.call<void>(view, axisConstraint, rectangle, data);

        const Temporary newFov(fov, HorPlusFov(fov, cameraAspect, screen.Aspect()));
        const Temporary newFlags(flags, static_cast<std::uint8_t>(flags & ~layout.constrainAspectBit));
        hook.call<void>(view, maintainXFov, rectangle, data);
    }

    std::uint8_t* FindProjectionFunction()
    {
        layout = FindLayout();
        const auto functions = layout.IsSupported() ? FindProjectionFunctions() : std::set<std::uint8_t*>{};
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("Camera FOV +0x{:X}, aspect +0x{:X}, flags +0x{:X}; {} projection candidate(s).", layout.fov,
                         layout.aspect, layout.flags, functions.size());
            return nullptr;
        }
        SPDLOG_INFO("Camera FOV +0x{:X}, aspect +0x{:X}, flags +0x{:X}; projection at game+0x{:X}.", layout.fov,
                    layout.aspect, layout.flags, Game::Offset(*functions.begin()));
        return *functions.begin();
    }

    bool Install()
    {
        return Game::Hook(hook, FindProjectionFunction(), OnCalculateProjection);
    }
}

namespace Names
{
    constexpr std::size_t blockAlignment = 0x10000;
    constexpr int lengthShift = 6;
    constexpr std::uint16_t wideFlag = 1;
    constexpr std::string_view firstName = "None";

    std::uint8_t* const* blocks = nullptr;

    bool IsReadable(const void* address, std::size_t size)
    {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(address, &region, sizeof(region)) || region.State != MEM_COMMIT ||
            (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
            return false;
        const auto end = static_cast<const std::uint8_t*>(region.BaseAddress) + region.RegionSize;
        return static_cast<const std::uint8_t*>(address) + size <= end;
    }

    bool FindPool()
    {
        for (const Game::Bytes section : Game::data)
            for (std::size_t at = 0; at + sizeof(void*) <= section.size(); at += sizeof(void*))
            {
                const auto block = Field<std::uint8_t*>(section.data(), at);
                const auto value = reinterpret_cast<std::uintptr_t>(block);
                if (!block || value % blockAlignment != 0 || !IsReadable(block, sizeof(std::uint16_t) + firstName.size()))
                    continue;
                const auto header = *reinterpret_cast<const std::uint16_t*>(block);
                const std::string_view text(reinterpret_cast<const char*>(block + sizeof(header)), firstName.size());
                if ((header & wideFlag) || (header >> lengthShift) != firstName.size() || text != firstName)
                    continue;
                blocks = reinterpret_cast<std::uint8_t* const*>(section.data() + at);
                return true;
            }
        return false;
    }

    std::string_view Of(const void* object)
    {
        constexpr std::size_t nameField = 0x18;
        const std::uint32_t index = Field<std::uint32_t>(const_cast<void*>(object), nameField);
        const std::uint8_t* const entry = blocks[index >> 16] + (index & 0xFFFF) * sizeof(std::uint16_t);
        const auto header = *reinterpret_cast<const std::uint16_t*>(entry);
        if (header & wideFlag)
            return {};
        return { reinterpret_cast<const char*>(entry + sizeof(header)), static_cast<std::size_t>(header >> lengthShift) };
    }

    std::string_view ClassOf(void* object)
    {
        constexpr std::size_t classField = 0x10;
        return Of(Field<void*>(object, classField));
    }
}

namespace Hud
{
    constexpr std::uint8_t alignTop = 1;
    constexpr std::size_t outerField = 0x20;
    constexpr std::size_t maxOuterDepth = 6;
    constexpr std::size_t maxHooks = 8;

    SafetyHookInline hooks[maxHooks];
    std::size_t verticalAlignmentFields[maxHooks];
    std::once_flag poolSearch;
    bool hasNames = false;

    bool IsBattleHud(std::string_view name)
    {
        constexpr std::string_view prefix = "WBP_UI_HUD_S", suffix = "_C";
        if (!name.starts_with(prefix) || !name.ends_with(suffix) || name.size() <= prefix.size() + suffix.size())
            return false;
        const std::string_view season = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
        return std::ranges::all_of(season, [](char c) { return c >= '0' && c <= '9'; });
    }

    bool IsBattleHudSlot(void* slot)
    {
        std::call_once(poolSearch, [] {
            hasNames = Names::FindPool();
            if (!hasNames)
                SPDLOG_ERROR("Name pool not found; the HUD stays centred.");
        });
        if (!hasNames || Names::ClassOf(slot) != "ScaleBoxSlot")
            return false;
        void* outer = slot;
        for (std::size_t depth = 0; depth < maxOuterDepth && outer; ++depth)
        {
            outer = Field<void*>(outer, outerField);
            if (outer && Names::ClassOf(outer).starts_with("WBP_"))
                return IsBattleHud(Names::ClassOf(outer));
        }
        return false;
    }

    template <std::size_t Index>
    void OnBuildSlot(void* slot, void* slate)
    {
        if (Settings::topHud && IsBattleHudSlot(slot))
            Field<std::uint8_t>(slot, verticalAlignmentFields[Index]) = alignTop;
        hooks[Index].call<void>(slot, slate);
    }

    template <std::size_t... Index>
    constexpr auto MakeDetours(std::index_sequence<Index...>)
    {
        return std::array{ &OnBuildSlot<Index>... };
    }

    constexpr auto detours = MakeDetours(std::make_index_sequence<maxHooks>{});

    std::vector<std::pair<std::uint8_t*, std::size_t>> FindBuildSlotFunctions()
    {
        constexpr std::size_t secondLoad = 12;
        const Game::Pattern alignmentPair("0F B6 ? ? ? 8B ? E8 ? ? ? ? 0F B6 ? ? ? 8B ? E8 ? ? ? ?");
        const Game::Pattern setVerticalAlignment("48 8D 81 ? ? ? ? 39 50 04 74 ? 89 50 04");
        const auto isByteLoad = [](const std::uint8_t* load) { return (load[2] & 0xF8) == 0x50 && (load[2] & 7) != 4; };
        std::vector<std::pair<std::uint8_t*, std::size_t>> found;
        for (std::uint8_t* const pair : alignmentPair.FindAll(Game::code))
        {
            std::uint8_t* const second = pair + secondLoad;
            std::uint8_t* const target = Game::RipRelativeTarget(second + 8);
            if (!isByteLoad(pair) || !isByteLoad(second) || pair[2] != second[2] || second[3] != pair[3] + 1 ||
                !Game::IsCode(target, setVerticalAlignment.bytes.size()) ||
                !setVerticalAlignment.IsIn({ target, setVerticalAlignment.bytes.size() }))
                continue;
            std::uint8_t* const start = Game::FunctionStart(pair);
            if (start && std::ranges::none_of(found, [&](const auto& item) { return item.first == start; }))
                found.emplace_back(start, second[3]);
        }
        return found;
    }

    bool Install()
    {
        const auto functions = FindBuildSlotFunctions();
        if (functions.empty() || functions.size() > maxHooks)
        {
            SPDLOG_ERROR("HUD: {} slot builder candidate(s); the HUD stays centred.", functions.size());
            return false;
        }
        for (std::size_t index = 0; index < functions.size(); ++index)
        {
            verticalAlignmentFields[index] = functions[index].second;
            if (!Game::Hook(hooks[index], functions[index].first, detours[index]))
                return false;
        }
        SPDLOG_INFO("HUD: {} slot builders hooked.", functions.size());
        return true;
    }
}

DWORD WINAPI Setup(void*)
{
    Game::Load();
    Hud::Install();
    const bool requestsHooked = Resolution::Install();
    const bool cameraHooked = Camera::Install();
    if (!requestsHooked || !cameraHooked)
    {
        SPDLOG_ERROR("Unsupported game version (resolution {}, camera {}).", requestsHooked, cameraHooked);
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
    return 0;
}

bool IsGameProcess()
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return _wcsicmp(std::filesystem::path(path).filename().c_str(), gameExecutable) == 0;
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
    Settings::Load(folder / (sFixName + ".ini"));
    if (const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
