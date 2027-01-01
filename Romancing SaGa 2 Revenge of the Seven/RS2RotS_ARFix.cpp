#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <numbers>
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
constexpr float gameWidestAspect = 2.38f;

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
    std::atomic<float> hudMaxAspect = 0.0f;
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

    float ReadHudAspect()
    {
        constexpr float narrowest = 1.0f;
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"HUD", L"MaxAspectRatio", L"2.38", text, static_cast<DWORD>(std::size(text)), file.c_str());
        const float aspect = std::wcstof(text, nullptr);
        if (aspect == 0.0f || aspect >= narrowest)
            return aspect;
        SPDLOG_WARN("HUD MaxAspectRatio must be 0 or at least {}; using {}.", narrowest, gameWidestAspect);
        return gameWidestAspect;
    }

    void Read()
    {
        fovMultiplier = ReadMultiplier();
        customResolution = ReadResolution();
        hudMaxAspect = ReadHudAspect();
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), FOV multiplier {:.2f}, HUD max aspect {:.2f} (0 = full width).",
                    customResolution.width, customResolution.height, fovMultiplier.load(), hudMaxAspect.load());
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

    bool IsReadable(const void* address, std::size_t size)
    {
        MEMORY_BASIC_INFORMATION memory{};
        if (!address || !VirtualQuery(address, &memory, sizeof(memory)) || memory.State != MEM_COMMIT ||
            (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0)
            return false;
        const auto end = static_cast<const std::uint8_t*>(memory.BaseAddress) + memory.RegionSize;
        return static_cast<const std::uint8_t*>(address) + size <= end;
    }

    std::uint8_t* RipRelativeTarget(std::uint8_t* displacement)
    {
        return displacement + sizeof(std::int32_t) + Field<std::int32_t>(displacement, 0);
    }

    std::uint8_t* FindFunction(const char* name, const Pattern& nearStart, std::initializer_list<Pattern> contents)
    {
        constexpr std::size_t maxStartDistance = 0x60;
        constexpr std::size_t searchedLength = 0x500;
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : nearStart.FindAll(code))
        {
            DWORD64 base = 0;
            const auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(match), &base, nullptr);
            std::uint8_t* const start = entry ? reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress) : match;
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
    using SetFunction = void (*)(void* variable, const wchar_t* value, std::uint32_t setBy);

    constexpr std::uint32_t setByConsole = 0x09000000;
    constexpr ULONGLONG checkIntervalMilliseconds = 2000;
    constexpr int maxFailedAttempts = 10;

    void** setResVariable = nullptr;
    Size screen;

    void FindVariable()
    {
        const Game::Pattern loadName("48 8D 15 ? ? ? ?");
        const Game::Pattern storeVariable("48 89 05 ? ? ? ?");
        constexpr std::size_t displacementOffset = 3;
        constexpr std::size_t searchedLength = 0x30;
        constexpr std::wstring_view name(L"r.SetRes\0", 9);
        constexpr std::size_t nameBytes = name.size() * sizeof(wchar_t);

        for (std::uint8_t* const load : loadName.FindAll(Game::code))
        {
            const void* const text = Game::RipRelativeTarget(load + displacementOffset);
            if (!Game::Contains(Game::image, text, nameBytes) || std::memcmp(text, name.data(), nameBytes) != 0)
                continue;
            const auto stores = storeVariable.FindAll({ load + loadName.bytes.size(), searchedLength });
            if (!stores.empty())
                setResVariable = reinterpret_cast<void**>(Game::RipRelativeTarget(stores.front() + displacementOffset));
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

    void Set(Size size)
    {
        void* const variable = setResVariable ? *setResVariable : nullptr;
        const SetFunction set = variable ? FindSetFunction(variable) : nullptr;
        if (!set)
            return;
        const wchar_t* const mode = size == Desktop() ? L"wf" : L"w";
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
    std::uint8_t* forceConstrain = nullptr;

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
        const std::uint8_t gameForceConstrain = *forceConstrain;

        const bool isConstrained = (flags & constrainAspectRatio) != 0 || gameForceConstrain != 0;
        const float cameraAspect = isConstrained ? Field<float>(view, viewAspect) : originalAspect;
        if (screen.IsValid() && cameraAspect > 0.1f && cameraAspect < 10.0f)
            fov = HorPlusFov((std::min)(gameFov * Settings::fovMultiplier, maxFov), cameraAspect, screen);
        flags &= ~constrainAspectRatio;
        *forceConstrain = 0;
        hook.call<void>(view, maintainXFov, viewport, data);
        *forceConstrain = gameForceConstrain;
        fov = gameFov;
        flags = gameFlags;
    }

    std::uint8_t* FindForceConstrain(std::uint8_t* function)
    {
        constexpr std::size_t searchedLength = 0x80;
        const Game::Pattern globalTest("0F 85 ? ? ? ? 80 3D ? ? ? ? 00 0F 85");
        constexpr std::size_t displacementOffset = 8;
        constexpr std::size_t instructionEnd = 13;
        const auto found = globalTest.FindAll({ function, searchedLength });
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Forced aspect constraint: {} matches.", found.size());
            return nullptr;
        }
        std::uint8_t* const global = found.front() + instructionEnd + Field<std::int32_t>(found.front(), displacementOffset);
        if (!Game::Contains(Game::image, global, 1))
            return nullptr;
        SPDLOG_INFO("Forced aspect constraint at game+0x{:X}.", global - Game::image.data());
        return global;
    }

    bool Install()
    {
        const auto function = Game::FindFunction("CalculateProjectionMatrixGivenView", "F6 41 30 01",
                                                 { "F3 0F 10 ? 2C", "F3 0F 10 ? 18 F3 0F 5F", "80 ? 34 01" });
        forceConstrain = function ? FindForceConstrain(function) : nullptr;
        return forceConstrain && Game::Hook(hook, function, OnCalculateProjection);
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
        DWORD64 base = 0;
        const auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(from), &base, nullptr);
        if (!entry)
            return nullptr;
        std::uint8_t* const end = reinterpret_cast<std::uint8_t*>(base + entry->EndAddress);
        const auto calls = call.FindAll({ from, static_cast<std::size_t>(end - from) });
        if (calls.size() != 1)
            return nullptr;
        std::uint8_t* const function = Game::RipRelativeTarget(calls.front() + callOffset + 1);
        return Game::Contains(Game::code, function, 1) ? function : nullptr;
    }

    std::uint8_t* Implementation(std::uint8_t* thunk)
    {
        return CalledFunction(thunk, "48 8B CF E8 ? ? ? ? 48 8B 5C 24", 3);
    }
}

namespace Bars
{
    using NameConstructor = void* (*)(std::uint64_t* name, const wchar_t* text, int findType);
    using SetVisibilityFunction = void (*)(void* widget, std::uint8_t visibility);

    constexpr std::size_t objectName = 0x18;
    constexpr int addName = 1;
    constexpr std::uint8_t collapsed = 1;
    constexpr const wchar_t* names[] = { L"ManualLetter16_U", L"ManualLetter16_D", L"ManualLetter16_L",
                                            L"ManualLetter16_R", L"BlackLeft", L"BlackRight" };

    constexpr std::size_t widgetSlot = 0x28;
    constexpr std::size_t slotParent = 0x28;
    constexpr std::size_t slotContent = 0x30;
    constexpr std::size_t panelFirstField = 0x28;
    constexpr std::size_t panelLastField = 0x200;

    SafetyHookInline hook;
    std::size_t setVisibilitySlot = 0;
    NameConstructor makeName = nullptr;
    std::vector<std::uint64_t> nameIds;

    std::size_t FindVirtualSlot(std::uint8_t* thunk)
    {
        constexpr std::size_t searchedLength = 0x80;
        constexpr std::size_t slotOffset = 5;
        const auto calls = Game::Pattern("48 8B ? FF 90 ? ? ? ?").FindAll({ thunk, searchedLength });
        if (calls.size() != 1)
            return 0;
        return Field<std::uint32_t>(calls.front(), slotOffset);
    }

    NameConstructor FindNameConstructor()
    {
        const Game::Pattern staticName("41 B8 01 00 00 00 48 8D 15 ? ? ? ? 48 8D 0D ? ? ? ? E9 ? ? ? ?");
        constexpr std::size_t textDisplacement = 9;
        constexpr std::size_t jumpDisplacement = 21;
        constexpr std::wstring_view knownName(L"SetManualLetterBox16\0", 21);
        const std::size_t nameBytes = knownName.size() * sizeof(wchar_t);
        std::set<std::uint8_t*> constructors;
        for (std::uint8_t* const site : staticName.FindAll(Game::code))
        {
            const void* const text = Game::RipRelativeTarget(site + textDisplacement);
            if (Game::Contains(Game::image, text, nameBytes) && std::memcmp(text, knownName.data(), nameBytes) == 0)
                constructors.insert(Game::RipRelativeTarget(site + jumpDisplacement));
        }
        if (constructors.size() != 1 || !Game::Contains(Game::code, *constructors.begin(), 1))
            return nullptr;
        return reinterpret_cast<NameConstructor>(*constructors.begin());
    }

    bool IsBar(void* widget)
    {
        if (nameIds.empty())
            for (const wchar_t* name : names)
            {
                std::uint64_t value = 0;
                makeName(&value, name, addName);
                nameIds.push_back(value);
            }
        return std::ranges::find(nameIds, Field<std::uint64_t>(widget, objectName)) != nameIds.end();
    }

    bool Hide(void* widget)
    {
        if (!widget || !IsBar(widget))
            return false;
        const auto virtualTable = Field<std::uint8_t**>(widget, 0);
        reinterpret_cast<SetVisibilityFunction>(virtualTable[setVisibilitySlot / sizeof(void*)])(widget, collapsed);
        return true;
    }

    struct ObjectArray
    {
        void** data = nullptr;
        std::int32_t count = 0;
        std::int32_t capacity = 0;
    };

    std::span<void*> ChildSlots(void* panel)
    {
        constexpr std::int32_t maxChildren = 256;
        for (std::size_t offset = panelFirstField; offset <= panelLastField; offset += sizeof(void*))
        {
            const ObjectArray array = Field<ObjectArray>(panel, offset);
            if (array.count <= 0 || array.count > array.capacity || array.capacity > maxChildren ||
                !Game::IsReadable(array.data, array.count * sizeof(void*)))
                continue;
            const std::span<void*> slots{ array.data, static_cast<std::size_t>(array.count) };
            const auto belongsToPanel = [&](void* slot) {
                return Game::IsReadable(slot, slotContent + sizeof(void*)) && Field<void*>(slot, slotParent) == panel;
            };
            if (std::ranges::all_of(slots, belongsToPanel))
                return slots;
        }
        return {};
    }

    void HideRelatives(void* widget)
    {
        constexpr int maxDepth = 8;
        void* child = widget;
        for (int depth = 0; depth < maxDepth; ++depth)
        {
            void* const slot = Field<void*>(child, widgetSlot);
            if (!Game::IsReadable(slot, slotContent + sizeof(void*)))
                return;
            void* const panel = Field<void*>(slot, slotParent);
            if (!Game::IsReadable(panel, panelLastField + sizeof(ObjectArray)))
                return;
            for (void* const sibling : ChildSlots(panel))
                Hide(Field<void*>(sibling, slotContent));
            child = panel;
        }
    }

    void OnSetVisibility(void* widget, void* stack, void* result)
    {
        hook.call<void>(widget, stack, result);
        if (Hide(widget))
            HideRelatives(widget);
    }

    bool Remove()
    {
        std::uint8_t* const thunk = Native::FindThunk("SetVisibility", "RemoveFromParent");
        setVisibilitySlot = thunk ? FindVirtualSlot(thunk) : 0;
        makeName = FindNameConstructor();
        if (!setVisibilitySlot || !makeName)
        {
            SPDLOG_ERROR("Bar widgets: slot 0x{:X}, name constructor {}.", setVisibilitySlot, makeName != nullptr);
            return false;
        }
        SPDLOG_INFO("UWidget SetVisibility at game+0x{:X}, slot 0x{:X}.", thunk - Game::image.data(), setVisibilitySlot);
        return Game::Hook(hook, thunk, OnSetVisibility);
    }
}

namespace Interface
{
    struct Vector2
    {
        float x = 0.0f;
        float y = 0.0f;
    };

    struct OptionalSizeAttribute
    {
        float size = 0.0f;
        bool isSet = false;
    };

    constexpr float unspecifiedSize = -1.0f;

    SafetyHookInline canvasHook;
    SafetyHookInline maxAspectHook;

    void OnSetMaxAspectRatio(void* sizeBox, OptionalSizeAttribute* attribute)
    {
        const float hudAspect = Settings::hudMaxAspect;
        if (attribute && attribute->isSet && attribute->size == gameWidestAspect)
            attribute->size = hudAspect > 0.0f ? hudAspect : unspecifiedSize;
        maxAspectHook.call<void>(sizeBox, attribute);
    }

    bool HookWidestLimit()
    {
        const auto widgetSetter = Native::Implementation(Native::FindThunk("SetMaxAspectRatio", "SetWidthOverride"));
        const auto slateSetter = Native::CalledFunction(widgetSetter, "C6 44 24 ? 01 E8 ? ? ? ?", 5);
        if (slateSetter)
            SPDLOG_INFO("SSizeBox SetMaxAspectRatio at game+0x{:X}.", slateSetter - Game::image.data());
        return Game::Hook(maxAspectHook, slateSetter, OnSetMaxAspectRatio);
    }

    Size Screen()
    {
        return Settings::customResolution.IsValid() ? Resolution::Wanted() : Resolution::screen;
    }

    bool IsDesignCanvas(Vector2 size)
    {
        constexpr float minHeight = 1080.0f;
        constexpr float maxHeight = 1100.0f;
        const float aspect = size.x / size.y;
        return size.y >= minHeight && size.y <= maxHeight && aspect >= originalAspect - 0.01f &&
               aspect <= gameWidestAspect + 0.01f;
    }

    Vector2 Fitted(Vector2 design, Size screen)
    {
        if (!screen.IsValid())
            return design;
        const float hudAspect = Settings::hudMaxAspect;
        const float aspect = hudAspect > 0.0f ? (std::min)(screen.Aspect(), hudAspect) : screen.Aspect();
        if (aspect < originalAspect)
        {
            const float width = design.y * originalAspect;
            return { width, width / aspect };
        }
        return { design.y * aspect, design.y };
    }

    void OnSetSize(void* slot, std::uint64_t packedSize)
    {
        Vector2 size;
        std::memcpy(&size, &packedSize, sizeof(size));
        if (IsDesignCanvas(size))
        {
            size = Fitted(size, Screen());
            std::memcpy(&packedSize, &size, sizeof(size));
            SPDLOG_INFO("UI canvas {:.0f}x{:.0f}.", size.x, size.y);
        }
        canvasHook.call<void>(slot, packedSize);
    }

    bool Install()
    {
        std::uint8_t* const function = Native::Implementation(Native::FindThunk("SetSize", "SetZOrder"));
        if (function)
            SPDLOG_INFO("CanvasPanelSlot SetSize at game+0x{:X}.", function - Game::image.data());
        return Game::Hook(canvasHook, function, OnSetSize) && HookWidestLimit();
    }
}

DWORD WINAPI Setup(void*)
{
    const bool loaded = Game::Load();
    if (loaded)
        Resolution::FindVariable();
    if (!loaded || !Camera::Install() || !Bars::Remove() || !Interface::Install())
    {
        SPDLOG_ERROR("Unsupported game version.");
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
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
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
