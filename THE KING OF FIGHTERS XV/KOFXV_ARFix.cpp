#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

constexpr float originalAspect = 16.0f / 9.0f;

bool IsSixteenByNineDesign(float width, float height)
{
    constexpr float minDesignHeight = 720.0f;
    constexpr float aspectTolerance = 0.01f;
    return height >= minDesignHeight && std::abs(width / height - originalAspect) < aspectTolerance;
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
    std::atomic<bool> interfaceCentered = true;
    std::atomic<bool> movieFillsScreen = true;
    Size customResolution;
    FILETIME loadedWriteTime{};

    float ReadFloat(const wchar_t* section, const wchar_t* key, const wchar_t* fallback)
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(section, key, fallback, text, static_cast<DWORD>(std::size(text)), file.c_str());
        return std::wcstof(text, nullptr);
    }

    float ReadMultiplier()
    {
        const float multiplier = ReadFloat(L"FOV", L"Multiplier", L"1.0");
        if (multiplier >= minMultiplier && multiplier <= maxMultiplier)
            return multiplier;
        SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minMultiplier, maxMultiplier);
        return 1.0f;
    }

    FILETIME WriteTime()
    {
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attributes))
            return {};
        return attributes.ftLastWriteTime;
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

    void Read()
    {
        fovMultiplier = ReadMultiplier();
        interfaceCentered = GetPrivateProfileIntW(L"HUD", L"Center", 1, file.c_str()) != 0;
        movieFillsScreen = GetPrivateProfileIntW(L"Movie", L"Fill", 1, file.c_str()) != 0;
        customResolution = ReadResolution();
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), FOV multiplier {:.2f}, interface centered {}, movie fills screen {}.",
                    customResolution.width, customResolution.height, fovMultiplier.load(), interfaceCentered.load(),
                    movieFillsScreen.load());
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
    Bytes code;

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
    };

    bool Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const IMAGE_SECTION_HEADER& text = *IMAGE_FIRST_SECTION(nt);
        image = { base, nt->OptionalHeader.SizeOfImage };
        code = { base + text.VirtualAddress, text.Misc.VirtualSize };
        return (text.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
    }

    bool Contains(Bytes area, const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= area.data() && byte + size <= area.data() + area.size();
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
        constexpr std::uint8_t chainedInfo = 4;
        constexpr int maxChain = 8;
        DWORD64 base = 0;
        auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
        for (int depth = 0; entry && depth < maxChain; ++depth)
        {
            const auto unwind = image.data() + entry->UnwindData;
            const std::uint8_t flags = unwind[0] >> 3;
            if ((flags & chainedInfo) == 0)
                return image.data() + entry->BeginAddress;
            const std::size_t codes = (unwind[2] + 1) & ~1;
            entry = reinterpret_cast<PRUNTIME_FUNCTION>(unwind + 4 + codes * sizeof(std::uint16_t));
        }
        return nullptr;
    }

    std::uint8_t* FindFunction(const char* name, const Pattern& nearStart, std::initializer_list<Pattern> contents)
    {
        constexpr std::size_t maxStartDistance = 0x60;
        constexpr std::size_t searchedLength = 0x500;
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : nearStart.FindAll(code))
        {
            const Bytes function = FunctionAt(match);
            std::uint8_t* const start = function.empty() ? match : function.data();
            if (match - start > maxStartDistance || !Contains(code, start, searchedLength))
                continue;
            const Bytes body{ start, searchedLength };
            const auto isInBody = [&](const Pattern& wanted) { return !wanted.FindAll(body).empty(); };
            if (std::ranges::all_of(contents, isInBody))
                functions.insert(start);
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("{}: {} candidates.", name, functions.size());
            return nullptr;
        }
        SPDLOG_INFO("{} at game+0x{:X}.", name, *functions.begin() - image.data());
        return *functions.begin();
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

    std::vector<std::uint8_t*> FindCallers(const void* target)
    {
        std::vector<std::uint8_t*> callers;
        for (std::uint8_t* const call : Pattern("E8 ? ? ? ?").FindAll(code))
            if (RipRelativeTarget(call + 1) == target)
                callers.push_back(call);
        return callers;
    }

    template <typename Replacement>
    bool Hook(SafetyHookInline& hook, std::uint8_t* function, Replacement replacement)
    {
        if (function)
            hook = safetyhook::create_inline(function, replacement, SafetyHookInline::StartDisabled);
        return hook && hook.enable();
    }
}

namespace Native
{
    std::vector<std::uint8_t*> FindPointers(const void* target)
    {
        const auto wanted = reinterpret_cast<std::uintptr_t>(target);
        const std::span<std::uintptr_t> slots{ reinterpret_cast<std::uintptr_t*>(Game::image.data()),
                                               Game::image.size() / sizeof(std::uintptr_t) };
        std::vector<std::uint8_t*> found;
        for (std::uintptr_t& slot : slots)
            if (slot == wanted)
                found.push_back(reinterpret_cast<std::uint8_t*>(&slot));
        return found;
    }

    std::vector<std::uint8_t*> FindEntries(std::string_view name)
    {
        std::string text(1, '\0');
        text.append(name);
        text.push_back('\0');
        const auto byText = [](std::uint8_t actual, char wanted) { return actual == static_cast<std::uint8_t>(wanted); };
        const Game::Pattern functionConstructor("48 83 EC 28 48 8B 05 ? ? ? ? 48 85 C0");
        std::vector<std::uint8_t*> entries;
        for (auto from = Game::image.begin();; ++from)
        {
            from = std::search(from, Game::image.end(), text.begin(), text.end(), byText);
            if (from == Game::image.end())
                return entries;
            for (std::uint8_t* const entry : FindPointers(&*from + 1))
            {
                std::uint8_t* const function = Field<std::uint8_t*>(entry, sizeof(void*));
                if (Game::Contains(Game::code, function, functionConstructor.bytes.size()) &&
                    functionConstructor.FindAll({ function, functionConstructor.bytes.size() }).empty())
                    entries.push_back(entry);
            }
        }
    }

    std::uint8_t* FindThunk(std::string_view name, std::string_view sameClassName)
    {
        constexpr std::ptrdiff_t tableReach = 0x800;
        const auto siblings = FindEntries(sameClassName);
        std::set<std::uint8_t*> thunks;
        for (std::uint8_t* const entry : FindEntries(name))
        {
            const auto isNear = [&](std::uint8_t* sibling) { return std::abs(sibling - entry) < tableReach; };
            if (std::ranges::any_of(siblings, isNear))
                thunks.insert(Field<std::uint8_t*>(entry, sizeof(void*)));
        }
        if (thunks.size() != 1)
        {
            SPDLOG_ERROR("{} (with {}): {} candidates.", name, sameClassName, thunks.size());
            return nullptr;
        }
        return *thunks.begin();
    }

    std::uint8_t* CalledFunction(std::uint8_t* from, const Game::Pattern& call, std::size_t callOffset)
    {
        if (!from)
            return nullptr;
        const Game::Bytes function = Game::FunctionAt(from);
        if (function.empty())
            return nullptr;
        const Game::Bytes rest{ from, static_cast<std::size_t>(function.data() + function.size() - from) };
        const auto calls = call.FindAll(rest);
        if (calls.size() != 1)
            return nullptr;
        std::uint8_t* const target = Game::RipRelativeTarget(calls.front() + callOffset + 1);
        return Game::Contains(Game::code, target, 1) ? target : nullptr;
    }

    std::uint8_t* Implementation(std::uint8_t* thunk)
    {
        return CalledFunction(thunk, "48 8B CF E8 ? ? ? ? 48 8B 5C 24", 3);
    }
}

namespace Resolution
{
    using SetFunction = void (*)(void* variable, const wchar_t* value, std::uint32_t setBy);

    enum WindowMode : int
    {
        windowedFullscreen = 1,
        windowed = 2,
    };

    constexpr std::uint32_t setByConsole = 0x09000000;
    constexpr ULONGLONG checkIntervalMilliseconds = 2000;
    constexpr int maxFailedAttempts = 10;

    void** setResVariable = nullptr;
    SafetyHookInline requestHook;
    Size screen;

    void FindVariable()
    {
        const Game::Pattern storeVariable("48 89 05 ? ? ? ?");
        constexpr std::size_t loadLength = 7;
        constexpr std::size_t searchedLength = 0x30;
        for (std::uint8_t* const load : Game::TextLoads(L"r.SetRes"))
        {
            const auto stores = storeVariable.FindAll({ load + loadLength, searchedLength });
            if (!stores.empty())
                setResVariable = reinterpret_cast<void**>(Game::RipRelativeTarget(stores.front() + 3));
            break;
        }
        if (!setResVariable)
            SPDLOG_ERROR("r.SetRes not found; the game keeps its own resolution.");
    }

    SetFunction FindSetFunction(void* variable)
    {
        const Game::Pattern releaseBody("48 85 C9 74 ? 48 8B 01 BA 01 00 00 00");
        constexpr std::size_t searchedSlots = 21;
        const auto virtualTable = Field<std::uint8_t**>(variable, 0);
        if (!Game::Contains(Game::image, virtualTable, (searchedSlots + 1) * sizeof(void*)))
            return nullptr;
        for (std::size_t slot = 0; slot < searchedSlots; ++slot)
        {
            const Game::Bytes method{ virtualTable[slot], releaseBody.bytes.size() };
            if (Game::Contains(Game::code, method.data(), method.size()) && !releaseBody.FindAll(method).empty())
                return reinterpret_cast<SetFunction>(virtualTable[slot + 1]);
        }
        return nullptr;
    }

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

    Size Current()
    {
        if (Settings::customResolution.IsValid())
            return Wanted();
        return screen.IsValid() ? screen : Desktop();
    }

    WindowMode ModeFor(Size size)
    {
        return size == Desktop() ? windowedFullscreen : windowed;
    }

    void Set(Size size)
    {
        void* const variable = setResVariable ? *setResVariable : nullptr;
        const SetFunction set = variable ? FindSetFunction(variable) : nullptr;
        if (!set)
            return;
        const wchar_t* const mode = ModeFor(size) == windowedFullscreen ? L"wf" : L"w";
        const std::wstring value = std::to_wstring(size.width) + L"x" + std::to_wstring(size.height) + mode;
        set(variable, value.c_str(), setByConsole);
        SPDLOG_INFO("Resolution {}x{} -> {}x{}.", screen.width, screen.height, size.width, size.height);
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
            Set(wanted);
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
        const Game::Pattern windowModeSwitch("45 85 C0 74 ? 41 83 E8 01 74");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const load : Game::TextLoads(L"%dx%d%s"))
        {
            const Game::Bytes function = Game::FunctionAt(load);
            if (!function.empty() && !windowModeSwitch.FindAll(function).empty())
                functions.insert(function.data());
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("RequestResolutionChange: {} candidates.", functions.size());
            return nullptr;
        }
        SPDLOG_INFO("RequestResolutionChange at game+0x{:X}.", *functions.begin() - Game::image.data());
        return *functions.begin();
    }

    bool HookRequests()
    {
        return Game::Hook(requestHook, FindRequestFunction(), OnRequestChange);
    }
}

namespace Names
{
    using Constructor = void* (*)(std::uint64_t* name, const wchar_t* text, int findType);

    constexpr int addName = 1;
    constexpr std::size_t objectClass = 0x10;
    constexpr std::size_t objectName = 0x18;

    Constructor construct = nullptr;

    bool Find()
    {
        const Game::Pattern staticName("41 B8 01 00 00 00 48 8D 15 ? ? ? ? 48 8D 0D ? ? ? ? E9 ? ? ? ?");
        constexpr std::size_t textDisplacement = 9;
        constexpr std::size_t jumpDisplacement = 21;
        constexpr int minVotes = 100;
        std::map<std::uint8_t*, int> votes;
        for (std::uint8_t* const site : staticName.FindAll(Game::code))
        {
            const auto text = reinterpret_cast<const wchar_t*>(Game::RipRelativeTarget(site + textDisplacement));
            const bool isWide = Game::Contains(Game::image, text, 2 * sizeof(wchar_t)) && text[0] > 0 && text[0] < 0x80 &&
                                text[1] < 0x80;
            if (isWide)
                ++votes[Game::RipRelativeTarget(site + jumpDisplacement)];
        }
        const auto best = std::ranges::max_element(votes, {}, [](const auto& vote) { return vote.second; });
        if (best == votes.end() || best->second < minVotes || !Game::Contains(Game::code, best->first, 1))
        {
            SPDLOG_ERROR("FName constructor not found.");
            return false;
        }
        construct = reinterpret_cast<Constructor>(best->first);
        return true;
    }

    std::uint32_t Make(const wchar_t* text)
    {
        std::uint64_t name = 0;
        construct(&name, text, addName);
        return static_cast<std::uint32_t>(name);
    }

    std::uint32_t ClassOf(void* object)
    {
        void* const objectClassPointer = object ? Field<void*>(object, objectClass) : nullptr;
        return objectClassPointer ? Field<std::uint32_t>(objectClassPointer, objectName) : 0;
    }
}

namespace ProjectionBlend
{
    SafetyHookInline hook;
    std::uint32_t blendName = 0;

    bool IsSixteenByNine(Size screen)
    {
        constexpr float aspectTolerance = 0.01f;
        return std::abs(screen.Aspect() - originalAspect) < aspectTolerance;
    }

    void OnSetScalar(void* material, const std::uint32_t* parameter, float value)
    {
        const Size screen = Resolution::Current();
        if (parameter && *parameter == blendName && screen.IsValid() && !IsSixteenByNine(screen))
            value = 0.0f;
        hook.call<void>(material, parameter, value);
    }

    std::uint8_t* FindScalarSetter()
    {
        constexpr std::size_t searchedLength = 0x40;
        std::set<std::uint8_t*> setters;
        for (std::uint8_t* const load : Game::TextLoads(L"BlendProjRatio"))
        {
            const auto calls = Game::Pattern("E8 ? ? ? ?").FindAll({ load, searchedLength });
            if (calls.size() >= 2)
                setters.insert(Game::RipRelativeTarget(calls[1] + 1));
        }
        std::uint8_t* const byInfo =
            setters.size() == 1 ? Native::CalledFunction(*setters.begin(), "E8 ? ? ? ?", 0) : nullptr;
        if (!byInfo)
        {
            SPDLOG_ERROR("Material SetScalarParameterValue: {} candidates.", setters.size());
            return nullptr;
        }
        SPDLOG_INFO("Material SetScalarParameterValue at game+0x{:X}.", byInfo - Game::image.data());
        return byInfo;
    }

    bool Install()
    {
        blendName = Names::Make(L"BlendProjRatio");
        return Game::Hook(hook, FindScalarSetter(), OnSetScalar);
    }
}

namespace Camera
{
    constexpr std::size_t viewFov = 0x18;
    constexpr std::size_t viewAspect = 0x2C;
    constexpr std::size_t viewFlags = 0x30;
    constexpr std::uint8_t constrainAspectRatio = 1;
    constexpr std::size_t dataViewRect = 0x90;
    constexpr std::uint8_t maintainXFov = 1;
    constexpr float maxFov = 170.0f;

    SafetyHookInline hook;

    float HorPlusFov(float fov, float cameraAspect, Size screen)
    {
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float widening = (std::max)(1.0f, screen.Aspect() / cameraAspect);
        return std::atan(std::tan(fov * halfRadians) * widening) / halfRadians;
    }

    void OnCalculateProjection(void* view, std::uint8_t, void* viewport, void* data)
    {
        const RECT rect = Field<RECT>(data, dataViewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());

        auto& fov = Field<float>(view, viewFov);
        auto& flags = Field<std::uint8_t>(view, viewFlags);
        const float gameFov = fov;
        const std::uint8_t gameFlags = flags;

        const bool isConstrained = (flags & constrainAspectRatio) != 0;
        const float cameraAspect = isConstrained ? Field<float>(view, viewAspect) : originalAspect;
        if (screen.IsValid() && cameraAspect > 0.1f && cameraAspect < 10.0f)
            fov = HorPlusFov((std::min)(gameFov * Settings::fovMultiplier, maxFov), cameraAspect, screen);
        flags &= ~constrainAspectRatio;
        hook.call<void>(view, maintainXFov, viewport, data);
        fov = gameFov;
        flags = gameFlags;
    }

    bool Install()
    {
        const auto function = Game::FindFunction("CalculateProjectionMatrixGivenView", "F6 41 30 01",
                                                 { "F3 0F 10 ? 2C", "F3 0F 10 ? 18 F3 0F 5F", "80 ? 34 01" });
        return Game::Hook(hook, function, OnCalculateProjection);
    }
}

namespace Interface
{
    struct SizeBoxLayout
    {
        std::uint32_t flags = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };

    constexpr std::uint8_t widthIsSet = 1;
    constexpr std::uint8_t heightIsSet = 2;

    constexpr std::size_t objectOuter = 0x20;

    constexpr const wchar_t* battleHudClasses[] = { L"WBP_BattleFrontHUD_C", L"WBP_90_Top_C", L"WBP_90_Hud_Middle_C",
                                                    L"WBP_90_Hud_Bottom_C", L"WBP_90_key_C", L"WBP_90_you_C" };

    SizeBoxLayout layout;
    std::uint32_t rootWidgetClass = 0;
    std::uint32_t titleClass = 0;
    std::vector<std::uint32_t> battleHud;
    SafetyHookInline syncHook;

    std::optional<SizeBoxLayout> ReadSetter(std::uint8_t* impl, std::uint8_t bit)
    {
        const Game::Pattern setter{ 0x80, 0x89, -1, -1, -1, -1, bit, 0xF3, 0x0F, 0x11, 0x89 };
        constexpr std::size_t searchedLength = 0x10;
        const auto found = impl ? setter.FindAll({ impl, searchedLength }) : std::vector<std::uint8_t*>{};
        if (found.size() != 1)
            return std::nullopt;
        return SizeBoxLayout{ Field<std::uint32_t>(found.front(), 2), Field<std::uint32_t>(found.front(), 11), 0 };
    }

    std::uint8_t* FindSynchronize(std::uint8_t* widthImpl)
    {
        std::uint8_t* const slateSetter = Native::CalledFunction(widthImpl, "C6 44 24 ? 01 E8 ? ? ? ?", 5);
        if (!slateSetter)
            return nullptr;
        const std::uint32_t width = layout.width;
        const Game::Pattern readWidth{ 0xF3, 0x0F, 0x10, -1, static_cast<int>(width & 0xFF),
                                       static_cast<int>((width >> 8) & 0xFF), static_cast<int>((width >> 16) & 0xFF),
                                       static_cast<int>(width >> 24) };
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const call : Game::FindCallers(slateSetter))
        {
            const Game::Bytes function = Game::FunctionAt(call);
            if (!function.empty() && function.data() != widthImpl && !readWidth.FindAll(function).empty())
                functions.insert(function.data());
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("SizeBox SynchronizeProperties: {} candidates.", functions.size());
            return nullptr;
        }
        return *functions.begin();
    }

    void* Owner(void* sizeBox)
    {
        void* const widgetTree = Field<void*>(sizeBox, objectOuter);
        return widgetTree ? Field<void*>(widgetTree, objectOuter) : nullptr;
    }

    bool SpreadsToScreen(std::uint32_t owner)
    {
        return !Settings::interfaceCentered &&
               (owner == rootWidgetClass || std::ranges::find(battleHud, owner) != battleHud.end());
    }

    float CanvasAspect(std::uint32_t owner)
    {
        const float screen = Resolution::Current().Aspect();
        if (owner == titleClass)
            return originalAspect;
        return screen > originalAspect && !SpreadsToScreen(owner) ? originalAspect : screen;
    }

    struct Alignment
    {
        std::uint8_t horizontal = 0;
        std::uint8_t vertical = 0;
    };

    constexpr std::uint8_t alignFill = 0;
    constexpr std::uint8_t alignCenter = 2;
    constexpr std::size_t widgetSlot = 0x28;
    constexpr std::size_t slotParent = 0x28;
    constexpr std::size_t overlaySlotAlignment = 0x50;
    constexpr std::size_t scaleBoxSlotAlignment = 0x48;

    std::uint32_t overlaySlotClass = 0;
    std::uint32_t scaleBoxSlotClass = 0;
    std::map<Alignment*, Alignment> gameAlignments;

    void Align(Alignment* alignment, Alignment wanted, bool apply)
    {
        const auto saved = gameAlignments.try_emplace(alignment, *alignment).first;
        *alignment = apply ? wanted : saved->second;
    }

    void CenterRoot(std::uint8_t* sizeBox)
    {
        void* const scaleBoxSlot = Field<void*>(sizeBox, widgetSlot);
        if (!scaleBoxSlot || Names::ClassOf(scaleBoxSlot) != scaleBoxSlotClass)
            return;
        void* const scaleBox = Field<void*>(scaleBoxSlot, slotParent);
        void* const overlaySlot = scaleBox ? Field<void*>(scaleBox, widgetSlot) : nullptr;
        if (!overlaySlot || Names::ClassOf(overlaySlot) != overlaySlotClass)
            return;
        const bool apply = Settings::interfaceCentered && Resolution::Current().Aspect() > originalAspect;
        Align(&Field<Alignment>(overlaySlot, overlaySlotAlignment), { alignFill, alignFill }, apply);
        Align(&Field<Alignment>(scaleBoxSlot, scaleBoxSlotAlignment), { alignCenter, alignCenter }, apply);
    }

    void FillOverlay(void* widget)
    {
        void* const overlaySlot = Field<void*>(widget, widgetSlot);
        if (overlaySlot && Names::ClassOf(overlaySlot) == overlaySlotClass)
            Align(&Field<Alignment>(overlaySlot, overlaySlotAlignment), { alignFill, alignFill }, true);
    }

    void OnSynchronize(std::uint8_t* sizeBox)
    {
        constexpr std::uint8_t bothSet = widthIsSet | heightIsSet;
        auto& width = Field<float>(sizeBox, layout.width);
        auto& height = Field<float>(sizeBox, layout.height);
        const float designWidth = width;
        const float designHeight = height;
        const bool isDesign = (Field<std::uint8_t>(sizeBox, layout.flags) & bothSet) == bothSet &&
                              IsSixteenByNineDesign(designWidth, designHeight);
        if (isDesign)
        {
            void* const ownerWidget = Owner(sizeBox);
            const std::uint32_t owner = Names::ClassOf(ownerWidget);
            if (owner == rootWidgetClass)
                CenterRoot(sizeBox);
            if (owner == titleClass)
                FillOverlay(ownerWidget);
            const float aspect = CanvasAspect(owner);
            if (aspect < originalAspect)
                height = designWidth / aspect;
            else
                width = designHeight * aspect;
        }
        syncHook.call<void>(sizeBox);
        width = designWidth;
        height = designHeight;
    }

    bool Install()
    {
        std::uint8_t* const widthImpl =
            Native::Implementation(Native::FindThunk("SetWidthOverride", "SetMinAspectRatio"));
        std::uint8_t* const heightImpl =
            Native::Implementation(Native::FindThunk("SetHeightOverride", "SetMinAspectRatio"));
        const auto width = ReadSetter(widthImpl, widthIsSet);
        const auto height = ReadSetter(heightImpl, heightIsSet);
        if (!width || !height || width->flags != height->flags)
        {
            SPDLOG_ERROR("SizeBox override fields not found.");
            return false;
        }
        layout = { width->flags, width->width, height->width };
        rootWidgetClass = Names::Make(L"WBP_MainViewportWidget_C");
        titleClass = Names::Make(L"WBP_00_01_Title_C");
        overlaySlotClass = Names::Make(L"OverlaySlot");
        scaleBoxSlotClass = Names::Make(L"ScaleBoxSlot");
        for (const wchar_t* name : battleHudClasses)
            battleHud.push_back(Names::Make(name));
        SPDLOG_INFO("SizeBox overrides at +0x{:X}/+0x{:X}, flags +0x{:X}.", layout.width, layout.height, layout.flags);
        std::uint8_t* const synchronize = FindSynchronize(widthImpl);
        if (synchronize)
            SPDLOG_INFO("SizeBox SynchronizeProperties at game+0x{:X}.", synchronize - Game::image.data());
        return Game::Hook(syncHook, synchronize, OnSynchronize);
    }
}

namespace Slots
{
    struct Rect
    {
        float left = 0.0f;
        float top = 0.0f;
        float right = 0.0f;
        float bottom = 0.0f;
    };

    struct Layout
    {
        Rect offsets;
        Rect anchors;
        float alignmentX = 0.0f;
        float alignmentY = 0.0f;
    };


    constexpr std::size_t slotContent = 0x30;
    constexpr float designWidth = 2560.0f;

    std::size_t layoutOffset = 0;
    std::uint32_t movieClass = 0;
    SafetyHookInline syncHook;

    bool FillsParent(const Layout& layout)
    {
        const Rect& a = layout.anchors;
        const Rect& o = layout.offsets;
        return a.left == 0.0f && a.top == 0.0f && a.right == 1.0f && a.bottom == 1.0f && o.left == 0.0f &&
               o.top == 0.0f && o.right == 0.0f && o.bottom == 0.0f;
    }

    bool IsMovie(std::uint8_t* slot, const Layout& layout)
    {
        return Resolution::Current().Aspect() < originalAspect && FillsParent(layout) &&
               Names::ClassOf(Field<void*>(slot, slotContent)) == movieClass;
    }

    bool IsTopLeftDesignBlock(const Layout& layout)
    {
        const Rect& a = layout.anchors;
        const Rect& o = layout.offsets;
        const bool topLeft = a.left == 0.0f && a.top == 0.0f && a.right == 0.0f && a.bottom == 0.0f &&
                             layout.alignmentX == 0.0f && layout.alignmentY == 0.0f;
        return topLeft && o.left == 0.0f && o.top == 0.0f && IsSixteenByNineDesign(o.right, o.bottom);
    }

    void OnSynchronize(std::uint8_t* slot)
    {
        auto& layout = Field<Layout>(slot, layoutOffset);
        const Layout gameLayout = layout;
        if (IsTopLeftDesignBlock(gameLayout))
        {
            layout.anchors = { 0.5f, 0.5f, 0.5f, 0.5f };
            layout.alignmentX = 0.5f;
            layout.alignmentY = 0.5f;
        }
        else if (IsMovie(slot, gameLayout))
        {
            const float height = Settings::movieFillsScreen ? designWidth / Resolution::Current().Aspect()
                                                            : designWidth / originalAspect;
            layout.offsets = { 0.0f, 0.0f, height * originalAspect, height };
            layout.anchors = { 0.5f, 0.5f, 0.5f, 0.5f };
            layout.alignmentX = 0.5f;
            layout.alignmentY = 0.5f;
        }
        syncHook.call<void>(slot);
        layout = gameLayout;
    }

    std::uint8_t* FindSynchronize()
    {
        std::uint8_t* const setOffsets = Native::Implementation(Native::FindThunk("SetOffsets", "SetZOrder"));
        const auto copy = setOffsets ? Game::Pattern("0F 10 02 0F 11 41 ?").FindAll({ setOffsets, 0x10 })
                                     : std::vector<std::uint8_t*>{};
        if (copy.size() != 1)
        {
            SPDLOG_ERROR("CanvasPanelSlot SetOffsets not found.");
            return nullptr;
        }
        layoutOffset = copy.front()[6];
        const int anchors = static_cast<int>(layoutOffset + offsetof(Layout, anchors));
        const int alignment = static_cast<int>(layoutOffset + offsetof(Layout, alignmentX));
        const Game::Pattern copyAnchors{ 0x0F, 0x10, -1, anchors, 0x48, 0x8D, -1, anchors };
        const Game::Pattern readAlignment{ 0xF3, 0x0F, 0x10, -1, alignment };
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : copyAnchors.FindAll(Game::code))
        {
            std::uint8_t* const start = Game::FunctionStart(match);
            if (start && !readAlignment.FindAll(Game::FunctionAt(match)).empty())
                functions.insert(start);
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("CanvasPanelSlot SynchronizeProperties: {} candidates.", functions.size());
            return nullptr;
        }
        SPDLOG_INFO("CanvasPanelSlot layout +0x{:X}, SynchronizeProperties at game+0x{:X}.", layoutOffset,
                    *functions.begin() - Game::image.data());
        return *functions.begin();
    }

    bool Install()
    {
        movieClass = Names::Make(L"WBP_Movie_C");
        return Game::Hook(syncHook, FindSynchronize(), OnSynchronize);
    }
}

DWORD WINAPI Setup(void*)
{
    const bool loaded = Game::Load();
    if (loaded)
        Resolution::FindVariable();
    const bool requestsHooked = loaded && Resolution::HookRequests();
    const bool cameraHooked = loaded && Camera::Install();
    const bool namesFound = loaded && Names::Find();
    const bool blendHooked = namesFound && ProjectionBlend::Install();
    const bool interfaceHooked = namesFound && Interface::Install() && Slots::Install();
    if (!requestsHooked || !cameraHooked || !blendHooked || !interfaceHooked)
    {
        SPDLOG_ERROR("Unsupported game version (resolution {}, camera {}, blend {}, interface {}).", requestsHooked,
                     cameraHooked, blendHooked, interfaceHooked);
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
    return 0;
}

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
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
