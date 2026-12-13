#include "stdafx.h"
#include "version.h"

#include <algorithm>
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
constexpr wchar_t gameExecutable[] = L"Spyro-Win64-Shipping.exe";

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
    std::atomic<float> fovMultiplier = 1.0f;
    std::atomic<int> hudLayout = centeredOnWideScreens;
    bool skipIntro = true;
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
        const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, file.c_str())),
                         static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, file.c_str())) };
        if (size.width > maxDimension || size.height > maxDimension)
            return {};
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
        hudLayout = GetPrivateProfileIntW(L"HUD", L"Layout", centeredOnWideScreens, file.c_str());
        skipIntro = GetPrivateProfileIntW(L"Intro", L"Skip", 1, file.c_str()) != 0;
        SPDLOG_INFO("Resolution {}x{} (0 = in-game), FOV multiplier {:.2f}, HUD layout {}, skip intro {}.",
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

    std::set<std::uint8_t*> CalledAfterLoading(const Pattern& loadText, std::wstring_view text)
    {
        constexpr std::size_t searchedLength = 0x40;
        const Pattern call("E8 ? ? ? ?");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const load : TextLoads(loadText, text))
        {
            const auto calls = call.FindAll(Bytes{ load + loadText.bytes.size(), searchedLength });
            if (!calls.empty())
                functions.insert(RipRelativeTarget(calls.front() + 1));
        }
        return functions;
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

namespace Reflection
{
    struct PropertyParams
    {
        const char* name;
        std::uint32_t objectFlags;
        std::uint32_t unused;
        std::uint64_t propertyFlags;
        std::int32_t arrayDimension;
        std::int32_t unused2;
        const void* replicationNotify;
        std::uint32_t offset;
    };

    constexpr std::uint32_t nativeProperty = 0x45;
    constexpr std::uint64_t functionParameter = 0x80;
    constexpr std::size_t longestName = 64;
    constexpr std::ptrdiff_t sameClassDistance = 0x800;

    std::multimap<std::string_view, const PropertyParams*> properties;

    void Load()
    {
        for (const Game::Bytes area : Game::data)
            for (std::size_t at = 0; at + sizeof(PropertyParams) <= area.size(); at += sizeof(void*))
            {
                const auto& entry = *reinterpret_cast<const PropertyParams*>(&area[at]);
                if (entry.objectFlags != nativeProperty || (entry.propertyFlags & functionParameter) ||
                    !Game::Contains(Game::image, entry.name, longestName))
                    continue;
                properties.emplace(std::string_view(entry.name, strnlen(entry.name, longestName)), &entry);
            }
    }

    std::size_t Offset(std::string_view name, std::string_view sameClassField)
    {
        std::set<std::size_t> offsets;
        const auto [named, namedEnd] = properties.equal_range(name);
        const auto [siblings, siblingsEnd] = properties.equal_range(sameClassField);
        for (auto field = named; field != namedEnd; ++field)
            for (auto sibling = siblings; sibling != siblingsEnd; ++sibling)
                if (std::abs(reinterpret_cast<const std::uint8_t*>(field->second) -
                             reinterpret_cast<const std::uint8_t*>(sibling->second)) < sameClassDistance)
                    offsets.insert(field->second->offset);
        return Game::Only(std::string(name).c_str(), offsets);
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

    Size Desktop()
    {
        return { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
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

namespace VirtualReality
{
    constexpr std::wstring_view noHeadsetOption = L"nohmd";

    SafetyHookInline hook;

    bool OnHasLaunchOption(const wchar_t* commandLine, const wchar_t* option)
    {
        return (option && option == noHeadsetOption) || hook.call<bool>(commandLine, option);
    }

    bool Install()
    {
        const auto checkOption = Game::Only("Launch option check", Game::CalledAfterLoading("48 8D 15 ? ? ? ?", noHeadsetOption));
        return Game::Hook(hook, checkOption, OnHasLaunchOption);
    }
}

namespace Intro
{
    struct Text
    {
        const wchar_t* characters;
        int length;
        int capacity;
    };

    struct TextList
    {
        Text* items;
        int count;
        int capacity;
    };

    constexpr std::wstring_view listName = L"StartupMovies";
    constexpr std::wstring_view logoPrefix = L"Bumper";

    SafetyHookInline hook;

    bool IsLogo(const Text& movie)
    {
        return movie.characters && std::wstring_view(movie.characters).starts_with(logoPrefix);
    }

    int OnReadList(void* config, const wchar_t* section, const wchar_t* key, TextList* list, const void* file)
    {
        const int count = hook.call<int>(config, section, key, list, file);
        if (!key || key != listName)
            return count;
        const std::span movies(list->items, list->count);
        const auto logos = std::ranges::stable_partition(movies, std::not_fn(IsLogo));
        list->count -= static_cast<int>(logos.size());
        SPDLOG_INFO("Skipped {} of {} startup movies.", logos.size(), count);
        return list->count;
    }

    bool Install()
    {
        if (!Settings::skipIntro)
            return true;
        const auto readList = Game::Only("Config list reader", Game::CalledAfterLoading("4C 8D 05 ? ? ? ?", listName));
        return Game::Hook(hook, readList, OnReadList);
    }
}

namespace Hud
{
    struct Point
    {
        float x;
        float y;

        bool operator==(const Point&) const = default;
    };

    struct CanvasLayout
    {
        Point position;
        Point size;
        Point anchorMinimum;
        Point anchorMaximum;
        Point alignment;

        bool operator==(const CanvasLayout&) const = default;
    };

    struct Color
    {
        float red;
        float green;
        float blue;
        float alpha;

        bool operator==(const Color&) const = default;
    };

    struct Fields
    {
        std::size_t slotParent;
        std::size_t slotContent;
        std::size_t slotLayout;
        std::size_t slotOrder;
        std::size_t widgetSlot;
        std::size_t widgetTranslation;
        std::size_t imageBrush;
        std::size_t imageColor;
        std::size_t brushSize;
        std::size_t brushResource;

        bool IsComplete() const
        {
            return slotParent && slotContent && slotLayout && slotOrder && widgetSlot && widgetTranslation && imageBrush &&
                   imageColor && brushSize && brushResource;
        }
    };

    constexpr float designWidth = 1920.0f;
    constexpr float designHeight = 1080.0f;
    constexpr CanvasLayout screenCanvas{ .size = { designWidth, designHeight } };
    constexpr Point topCenter{ 0.5f, 0.0f };
    constexpr Point screenCenter{ 0.5f, 0.5f };
    constexpr float menuPanelMinimumTop = 300.0f;

    constexpr std::size_t objectClass = 0x10;
    constexpr std::size_t objectOuter = 0x20;
    constexpr std::size_t canvasSlateWidget = 0x118;
    constexpr std::ptrdiff_t widgetSyncAfterRelease = 5;

    Fields fields{};
    SafetyHookInline slotHook;
    SafetyHookInline slotReleaseHook;
    SafetyHookInline imageHook;
    SafetyHookInline imageReleaseHook;
    void** movieTextureClass = nullptr;
    std::set<void*> imageTypes;
    std::set<void*> screenSlots;
    std::set<void*> edgeSlots;
    std::set<void*> blackBars;
    std::set<void*> movies;
    float screenAspect = originalAspect;

    bool IsMoviePlaying()
    {
        return !movies.empty();
    }

    float CanvasAspect()
    {
        return IsMoviePlaying() ? originalAspect : screenAspect;
    }

    float HudAspect()
    {
        const int layout = Settings::hudLayout;
        const bool isWide = screenAspect > originalAspect;
        if (layout == Settings::centered || (layout == Settings::centeredOnWideScreens && isWide))
            return originalAspect;
        return CanvasAspect();
    }

    Point CanvasSize(float aspect)
    {
        return { (std::max)(designWidth, designHeight * aspect), (std::max)(designHeight, designWidth / aspect) };
    }

    Point HudMargin()
    {
        const Point canvas = CanvasSize(CanvasAspect());
        const Point hud = CanvasSize(HudAspect());
        return { (canvas.x - hud.x) / 2.0f, (canvas.y - hud.y) / 2.0f };
    }

    bool IsMenuPanel(const CanvasLayout& layout)
    {
        return layout.anchorMinimum == topCenter && layout.anchorMaximum == topCenter && layout.alignment == topCenter &&
               layout.position.y >= menuPanelMinimumTop;
    }

    CanvasLayout AnchoredToCenter(CanvasLayout layout)
    {
        layout.anchorMinimum = screenCenter;
        layout.anchorMaximum = screenCenter;
        layout.position.y -= designHeight / 2.0f;
        return layout;
    }

    bool IsImage(void* widget)
    {
        return widget && imageTypes.contains(Field<void*>(widget, 0));
    }

    void* SlotOfUserWidgetRoot(void* rootWidget)
    {
        void* const widgetTree = Field<void*>(rootWidget, objectOuter);
        void* const userWidget = widgetTree ? Field<void*>(widgetTree, objectOuter) : nullptr;
        return userWidget ? Field<void*>(userWidget, fields.widgetSlot) : nullptr;
    }

    bool IsScreenCanvas(void* canvas)
    {
        return std::ranges::any_of(screenSlots, [&](void* slot) { return Field<void*>(slot, fields.slotContent) == canvas; });
    }

    bool IsOnScreenCanvas(void* slot)
    {
        constexpr int maxNesting = 8;
        void* const canvasSlotType = Field<void*>(slot, 0);
        for (int depth = 0; depth < maxNesting; ++depth)
        {
            void* const canvas = Field<void*>(slot, fields.slotParent);
            if (!canvas || IsScreenCanvas(canvas))
                return canvas != nullptr;
            slot = Field<void*>(canvas, fields.widgetSlot);
            if (!slot)
                slot = SlotOfUserWidgetRoot(canvas);
            if (!slot || Field<void*>(slot, 0) != canvasSlotType)
                return false;
        }
        return false;
    }

    bool IsAtScreenEdge(void* slot, const CanvasLayout& layout)
    {
        const bool isStretchedDown = layout.anchorMinimum.y != layout.anchorMaximum.y;
        const bool isStretchedAcross = layout.anchorMinimum.x != layout.anchorMaximum.x;
        if (isStretchedDown || (isStretchedAcross && IsImage(Field<void*>(slot, fields.slotContent))))
            return false;
        return IsOnScreenCanvas(slot);
    }

    CanvasLayout MovedInward(CanvasLayout layout)
    {
        const Point margin = HudMargin();
        const auto inward = [](float anchor) { return 1.0f - 2.0f * anchor; };
        layout.position.x += margin.x * inward(layout.anchorMinimum.x);
        layout.position.y += margin.y * inward(layout.anchorMinimum.y);
        if (layout.anchorMinimum.x != layout.anchorMaximum.x)
            layout.size.x += margin.x;
        return layout;
    }

    void SyncSlot(void* slot)
    {
        auto& layout = Field<CanvasLayout>(slot, fields.slotLayout);
        CanvasLayout adjusted = layout;
        if (layout == screenCanvas)
        {
            screenSlots.insert(slot);
            adjusted.size = CanvasSize(CanvasAspect());
        }
        else if (IsMenuPanel(layout))
            adjusted = AnchoredToCenter(layout);
        else if (IsAtScreenEdge(slot, layout))
        {
            edgeSlots.insert(slot);
            adjusted = MovedInward(layout);
        }
        const Temporary used(layout, adjusted);
        slotHook.call<void>(slot);
    }

    bool IsBlackBar(void* image)
    {
        constexpr Color black{ 0.0f, 0.0f, 0.0f, 1.0f };
        const Point moved = Field<Point>(image, fields.widgetTranslation);
        return Field<Color>(image, fields.imageColor) == black &&
               Field<Point>(image, fields.imageBrush + fields.brushSize) == Point{ designWidth, designHeight } &&
               (std::abs(moved.x) == designWidth || std::abs(moved.y) == designHeight);
    }

    bool IsMovie(void* image)
    {
        void* const resource = Field<void*>(image, fields.imageBrush + fields.brushResource);
        return resource && *movieTextureClass && Field<void*>(resource, objectClass) == *movieTextureClass;
    }

    void SyncBlackBar(void* image)
    {
        auto& color = Field<Color>(image, fields.imageColor);
        const Temporary used(color, IsMoviePlaying() ? color : Color{});
        imageHook.call<void>(image);
    }

    bool IsClosed(void* slot)
    {
        void* const canvas = Field<void*>(slot, fields.slotParent);
        return !canvas || !Field<void*>(canvas, canvasSlateWidget);
    }

    struct Fit
    {
        float canvasAspect = originalAspect;
        float hudAspect = originalAspect;
        bool moviePlaying = false;

        bool operator==(const Fit&) const = default;
    };

    void Refit()
    {
        static Fit used;
        const Fit wanted{ CanvasAspect(), HudAspect(), IsMoviePlaying() };
        if (std::exchange(used, wanted) == wanted)
            return;
        std::erase_if(screenSlots, IsClosed);
        std::erase_if(edgeSlots, IsClosed);
        for (const auto& slots : { screenSlots, edgeSlots })
            for (void* const slot : slots)
                SyncSlot(slot);
        for (void* const bar : blackBars)
            SyncBlackBar(bar);
        SPDLOG_INFO("UI aspect {:.3f}, HUD aspect {:.3f}, movie playing {}.", wanted.canvasAspect, wanted.hudAspect,
                    wanted.moviePlaying);
    }

    void Update(Size screen)
    {
        screenAspect = screen.Aspect();
        if (slotHook)
            Refit();
    }

    void OnSlotRelease(void* slot, bool releaseChildren)
    {
        screenSlots.erase(slot);
        edgeSlots.erase(slot);
        slotReleaseHook.call<void>(slot, releaseChildren);
    }

    void OnImageSync(void* image)
    {
        imageTypes.insert(Field<void*>(image, 0));
        if (IsBlackBar(image))
        {
            blackBars.insert(image);
            return SyncBlackBar(image);
        }
        if (IsMovie(image))
            movies.insert(image);
        imageHook.call<void>(image);
        Refit();
    }

    void OnImageRelease(void* image, bool releaseChildren)
    {
        blackBars.erase(image);
        movies.erase(image);
        imageReleaseHook.call<void>(image, releaseChildren);
        Refit();
    }

    Fields FindFields()
    {
        using Reflection::Offset;
        return { .slotParent = Offset("Parent", "Content"),
                 .slotContent = Offset("Content", "Parent"),
                 .slotLayout = Offset("LayoutData", "ZOrder"),
                 .slotOrder = Offset("ZOrder", "LayoutData"),
                 .widgetSlot = Offset("Slot", "RenderTransformPivot"),
                 .widgetTranslation = Offset("RenderTransform", "RenderTransformPivot"),
                 .imageBrush = Offset("Brush", "BrushDelegate"),
                 .imageColor = Offset("ColorAndOpacity", "BrushDelegate"),
                 .brushSize = Offset("ImageSize", "DrawAs"),
                 .brushResource = Offset("ResourceObject", "DrawAs") };
    }

    struct SlotFunctions
    {
        std::uint8_t* release = nullptr;
        std::uint8_t* sync = nullptr;

        auto operator<=>(const SlotFunctions&) const = default;
    };

    SlotFunctions FindSlotFunctions()
    {
        constexpr std::size_t layoutLoadReach = 0x30;
        const auto content = static_cast<std::uint8_t>(fields.slotContent);
        const auto layout = static_cast<std::uint8_t>(fields.slotLayout);
        const Game::Pattern releaseContent{ "48 8B 49", Game::Exactly(content), "48 85 C9 74 ? 48 8B 01 FF 90" };
        const Game::Pattern loadLayout{ "0F 10 ?", Game::Exactly(layout) };
        const Game::Pattern loadOrder{ "8B ?", Game::Exactly(static_cast<std::uint8_t>(fields.slotOrder)) };
        std::set<SlotFunctions> found;
        for (std::uint8_t* const match : releaseContent.FindAll(Game::code))
        {
            const std::ptrdiff_t releaseIndex = Field<std::uint32_t>(match, releaseContent.bytes.size()) / sizeof(void*);
            std::uint8_t* const release = Game::FunctionStart(match);
            for (std::uint8_t** const entry : release ? Game::VirtualTableEntries(release) : std::vector<std::uint8_t**>{})
            {
                std::uint8_t* const sync = entry[1];
                if (Game::IsCode(sync, layoutLoadReach) && loadLayout.IsIn({ sync, layoutLoadReach }) &&
                    loadOrder.IsIn(Game::FunctionAt(sync)) && Game::IsCode(entry[-releaseIndex], 1))
                    found.insert({ release, sync });
            }
        }
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Canvas slot functions: {} candidates.", found.size());
            return {};
        }
        SPDLOG_INFO("Canvas slot release at game+0x{:X}, sync at game+0x{:X}.", Game::Offset(found.begin()->release),
                    Game::Offset(found.begin()->sync));
        return *found.begin();
    }

    std::uint8_t* FindImageSync()
    {
        const Game::Pattern loadColor{ "0F 10 86", Game::Exactly(static_cast<std::uint32_t>(fields.imageColor)),
                                       "44 88 B5 ? ? ? ? 48 8D 95" };
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const match : loadColor.FindAll(Game::code))
            if (std::uint8_t* const start = Game::FunctionStart(match); start && !Game::VirtualTableEntries(start).empty())
                functions.insert(start);
        return Game::Only("Image sync", functions);
    }

    std::uint8_t* FindImageRelease(std::uint8_t* imageSync)
    {
        std::set<std::uint8_t*> functions;
        for (std::uint8_t** const entry : Game::VirtualTableEntries(imageSync))
            if (Game::IsCode(entry[-widgetSyncAfterRelease], 1))
                functions.insert(entry[-widgetSyncAfterRelease]);
        return Game::Only("Image release", functions);
    }

    void** FindMovieTextureClass()
    {
        const Game::Pattern loadClass("48 8B 05 ? ? ? ? 48 85 C0 0F 85");
        std::set<std::uint8_t*> classes;
        for (std::uint8_t* const load : Game::TextLoads("48 8D 15 ? ? ? ?", L"MediaTexture"))
            for (std::uint8_t* const match : loadClass.FindAll(Game::FunctionAt(load)))
                classes.insert(Game::RipRelativeTarget(match + 3));
        return reinterpret_cast<void**>(Game::Only("Movie texture class", classes));
    }

    bool Install()
    {
        fields = FindFields();
        movieTextureClass = FindMovieTextureClass();
        if (!fields.IsComplete() || !movieTextureClass)
            return false;
        const SlotFunctions slot = FindSlotFunctions();
        std::uint8_t* const imageSync = FindImageSync();
        std::uint8_t* const imageRelease = imageSync ? FindImageRelease(imageSync) : nullptr;
        if (!slot.sync || !imageRelease)
            return false;
        return Game::Hook(slotReleaseHook, slot.release, OnSlotRelease) &&
               Game::Hook(imageReleaseHook, imageRelease, OnImageRelease) &&
               Game::Hook(imageHook, imageSync, OnImageSync) && Game::Hook(slotHook, slot.sync, SyncSlot);
    }
}

namespace Camera
{
    constexpr std::uint8_t constrainAspectRatio = 1;
    constexpr std::uint8_t maintainXFov = 1;

    struct Layout
    {
        std::uint8_t* projection = nullptr;
        std::size_t fov = 0;
        std::size_t flags = 0;
        std::size_t viewRect = 0;

        auto operator<=>(const Layout&) const = default;
    };

    Layout layout;
    SafetyHookInline hook;

    float WidenedFov(float fov, float widening)
    {
        constexpr float maxFov = 170.0f;
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float scaled = (std::min)(fov * Settings::fovMultiplier, maxFov);
        return (std::min)(std::atan(std::tan(scaled * halfRadians) * widening) / halfRadians, maxFov);
    }

    void OnCalculateProjection(void* view, const std::uint8_t* axis, void* viewport, void* data)
    {
        const RECT rect = Field<RECT>(data, layout.viewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());
        if (!screen.IsValid())
            return hook.call<void>(view, axis, viewport, data);
        Hud::Update(screen);

        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<std::uint8_t>(view, layout.flags);
        const Temporary fullScreen(flags, static_cast<std::uint8_t>(flags & ~constrainAspectRatio));
        const Temporary newFov(fov, WidenedFov(fov, (std::max)(1.0f, screen.Aspect() / originalAspect)));
        hook.call<void>(view, &maintainXFov, viewport, data);
    }

    Layout FindLayout(std::size_t fov)
    {
        constexpr std::size_t maxStartDistance = 0x40;
        constexpr std::size_t searchedLength = 0x200;
        const Game::Pattern testConstrainFlag("F6 41 ? 01");
        const Game::Pattern loadAndLimitFov{ "F3 0F 10 ?", Game::Exactly(static_cast<std::uint8_t>(fov)), "F3 0F 5F" };
        const Game::Pattern compareAxisByPointer("80 3A 02");
        const Game::Pattern subtractRectLeft("41 2B 81");
        std::set<Layout> found;
        for (std::uint8_t* const test : testConstrainFlag.FindAll(Game::code))
        {
            std::uint8_t* const start = Game::FunctionStart(test);
            if (!start || test - start > maxStartDistance || !Game::IsCode(start, searchedLength))
                continue;
            const Game::Bytes body{ start, searchedLength };
            const auto rectLoads = subtractRectLeft.FindAll(body);
            if (loadAndLimitFov.IsIn(body) && compareAxisByPointer.IsIn(body) && !rectLoads.empty())
                found.insert({ start, fov, test[2], Field<std::uint32_t>(rectLoads.front(), subtractRectLeft.bytes.size()) });
        }
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Camera projection: {} candidates.", found.size());
            return {};
        }
        const Layout& only = *found.begin();
        SPDLOG_INFO("Camera projection at game+0x{:X}: FOV +0x{:X}, flags +0x{:X}, view rect +0x{:X}.",
                    Game::Offset(only.projection), only.fov, only.flags, only.viewRect);
        return only;
    }

    bool Install()
    {
        const std::size_t fov = Reflection::Offset("FOV", "OrthoWidth");
        layout = fov ? FindLayout(fov) : Layout{};
        return Game::Hook(hook, layout.projection, OnCalculateProjection);
    }
}

void InstallHooks()
{
    Reflection::Load();
    const bool vrOff = VirtualReality::Install();
    const bool introSkipped = Intro::Install();
    const bool resolutionKept = Resolution::Install();
    const bool hudFitted = Hud::Install();
    const bool cameraFixed = Camera::Install();
    SPDLOG_INFO("VR off {}, intro skip {}, resolution {}, HUD {}, camera {}.", vrOff, introSkipped, resolutionKept,
                hudFitted, cameraFixed);
    if (!hudFitted || !cameraFixed)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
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
    Game::Load();
    if (Game::IsUnpacked())
        InstallHooks();
    else if (const HANDLE thread = CreateThread(nullptr, 0, InstallWhenUnpacked, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
