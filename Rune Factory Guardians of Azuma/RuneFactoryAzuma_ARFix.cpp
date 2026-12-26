#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <map>
#include <numbers>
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
constexpr wchar_t gameExecutable[] = L"Game-Win64-Shipping.exe";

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

namespace Settings
{
    constexpr float minMultiplier = 0.5f;
    constexpr float maxMultiplier = 2.0f;
    constexpr int maxDimension = 16384;
    constexpr ULONGLONG reloadIntervalMilliseconds = 1000;

    enum HudLayout : int
    {
        screenEdges = 0,
        centered = 1,
        centeredOnWideScreens = 2,
    };

    std::filesystem::path file;
    FILETIME loadedWriteTime{};
    bool enabled = true;
    float fovMultiplier = 1.0f;
    int hudLayout = centeredOnWideScreens;
    double menuMaxRatio = 0.0;
    Size customResolution;

    bool ReadSwitch(const wchar_t* section, const wchar_t* key)
    {
        wchar_t text[16]{};
        GetPrivateProfileStringW(section, key, L"true", text, static_cast<DWORD>(std::size(text)), file.c_str());
        return _wcsicmp(text, L"false") != 0 && std::wcscmp(text, L"0") != 0;
    }

    float ReadMultiplier()
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"FOV", L"Multiplier", L"1.0", text, static_cast<DWORD>(std::size(text)), file.c_str());
        const float multiplier = std::wcstof(text, nullptr);
        return multiplier >= minMultiplier && multiplier <= maxMultiplier ? multiplier : 1.0f;
    }

    Size ReadResolution()
    {
        const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, file.c_str())),
                         static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, file.c_str())) };
        return size.width <= maxDimension && size.height <= maxDimension ? size : Size{};
    }

    double ReadMenuMaxRatio()
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"Menu", L"MaxRatio", L"16:9", text, static_cast<DWORD>(std::size(text)), file.c_str());
        wchar_t* separator = nullptr;
        const double width = std::wcstod(text, &separator);
        const double height = *separator == L':' ? std::wcstod(separator + 1, nullptr) : 1.0;
        return width > 0.0 && height > 0.0 ? width / height : 0.0;
    }

    FILETIME WriteTime()
    {
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attributes);
        return attributes.ftLastWriteTime;
    }

    void Read()
    {
        loadedWriteTime = WriteTime();
        enabled = ReadSwitch(L"AspectRatio", L"Enabled");
        fovMultiplier = ReadMultiplier();
        customResolution = ReadResolution();
        hudLayout = GetPrivateProfileIntW(L"HUD", L"Layout", centeredOnWideScreens, file.c_str());
        menuMaxRatio = ReadMenuMaxRatio();
        SPDLOG_INFO("Enabled {}, resolution {}x{} (0 = desktop), FOV multiplier {:.2f}, HUD layout {}, menu ratio {:.2f}.",
                    enabled, customResolution.width, customResolution.height, fovMultiplier, hudLayout, menuMaxRatio);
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

    std::uint8_t* Only(const char* name, const std::set<std::uint8_t*>& found)
    {
        if (found.size() != 1)
        {
            SPDLOG_ERROR("{}: {} candidates.", name, found.size());
            return nullptr;
        }
        SPDLOG_INFO("{} at game+0x{:X}.", name, Offset(*found.begin()));
        return *found.begin();
    }

    bool Patch(std::uint8_t* address, std::span<const std::uint8_t> bytes)
    {
        DWORD protection = 0;
        if (!address || !VirtualProtect(address, bytes.size(), PAGE_EXECUTE_READWRITE, &protection))
            return false;
        std::ranges::copy(bytes, address);
        VirtualProtect(address, bytes.size(), protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), address, bytes.size());
        return true;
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
    SafetyHookInline windowResizeHook;
    Size screen;

    Size Desktop()
    {
        return { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    Size Wanted()
    {
        const Size desktop = Desktop();
        const Size custom = Settings::customResolution;
        if (!custom.IsValid())
            return desktop;
        if (!desktop.IsValid() || (custom.width <= desktop.width && custom.height <= desktop.height))
            return custom;
        const float scale = (std::min)(static_cast<float>(desktop.width) / custom.width,
                                       static_cast<float>(desktop.height) / custom.height);
        return { static_cast<int>(custom.width * scale), static_cast<int>(custom.height * scale) };
    }

    void Request(Size size)
    {
        requestHook.unsafe_call<void>(size.width, size.height,
                                      static_cast<int>(size == Desktop() ? windowedFullscreen : windowed));
    }

    void Keep(Size viewport, bool settingsChanged)
    {
        static ULONGLONG nextCheck = 0;
        static int failedAttempts = 0;
        if (viewport != std::exchange(screen, viewport))
            SPDLOG_INFO("Viewport {}x{}.", viewport.width, viewport.height);
        if (settingsChanged)
        {
            nextCheck = 0;
            failedAttempts = 0;
        }
        if (!requestHook || GetTickCount64() < nextCheck)
            return;
        nextCheck = GetTickCount64() + checkIntervalMilliseconds;
        const Size wanted = Wanted();
        if (viewport == wanted)
            failedAttempts = 0;
        else if (failedAttempts++ < maxFailedAttempts)
            Request(wanted);
    }

    void OnRequestChange(int width, int height, int mode)
    {
        if (!Settings::enabled)
            return requestHook.unsafe_call<void>(width, height, mode);
        const Size wanted = Wanted();
        SPDLOG_INFO("Game asked for {}x{} mode {}; using {}x{}.", width, height, mode, wanted.width, wanted.height);
        Request(wanted);
    }

    void OnWindowResize(void* settings, std::uint8_t mode, const Size* size)
    {
        const Size wanted = Settings::enabled ? Wanted() : *size;
        windowResizeHook.unsafe_call<void>(settings, mode, &wanted);
    }

    std::uint8_t* FindRequestFunction()
    {
        constexpr std::size_t searchedLength = 0x90;
        const Game::Pattern modeSwitch("45 85 C0 74 ? 41 83 E8 01 74");
        const Game::Pattern longModeSwitch("45 85 C0 0F 84 ? ? ? ? 41 83 E8 01 74");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const load : Game::TextLoads("48 8D 15 ? ? ? ?", L"%dx%d%s"))
        {
            std::uint8_t* const start = Game::FunctionStart(load);
            const Game::Bytes beginning{ start, start ? searchedLength : 0 };
            if (modeSwitch.IsIn(beginning) || longModeSwitch.IsIn(beginning))
                functions.insert(start);
        }
        return Game::Only("Resolution request", functions);
    }

    std::uint8_t* FindWindowResizeFunction()
    {
        const Game::Pattern countFramesThenResize("FF C8 89 ? ? ? ? ? 85 C0 7F ? 0F B6 ? ? ? ? ? 4C 8D ? ? ? ? ? 48 8B ? E8");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : countFramesThenResize.FindAll(Game::code))
            functions.insert(Game::RipRelativeTarget(match + countFramesThenResize.bytes.size()));
        return Game::Only("Window resize", functions);
    }

    bool LetGameRememberBorderlessMode()
    {
        const Game::Pattern saveFullscreenOrWindowed("74 08 33 DB 44 3B F8 0F 44 D8 80");
        constexpr std::size_t branchLength = 2;
        constexpr std::uint8_t saveActualMode[]{ 0x44, 0x89, 0xFB, 0x0F, 0x1F, 0x44, 0x00, 0x00 };
        const auto matches = saveFullscreenOrWindowed.FindAll(Game::code);
        std::uint8_t* const branch = Game::Only("Saved window mode", { matches.begin(), matches.end() });
        return branch && Game::Patch(branch + branchLength, saveActualMode);
    }

    void Install()
    {
        const bool savedMode = LetGameRememberBorderlessMode();
        const bool requests = Game::Hook(requestHook, FindRequestFunction(), OnRequestChange);
        const bool windowResizes = Game::Hook(windowResizeHook, FindWindowResizeFunction(), OnWindowResize);
        if (!savedMode || !requests || !windowResizes)
            SPDLOG_ERROR("The game keeps its own resolution in some cases.");
    }
}

namespace Camera
{
    struct ReflectedProperty
    {
        std::uint8_t* entry;

        bool IsNamed(std::string_view name) const
        {
            const auto text = Field<const char*>(entry, 0);
            return Game::Contains(Game::image, text, name.size() + 1) && std::strncmp(text, name.data(), name.size()) == 0 &&
                   text[name.size()] == '\0';
        }

        std::size_t Offset() const { return Field<std::uint16_t>(entry, 0x32); }
        std::uint8_t* BitSetter() const { return Field<std::uint8_t*>(entry, 0x38); }
    };

    struct Layout
    {
        std::size_t fov = 0;
        std::size_t aspect = 0;
        std::size_t flags = 0;
        std::uint8_t constrainAspectBit = 0;

        std::size_t HasAxisOverride() const { return aspect + 8; }
        bool IsSupported() const { return fov && aspect && constrainAspectBit && flags == aspect + 0xC; }
    };

    Layout layout;
    SafetyHookInline hook;

    void Read(ReflectedProperty property)
    {
        constexpr std::size_t orInstructionLength = 4;
        if (property.IsNamed("FOV"))
            layout.fov = property.Offset();
        else if (property.IsNamed("AspectRatio"))
            layout.aspect = property.Offset();
        else if (property.IsNamed("bConstrainAspectRatio") && Game::IsCode(property.BitSetter(), orInstructionLength))
        {
            layout.flags = property.BitSetter()[2];
            layout.constrainAspectBit = property.BitSetter()[3];
        }
    }

    void FindLayout()
    {
        constexpr std::string_view lastProperty("\0OffCenterProjectionOffset\0", 27);
        constexpr std::size_t tableLength = 0x800;
        for (std::uint8_t* const match : Game::Pattern(lastProperty.data(), lastProperty.size()).FindAll(Game::data))
        {
            const std::uint8_t* const name = match + 1;
            for (std::uint8_t* const last : Game::Pattern(&name, sizeof(name)).FindAll(Game::data))
                for (std::uint8_t* entry = last - tableLength; entry < last; entry += sizeof(void*))
                    Read({ entry });
        }
        SPDLOG_INFO("Camera FOV +0x{:X}, aspect +0x{:X}, flags +0x{:X}.", layout.fov, layout.aspect, layout.flags);
    }

    std::uint8_t* FindProjectionFunction()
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
        return Game::Only("Camera projection", functions);
    }

    float AdjustedFov(float fov, float cameraAspect, float screenAspect)
    {
        constexpr float maxFov = 170.0f;
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float scaled = (std::min)(fov * Settings::fovMultiplier, maxFov);
        const float widening = (std::max)(1.0f, screenAspect / cameraAspect);
        return std::atan(std::tan(scaled * halfRadians) * widening) / halfRadians;
    }

    void OnCalculateProjection(void* view, std::uint8_t axisConstraint, void* rectangle, void* data)
    {
        constexpr std::uint8_t maintainHorizontalFov = 1;
        constexpr std::size_t dataViewRect = 0x120;
        const bool settingsChanged = Settings::ReloadWhenChanged();
        const RECT rect = Field<RECT>(data, dataViewRect);
        const Size viewport{ rect.right - rect.left, rect.bottom - rect.top };
        if (!Settings::enabled || !viewport.IsValid())
            return hook.unsafe_call<void>(view, axisConstraint, rectangle, data);
        Resolution::Keep(viewport, settingsChanged);

        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<std::uint8_t>(view, layout.flags);
        const bool hasOwnAspect = (flags & layout.constrainAspectBit) != 0;
        const float cameraAspect = hasOwnAspect ? Field<float>(view, layout.aspect) : originalAspect;

        const Temporary newFov(fov, AdjustedFov(fov, cameraAspect, viewport.Aspect()));
        const Temporary newFlags(flags, static_cast<std::uint8_t>(flags & ~layout.constrainAspectBit));
        const Temporary noAxisOverride(Field<bool>(view, layout.HasAxisOverride()), false);
        hook.unsafe_call<void>(view, maintainHorizontalFov, rectangle, data);
    }

    bool Install()
    {
        FindLayout();
        return layout.IsSupported() && Game::Hook(hook, FindProjectionFunction(), OnCalculateProjection);
    }
}

namespace Names
{
    using Constructor = void* (*)(std::uint64_t* name, const wchar_t* text, int findType);

    Constructor construct = nullptr;

    void Find()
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
        if (best == votes.end() || best->second < minVotes || !Game::IsCode(best->first, 1))
        {
            SPDLOG_ERROR("Name constructor not found.");
            return;
        }
        SPDLOG_INFO("Name constructor at game+0x{:X}, {} votes.", Game::Offset(best->first), best->second);
        construct = reinterpret_cast<Constructor>(best->first);
    }

    std::uint32_t Make(const wchar_t* text)
    {
        constexpr int addName = 1;
        std::uint64_t name = 0;
        construct(&name, text, addName);
        return static_cast<std::uint32_t>(name);
    }
}

namespace Interface
{
    struct Vector
    {
        double x = 0.0;
        double y = 0.0;

        bool operator==(const Vector&) const = default;
    };

    struct CanvasLayout
    {
        float left;
        float top;
        float right;
        float bottom;
        Vector anchorMin;
        Vector anchorMax;
        Vector alignment;
    };

    struct ViewportSlot
    {
        Vector anchorMin;
        Vector anchorMax;
        float left;
        float top;
        float right;
        float bottom;
    };

    struct MapZoom
    {
        float minWidth;
        float defaultWidth;
        float maxWidth;
    };

    using NameSet = std::set<std::uint32_t>;

    constexpr Vector designSize{ 1920.0, 1080.0 };
    constexpr std::size_t objectClass = 0x10;
    constexpr std::size_t objectName = 0x18;
    constexpr std::size_t objectOuter = 0x20;

    SafetyHookInline canvasSlotHook;
    SafetyHookInline overlaySlotHook;
    SafetyHookInline addPageHook;
    SafetyHookInline mapSizeHook;
    SafetyHookInline mapZoomHook;
    std::size_t groundZoomOffset = 0;
    std::size_t skyZoomOffset = 0;

    Vector CanvasSize()
    {
        const Size screen = Resolution::Wanted();
        const double scale = (std::min)(screen.width / designSize.x, screen.height / designSize.y);
        return { screen.width / scale, screen.height / scale };
    }

    double MenuMargin()
    {
        const double maxWidth = (std::max)(designSize.x, designSize.y * Settings::menuMaxRatio);
        return Settings::menuMaxRatio > 0.0 ? (std::max)(0.0, (CanvasSize().x - maxWidth) / 2.0) : 0.0;
    }

    void StretchFullScreenBox(CanvasLayout& layout)
    {
        const bool startsAtLeft = layout.anchorMin.x == 0.0 && layout.anchorMax.x == 0.0 && layout.left == 0.0f;
        const bool startsAtTop = layout.anchorMin.y == 0.0 && layout.anchorMax.y == 0.0 && layout.top == 0.0f;
        if (startsAtLeft && layout.alignment.x == 0.0 && layout.right == designSize.x)
        {
            layout.anchorMax.x = 1.0;
            layout.right = 0.0f;
        }
        if (startsAtTop && layout.alignment.y == 0.0 && layout.bottom == designSize.y)
        {
            layout.anchorMax.y = 1.0;
            layout.bottom = 0.0f;
        }
    }

    bool IsHudCentered()
    {
        const Vector canvas = CanvasSize();
        return Settings::hudLayout == Settings::centered ||
               (Settings::hudLayout == Settings::centeredOnWideScreens && canvas.x > designSize.x);
    }

    std::uint32_t NameOf(void* object)
    {
        return object ? Field<std::uint32_t>(object, objectName) : 0;
    }

    std::uint32_t ClassNameOf(void* object)
    {
        return object ? NameOf(Field<void*>(object, objectClass)) : 0;
    }

    void* ParentOf(void* slot)
    {
        constexpr std::size_t slotParent = 0x28;
        return Field<void*>(slot, slotParent);
    }

    std::uint32_t PageOf(void* slot)
    {
        void* const panel = ParentOf(slot);
        void* const tree = panel ? Field<void*>(panel, objectOuter) : nullptr;
        return ClassNameOf(tree ? Field<void*>(tree, objectOuter) : nullptr);
    }

    void* ContentOf(void* slot)
    {
        constexpr std::size_t slotContent = 0x30;
        return Field<void*>(slot, slotContent);
    }

    std::uint32_t ContentName(void* slot)
    {
        return NameOf(ContentOf(slot));
    }

    bool IsOnHud(void* slot)
    {
        static const std::uint32_t hud = Names::Make(L"WBP_InGame_top_C");
        static const std::uint32_t actionPrompt = Names::Make(L"WBP_InGame_access_top");
        return PageOf(slot) == hud && ContentName(slot) != actionPrompt;
    }

    double TowardsCenter(double anchor, double alignment, double margin)
    {
        const bool followsWorldPosition = anchor == 0.0 && alignment != 0.0;
        return followsWorldPosition ? 0.0 : margin * (1.0 - 2.0 * anchor);
    }

    struct Alignment
    {
        std::uint8_t horizontal;
        std::uint8_t vertical;

        bool operator==(const Alignment&) const = default;
    };

    constexpr std::uint8_t fill = 0;
    constexpr std::uint8_t start = 1;
    constexpr std::uint8_t center = 2;

    Alignment& AlignmentOf(void* boxSlot)
    {
        constexpr std::size_t slotAlignment = 0x50;
        return Field<Alignment>(boxSlot, slotAlignment);
    }

    bool IsSkillScroll(void* slot)
    {
        static const std::uint32_t skillPage = Names::Make(L"WBP_menu_skill_top_C");
        static const NameSet scrollParts{ Names::Make(L"o_bg_00"),      Names::Make(L"t_bg_03"),
                                          Names::Make(L"v_bg_top"),     Names::Make(L"t_bg_line_00"),
                                          Names::Make(L"t_bg_line_01"), Names::Make(L"t_bg_line_02"),
                                          Names::Make(L"t_bg_line_03") };
        return scrollParts.contains(ContentName(slot)) && PageOf(slot) == skillPage;
    }

    void StretchSkillScrollHeader(void* scrollSlot)
    {
        constexpr std::size_t panelSlots = 0x178;
        static const std::uint32_t scrollBox = Names::Make(L"v_bg_top");
        static const std::uint32_t header = Names::Make(L"o_bg_line");
        if (ContentName(scrollSlot) != scrollBox)
            return;
        void* const box = ContentOf(scrollSlot);
        const std::span children(Field<void**>(box, panelSlots), Field<std::int32_t>(box, panelSlots + sizeof(void*)));
        for (void* const child : children)
            if (child && ContentName(child) == header)
                AlignmentOf(child).horizontal = fill;
    }

    void FitBackground(void* slot)
    {
        static const NameSet fullScreen{ Names::Make(L"ws_bg_top"), Names::Make(L"t_black") };
        static const NameSet fullHeight{ Names::Make(L"O_bg_blue"), Names::Make(L"t_bg_blue"), Names::Make(L"t_bg_noise") };
        static const std::uint32_t partyPreview = Names::Make(L"sb_capture_space");
        auto& alignment = AlignmentOf(slot);
        const std::uint32_t name = ContentName(slot);
        if (alignment == Alignment{ start, start } && fullScreen.contains(name))
            alignment = { fill, fill };
        else if (alignment == Alignment{ start, start } && fullHeight.contains(name))
            alignment.vertical = fill;
        else if (alignment == Alignment{ fill, fill } && name == partyPreview)
            alignment = { center, center };
        else if (alignment.horizontal == start && IsSkillScroll(slot))
        {
            alignment.horizontal = fill;
            StretchSkillScrollHeader(slot);
        }
    }

    NameSet MakeMenuPages()
    {
        NameSet pages;
        for (const wchar_t* const page :
             { L"com_subtitle_top", L"menu_calendar_top", L"menu_dressup_top", L"menu_friend_top", L"menu_inventory_top", L"menu_keyhelp_top",
               L"menu_option_top", L"menu_party_top", L"menu_portal_top", L"menu_profile_top", L"menu_quest_top",
               L"menu_record_top", L"menu_record_fish_top", L"menu_record_monster_top", L"menu_record_stamp_top",
               L"menu_record_tutorial_top", L"menu_skill_top", L"menu_status_top", L"menu_title_top", L"menu_village_top",
               L"menu_villager_top", L"menu_vland_top2", L"menu_vlevel_top", L"menu_vpeople_top", L"menu_work_top",
               L"title_gender_select_top", L"title_saveload_top", L"village_comparison_top", L"village_craft_top",
               L"village_craftresult_top", L"village_delivery_top", L"village_itemlist_top", L"village_keyhelp_top",
               L"village_magatama_top", L"village_monster_house_top", L"village_quest_top", L"village_report_top", L"village_shop_top",
               L"village_sleepdate_top", L"village_sleeplog_top", L"village_sleepskill_top", L"village_vlevel_top1" })
            pages.insert(Names::Make((L"WBP_" + std::wstring(page) + L"_C").c_str()));
        return pages;
    }

    bool IsMenuPage(std::uint32_t page)
    {
        static const NameSet pages = MakeMenuPages();
        return pages.contains(page);
    }

    bool IsMenuHill(void* slot)
    {
        static const NameSet hills{ Names::Make(L"o_bg"), Names::Make(L"o_bg_00"), Names::Make(L"o_bg_01") };
        static const std::uint32_t pageRoot = Names::Make(L"o_top");
        return hills.contains(ContentName(slot)) && NameOf(ParentOf(slot)) == pageRoot && IsMenuPage(PageOf(slot));
    }

    void OnCanvasSlotSync(void* slot)
    {
        constexpr std::size_t slotLayout = 0x38;
        auto& layout = Field<CanvasLayout>(slot, slotLayout);
        if (!Settings::enabled)
            return canvasSlotHook.unsafe_call<void>(slot);
        StretchFullScreenBox(layout);
        if (!Names::construct || layout.anchorMin != layout.anchorMax)
            return canvasSlotHook.unsafe_call<void>(slot);
        const Vector canvas = CanvasSize();
        Vector move;
        if (IsHudCentered() && IsOnHud(slot))
            move = { TowardsCenter(layout.anchorMin.x, layout.alignment.x, (canvas.x - designSize.x) / 2.0),
                     TowardsCenter(layout.anchorMin.y, layout.alignment.y, (canvas.y - designSize.y) / 2.0) };
        else if (layout.anchorMin.y == 1.0 && IsMenuHill(slot))
            move.x = -MenuMargin() * (1.0 - 2.0 * layout.anchorMin.x);
        const Temporary left(layout.left, layout.left + static_cast<float>(move.x));
        const Temporary top(layout.top, layout.top + static_cast<float>(move.y));
        canvasSlotHook.unsafe_call<void>(slot);
    }

    struct Padding
    {
        float left;
        float top;
        float right;
        float bottom;
    };

    void MoveInsideOrOutsideMenu(void* slot, Padding& padding)
    {
        static const NameSet fullWidthPages{ Names::Make(L"WBP_menu_map_top_C"), Names::Make(L"WBP_com_talk_top_C"),
                                             Names::Make(L"WBP_event_talk_top_C"), Names::Make(L"WBP_event_mapname_top_C"),
                                             Names::Make(L"WBP_minigame_fish_top_C") };
        static const std::uint32_t keyHelpPage = Names::Make(L"WBP_menu_keyhelp_top_C");
        static const NameSet pageRoots{ Names::Make(L"o_top"), Names::Make(L"Overlay_2") };
        static const std::uint32_t keyHelpBar = Names::Make(L"t_bg_00");
        static const std::uint32_t blur = Names::Make(L"BackgroundBlur");
        constexpr std::uint8_t end = 3;
        const float margin = static_cast<float>(MenuMargin());
        if (margin == 0.0f || !pageRoots.contains(NameOf(ParentOf(slot))))
            return;
        const std::uint32_t page = PageOf(slot);
        const Alignment alignment = AlignmentOf(slot);
        const bool isHill = alignment.vertical == end && IsMenuHill(slot);
        const bool isKeyHelpBar = page == keyHelpPage && ContentName(slot) == keyHelpBar;
        const bool isBlur = ClassNameOf(ContentOf(slot)) == blur && IsMenuPage(page);
        const bool isWide = alignment.horizontal == fill && (isKeyHelpBar || isBlur);
        const float move = fullWidthPages.contains(page) ? margin : isHill || isWide ? -margin : 0.0f;
        if (alignment.horizontal == start || isWide)
            padding.left += move;
        if (alignment.horizontal == end || isWide)
            padding.right += move;
    }

    void CoverScreenWithNightSky(void* slot, Padding& padding)
    {
        static const std::uint32_t backgroundPage = Names::Make(L"WBP_com_bg_00_C");
        static const std::uint32_t nightSky = Names::Make(L"t_image_00");
        if (ContentName(slot) != nightSky || PageOf(slot) != backgroundPage)
            return;
        const Vector canvas = CanvasSize();
        const double scale = std::max(canvas.x / designSize.x, canvas.y / designSize.y);
        const float sides = static_cast<float>((canvas.x - designSize.x * scale) / 2.0);
        const float ends = static_cast<float>((canvas.y - designSize.y * scale) / 2.0);
        AlignmentOf(slot) = { fill, fill };
        padding = { sides, ends, sides, ends };
    }

    float SpaceBelowSkillTree(void* slot)
    {
        static const std::uint32_t skillTree = Names::Make(L"sb_tree_clip");
        return ContentName(slot) == skillTree ? static_cast<float>((CanvasSize().y - designSize.y) / 2.0) : 0.0f;
    }

    void OnBuildOverlaySlot(void* slot, void* overlay)
    {
        constexpr std::size_t slotPadding = 0x40;
        if (!Settings::enabled || !Names::construct)
            return overlaySlotHook.unsafe_call<void>(slot, overlay);
        FitBackground(slot);
        auto& padding = Field<Padding>(slot, slotPadding);
        Padding moved = padding;
        moved.bottom += SpaceBelowSkillTree(slot);
        MoveInsideOrOutsideMenu(slot, moved);
        CoverScreenWithNightSky(slot, moved);
        const Temporary newPadding(padding, moved);
        overlaySlotHook.unsafe_call<void>(slot, overlay);
    }

    bool OnAddPage(void* viewport, void* page, void* player, ViewportSlot* slot)
    {
        if (!Settings::enabled || !Names::construct)
            return addPageHook.unsafe_call<bool>(viewport, page, player, slot);
        const float margin = IsMenuPage(ClassNameOf(page)) ? static_cast<float>(MenuMargin()) : 0.0f;
        const Temporary left(slot->left, slot->left + margin);
        const Temporary right(slot->right, slot->right + margin);
        return addPageHook.unsafe_call<bool>(viewport, page, player, slot);
    }

    void OnSelectMapZoom(void* map, std::uint8_t area)
    {
        constexpr std::uint8_t skyArea = 1;
        auto& zoom = Field<MapZoom>(map, area == skyArea ? skyZoomOffset : groundZoomOffset);
        const float widening = Settings::enabled ? static_cast<float>(CanvasSize().x / designSize.x) : 1.0f;
        const Temporary wideZoom(zoom, MapZoom{ zoom.minWidth * widening, zoom.defaultWidth * widening,
                                                zoom.maxWidth * widening });
        mapZoomHook.unsafe_call<void>(map, area);
    }

    void OnSetMapSize(void* map, const Vector* size, bool scaled)
    {
        const Vector wanted = Settings::enabled && *size == designSize ? CanvasSize() : *size;
        mapSizeHook.unsafe_call<void>(map, &wanted, scaled);
    }

    std::uint8_t* FindAddPage()
    {
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const load : Game::TextLoads("48 8D 15 ? ? ? ?", L"The widget '%s' was already added to the screen."))
            functions.insert(Game::FunctionStart(load));
        return Game::Only("Page viewport", functions);
    }

    std::uint8_t* FindFunction(const char* name, const Game::Pattern& pattern)
    {
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : pattern.FindAll(Game::code))
            functions.insert(Game::FunctionStart(match));
        return Game::Only(name, functions);
    }

    void Install()
    {
        Names::Find();
        const auto canvasSlot = FindFunction("Canvas slot", "0F 10 41 38 48 8B D9 33 FF 48 8B 89 80 00 00 00 48 85 C9 74");
        const auto mapSize = FindFunction("Map size", "0F 10 0A 41 0F B6 D0 48 8B F9 F2 0F 10 05 ? ? ? ? 0F 11 89");
        const auto overlaySlot = FindFunction("Overlay slot", "41 0F 10 4E 40 48 8D 54 24 50 0F 57 C0 4C 8D 78 10 48 8B 40 10");
        constexpr std::size_t groundZoomImmediate = 1;
        constexpr std::size_t skyZoomImmediate = 10;
        const auto selectZooms = Game::Pattern("B8 ? ? ? ? 80 FA 01 41 B8 ? ? ? ? 44 0F 45 C0 41 8B 04 08").FindAll(Game::code);
        const auto selectZoom = Game::Only("Map zoom", { selectZooms.begin(), selectZooms.end() });
        if (selectZoom)
        {
            groundZoomOffset = Field<std::uint32_t>(selectZoom, groundZoomImmediate);
            skyZoomOffset = Field<std::uint32_t>(selectZoom, skyZoomImmediate);
        }
        const bool canvasSlots = Game::Hook(canvasSlotHook, canvasSlot, OnCanvasSlotSync);
        const bool overlaySlots = Game::Hook(overlaySlotHook, overlaySlot, OnBuildOverlaySlot);
        const bool addedPages = Game::Hook(addPageHook, FindAddPage(), OnAddPage);
        if (!canvasSlots || !overlaySlots || !addedPages)
            SPDLOG_ERROR("Menus and HUD keep their 16:9 layout.");
        const bool mapSizes = Game::Hook(mapSizeHook, mapSize, OnSetMapSize);
        const bool mapZooms = Game::Hook(mapZoomHook, selectZoom, OnSelectMapZoom);
        if (!mapSizes || !mapZooms)
            SPDLOG_ERROR("The map keeps its 16:9 layout.");
    }
}

DWORD WINAPI Setup(void*)
{
    const ULONGLONG start = GetTickCount64();
    Game::Load();
    Resolution::Install();
    if (!Camera::Install())
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
    Interface::Install();
    SPDLOG_INFO("Setup took {} ms.", GetTickCount64() - start);
    return 0;
}

void OpenLog(const std::filesystem::path& file)
{
    try
    {
        spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, file.string(), true));
        spdlog::flush_on(spdlog::level::info);
        SPDLOG_INFO("{} {}", sFixName, sFixVersion);
    }
    catch (const spdlog::spdlog_ex& error)
    {
        OutputDebugStringA(error.what());
    }
}

std::filesystem::path PathOf(HMODULE module)
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    return path;
}

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    if (_wcsicmp(PathOf(nullptr).filename().c_str(), gameExecutable) != 0)
        return TRUE;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto folder = PathOf(module).parent_path();
    OpenLog(folder / (sFixName + ".log"));
    Settings::file = folder / (sFixName + ".ini");
    Settings::Read();
    if (const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
