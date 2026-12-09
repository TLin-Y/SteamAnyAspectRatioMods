#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <initializer_list>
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
constexpr wchar_t gameExecutable[] = L"AceCombat8.exe";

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

    std::filesystem::path file;
    std::atomic<float> fovMultiplier = 1.0f;
    Size customResolution;
    bool fixHud = true;
    float hudAspect = originalAspect;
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
        SPDLOG_INFO("Resolution {}x{} (0 = in-game), FOV multiplier {:.2f}.", customResolution.width,
                    customResolution.height, fovMultiplier.load());
    }

    void Load(const std::filesystem::path& ini)
    {
        file = ini;
        loadedWriteTime = WriteTime();
        SPDLOG_INFO("{} {}.{}.{}", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        Read();
        wchar_t text[8]{};
        GetPrivateProfileStringW(L"HUD", L"Fix", L"true", text, static_cast<DWORD>(std::size(text)), file.c_str());
        fixHud = _wcsicmp(text, L"false") != 0 && _wcsicmp(text, L"0") != 0;
        GetPrivateProfileStringW(L"HUD", L"AspectRatio", L"16:9", text, static_cast<DWORD>(std::size(text)),
                                 file.c_str());
        wchar_t* rest = nullptr;
        float aspect = std::wcstof(text, &rest);
        if (*rest == L':')
            aspect /= std::wcstof(rest + 1, nullptr);
        hudAspect = std::isfinite(aspect) && aspect > originalAspect ? aspect : originalAspect;
        SPDLOG_INFO("HUD fix {}, HUD aspect {:.3f}.", fixHud, hudAspect);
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
    std::vector<Bytes> writable;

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
            const Bytes bytes{ base + section.VirtualAddress, section.Misc.VirtualSize };
            (isCode ? code : data).push_back(bytes);
            if (!isCode && (section.Characteristics & IMAGE_SCN_MEM_WRITE))
                writable.push_back(bytes);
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
        std::size_t axisOverrideEnabled = 0;
        std::size_t axisOverride = 0;

        bool IsSupported() const { return fov && aspect > fov && flags > aspect && constrainAspectBit; }
    };

    enum Axis : std::uint8_t
    {
        maintainYFov = 0,
        maintainXFov = 1,
        majorAxisFov = 2,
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
                    for (std::uint8_t* entry = last - tableLength; entry < last + tableLength; entry += sizeof(void*))
                        if (Game::Contains(Game::image, entry, sizeof(void*) + format.bitSetterField))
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

    float WidenedFov(float fov, float widening)
    {
        constexpr float maxFov = 170.0f;
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float scaled = (std::min)(fov * Settings::fovMultiplier, maxFov);
        return (std::min)(std::atan(std::tan(scaled * halfRadians) * widening) / halfRadians, maxFov);
    }

    bool KeepsWidth(void* view, std::uint8_t axisConstraint, Size screen)
    {
        if (Field<bool>(view, layout.axisOverrideEnabled))
            axisConstraint = Field<std::uint8_t>(view, layout.axisOverride);
        return axisConstraint == maintainXFov || (axisConstraint == majorAxisFov && screen.width > screen.height);
    }

    void OnCalculateProjection(void* view, std::uint8_t axisConstraint, void* rectangle, void* data)
    {
        constexpr std::size_t dataViewRect = 0x120;
        const RECT rect = Field<RECT>(data, dataViewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());
        if (!screen.IsValid())
            return hook.call<void>(view, axisConstraint, rectangle, data);

        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<std::uint8_t>(view, layout.flags);
        const float screenAspect = screen.Aspect();
        if (flags & layout.constrainAspectBit)
        {
            const float cameraAspect = Field<float>(view, layout.aspect);
            if (cameraAspect < 0.1f || cameraAspect > 10.0f)
                return hook.call<void>(view, axisConstraint, rectangle, data);
            const Temporary newFov(fov, WidenedFov(fov, (std::max)(1.0f, screenAspect / cameraAspect)));
            const Temporary newFlags(flags, static_cast<std::uint8_t>(flags & ~layout.constrainAspectBit));
            const Temporary keepWidth(Field<bool>(view, layout.axisOverrideEnabled), false);
            return hook.call<void>(view, maintainXFov, rectangle, data);
        }

        const float widening = KeepsWidth(view, axisConstraint, screen) ? screenAspect / originalAspect
                                                                         : originalAspect / screenAspect;
        const Temporary newFov(fov, WidenedFov(fov, (std::max)(1.0f, widening)));
        hook.call<void>(view, axisConstraint, rectangle, data);
    }

    bool FindAxisOverride(std::uint8_t* function)
    {
        constexpr std::size_t searchedLength = 0x200;
        constexpr std::size_t maxCompareDistance = 16;
        const Game::Pattern skipIntLoad("74 03 8B ? ?");
        const Game::Pattern skipByteLoad("74 04 0F B6 ? ?");
        std::set<std::pair<std::size_t, std::size_t>> found;
        for (const Game::Pattern* skipLoad : { &skipIntLoad, &skipByteLoad })
            for (std::uint8_t* const jump : skipLoad->FindAll({ function, searchedLength }))
            {
                const std::uint8_t modrm = jump[skipLoad->bytes.size() - 2];
                const std::uint8_t offset = jump[skipLoad->bytes.size() - 1];
                if ((modrm & 0xC0) != 0x40 || (modrm & 7) == 4 || offset <= layout.aspect ||
                    offset + sizeof(std::uint32_t) >= layout.flags)
                    continue;
                const std::uint8_t compare[] = { 0x80, static_cast<std::uint8_t>(0x78 | (modrm & 7)),
                                                 static_cast<std::uint8_t>(offset + sizeof(std::uint32_t)), 0x00 };
                for (std::size_t distance = sizeof(compare); distance <= maxCompareDistance; ++distance)
                    if (std::equal(std::begin(compare), std::end(compare), jump - distance))
                        found.emplace(compare[2], offset);
            }
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Axis override: {} candidate(s).", found.size());
            return false;
        }
        layout.axisOverrideEnabled = found.begin()->first;
        layout.axisOverride = found.begin()->second;
        SPDLOG_INFO("Axis override +0x{:X}, value +0x{:X}.", layout.axisOverrideEnabled, layout.axisOverride);
        return true;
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
        return FindAxisOverride(*functions.begin()) ? *functions.begin() : nullptr;
    }

    bool Install()
    {
        return Game::Hook(hook, FindProjectionFunction(), OnCalculateProjection);
    }
}

namespace Names
{
    constexpr std::size_t classOffset = 0x10;
    constexpr std::size_t nameOffset = 0x18;
    constexpr std::size_t outerOffset = 0x20;
    constexpr int maxOuterDepth = 8;

    std::uint8_t* const* blocks = nullptr;
    bool searched = false;

    bool IsFirstBlock(const std::uint8_t* block)
    {
        __try
        {
            return std::memcmp(block + 2, "None", 4) == 0 && std::memcmp(block + 8, "ByteProperty", 12) == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool Find()
    {
        constexpr std::uintptr_t lowestAddress = 0x10000;
        constexpr std::uintptr_t highestAddress = 0x7FFFFFFF0000;
        searched = true;
        for (const Game::Bytes section : Game::writable)
            for (std::size_t offset = 0; offset + sizeof(void*) <= section.size(); offset += sizeof(void*))
            {
                const auto block = Field<std::uint8_t*>(section.data(), offset);
                const auto address = reinterpret_cast<std::uintptr_t>(block);
                if (address >= lowestAddress && address < highestAddress && address % sizeof(void*) == 0 &&
                    !Game::Contains(Game::image, block, 1) && IsFirstBlock(block))
                {
                    blocks = reinterpret_cast<std::uint8_t* const*>(section.data() + offset);
                    SPDLOG_INFO("Name table at game+0x{:X}.", Game::Offset(blocks));
                    return true;
                }
            }
        SPDLOG_ERROR("Name table not found.");
        return false;
    }

    std::string_view Of(const void* object)
    {
        const auto index = Field<std::uint32_t>(const_cast<void*>(object), nameOffset);
        const std::uint8_t* const entry = blocks[index >> 16] + (index & 0xFFFF) * sizeof(std::uint16_t);
        const auto header = Field<std::uint16_t>(const_cast<std::uint8_t*>(entry), 0);
        if (header & 1)
            return {};
        return { reinterpret_cast<const char*>(entry + sizeof(header)), static_cast<std::size_t>(header >> 6) };
    }

    bool IsInWidget(void* object, std::string_view classPrefix)
    {
        if (!blocks && (searched || !Find()))
            return false;
        for (int depth = 0; object && depth < maxOuterDepth; ++depth)
        {
            if (Of(Field<void*>(object, classOffset)).starts_with(classPrefix))
                return true;
            object = Field<void*>(object, outerOffset);
        }
        return false;
    }
}

namespace Hud
{
    constexpr float maxAspect = 32.0f / 9.0f;

    std::size_t InstructionLength(std::uint8_t modrm)
    {
        constexpr std::size_t registerForm = 4;
        constexpr std::size_t ripForm = 8;
        if ((modrm & 0xC0) == 0xC0)
            return registerForm;
        return (modrm & 0xC7) == 0x05 ? ripForm : 0;
    }

    void Nop(std::uint8_t* address, std::size_t size)
    {
        DWORD protection = 0;
        VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &protection);
        std::fill_n(address, size, std::uint8_t{ 0x90 });
        VirtualProtect(address, size, protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), address, size);
    }

    struct alignas(16) Margin
    {
        float left, top, right, bottom;
    };

    struct Anchors
    {
        double minX, minY, maxX, maxY, alignX, alignY;
    };

    constexpr Margin designFrame{ 0.0f, 0.0f, 3840.0f, 2160.0f };
    constexpr std::string_view hudWidgetPrefix = "WBP_HUD_";
    constexpr std::string_view frameName = "MainCanvas";

    struct alignas(16) Translation
    {
        double x, y;
    };

    struct MaskedPart
    {
        std::string_view name;
        Margin layout;
        double anchorX;
        double anchorY;
        float direction;
    };

    constexpr MaskedPart maskedParts[] = {
        { "MIniMapCanvas", { 196.0f, -112.0f, 940.0f, 940.0f }, 0.0, 1.0, -1.0f },
        { "CanvasPanel_ComPortrait", { -616.0f, 180.0f, 420.0f, 532.0f }, 1.0, 0.0, 1.0f },
    };

    SafetyHookInline setOffsetsHook;
    std::size_t layoutOffset = 0;
    std::size_t translationOffset = 0;
    void (*updateRenderTransform)(void*) = nullptr;

    void* Content(void* slot)
    {
        return Field<void*>(slot, layoutOffset - sizeof(void*));
    }

    const Anchors& AnchorsOf(void* slot)
    {
        return Field<Anchors>(slot, layoutOffset + sizeof(Margin));
    }

    bool IsSame(const Margin& a, const Margin& b)
    {
        return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    }

    bool IsNamed(void* slot, std::string_view name)
    {
        void* const content = Content(slot);
        return content && Names::IsInWidget(slot, hudWidgetPrefix) && Names::Of(content) == name;
    }

    bool IsFrame(void* slot, const Margin& value)
    {
        const Anchors& anchors = AnchorsOf(slot);
        return IsSame(value, designFrame) && anchors.minX == 0.5 && anchors.minY == 0.5 && anchors.maxX == 0.5 &&
               anchors.maxY == 0.5 && anchors.alignX == 0.5 && anchors.alignY == 0.5 && IsNamed(slot, frameName);
    }

    const MaskedPart* MaskedPartOf(void* slot, const Margin& value)
    {
        const Anchors& anchors = AnchorsOf(slot);
        for (const MaskedPart& part : maskedParts)
            if (IsSame(value, part.layout) && anchors.minX == part.anchorX && anchors.maxX == part.anchorX &&
                anchors.minY == part.anchorY && anchors.maxY == part.anchorY && IsNamed(slot, part.name))
                return &part;
        return nullptr;
    }

    float WidenedFrameWidth(Size screen)
    {
        const float aspect = (std::min)(Settings::hudAspect, screen.Aspect());
        return (std::max)(designFrame.right, designFrame.bottom * aspect);
    }

    void OnSetOffsets(void* slot, const Margin* offsets)
    {
        const Size screen = Resolution::screen;
        if (!screen.IsValid())
            return setOffsetsHook.call<void>(slot, offsets);
        const float width = WidenedFrameWidth(screen);
        Margin changed = *offsets;
        if (const MaskedPart* const part = MaskedPartOf(slot, *offsets))
        {
            const float shift = part->direction * (width - designFrame.right) / 2;
            changed.left += shift;
            setOffsetsHook.call<void>(slot, &changed);
            Field<Translation>(Content(slot), translationOffset).x -= shift;
            return updateRenderTransform(Content(slot));
        }
        if (IsFrame(slot, *offsets))
            changed.right = width;
        setOffsetsHook.call<void>(slot, &changed);
    }

    std::vector<std::uint8_t*> NativeFinalCalls(std::string_view functionName);

    bool FindRenderTranslation()
    {
        constexpr std::size_t storeLength = 7;
        std::set<std::pair<std::uint8_t*, std::size_t>> found;
        for (std::uint8_t* const call : NativeFinalCalls("SetRenderTranslation"))
        {
            std::uint8_t* const store = call - storeLength;
            if (store[0] == 0x0F && store[1] == 0x11 && (store[2] & 0xC0) == 0x80 && (store[2] & 7) != 4)
                found.emplace(Game::RipRelativeTarget(call + 1), Field<std::uint32_t>(store, 3));
        }
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Widget::SetRenderTranslation: {} candidate(s).", found.size());
            return false;
        }
        updateRenderTransform = reinterpret_cast<void (*)(void*)>(found.begin()->first);
        translationOffset = found.begin()->second;
        SPDLOG_INFO("Widget render translation +0x{:X}, update at game+0x{:X}.", translationOffset,
                    Game::Offset(found.begin()->first));
        return true;
    }

    std::vector<std::uint8_t*> NativeFinalCalls(std::string_view functionName)
    {
        constexpr std::size_t maxThunkLength = 0x200;
        constexpr std::size_t callLength = 5;
        constexpr std::uint8_t ret = 0xC3;
        constexpr std::uint8_t call = 0xE8;
        std::string text(1, '\0');
        text.append(functionName);
        text.push_back('\0');
        std::vector<std::uint8_t*> calls;
        for (std::uint8_t* const match : Game::Pattern(text.data(), text.size()).FindAll(Game::data))
        {
            const std::uint8_t* const name = match + 1;
            for (std::uint8_t* const entry : Game::Pattern(&name, sizeof(name)).FindAll(Game::data))
            {
                std::uint8_t* const thunk = Field<std::uint8_t*>(entry, sizeof(void*));
                if (!Game::IsCode(thunk, maxThunkLength))
                    continue;
                std::uint8_t* const end = std::find(thunk, thunk + maxThunkLength, ret);
                for (std::uint8_t* byte = end - callLength; byte >= thunk; --byte)
                    if (*byte == call && Game::IsCode(Game::RipRelativeTarget(byte + 1), 1))
                    {
                        calls.push_back(byte);
                        break;
                    }
            }
        }
        return calls;
    }

    std::uint8_t* FindSetOffsets()
    {
        constexpr std::size_t storeSearchLength = 0x20;
        const Game::Pattern storeOffsets("0F ? 02 0F 11 41 ?");
        std::set<std::pair<std::uint8_t*, std::size_t>> found;
        for (std::uint8_t* const call : NativeFinalCalls("SetOffsets"))
        {
            std::uint8_t* const target = Game::RipRelativeTarget(call + 1);
            if (!Game::IsCode(target, storeSearchLength))
                continue;
            for (std::uint8_t* const store : storeOffsets.FindAll({ target, storeSearchLength }))
                if (store[1] == 0x10 || store[1] == 0x28)
                    found.emplace(target, store[6]);
        }
        if (found.size() != 1)
        {
            SPDLOG_ERROR("CanvasPanelSlot::SetOffsets: {} candidate(s).", found.size());
            return nullptr;
        }
        layoutOffset = found.begin()->second;
        SPDLOG_INFO("CanvasPanelSlot::SetOffsets at game+0x{:X}, layout +0x{:X}.", Game::Offset(found.begin()->first),
                    layoutOffset);
        return found.begin()->first;
    }

    bool InstallFrame()
    {
        return Settings::hudAspect <= originalAspect ||
               (FindRenderTranslation() && Game::Hook(setOffsetsHook, FindSetOffsets(), OnSetOffsets));
    }

    bool Install()
    {
        if (!InstallFrame())
            return false;
        const Game::Pattern divideMinMax("F3 0F 5E ? F3 0F 5D ? ? ? ? ? F3 0F 5F ?");
        std::vector<std::pair<std::uint8_t*, std::size_t>> clamps;
        for (std::uint8_t* const divide : divideMinMax.FindAll(Game::code))
        {
            std::uint8_t* const min = divide + 4;
            std::uint8_t* const max = min + 8;
            const std::uint8_t reg = divide[3] & 0x38;
            if ((divide[3] & 0xC0) != 0xC0 || min[3] != (reg | 0x05) || (max[3] & 0x38) != reg ||
                !Game::IsCode(max, 8))
                continue;
            const auto limit = reinterpret_cast<const float*>(Game::RipRelativeTarget(min + 4));
            const std::size_t maxLength = InstructionLength(max[3]);
            if (maxLength && Game::Contains(Game::image, limit, sizeof(float)) && *limit == maxAspect)
                clamps.emplace_back(min, 8 + maxLength);
        }
        if (clamps.empty())
        {
            SPDLOG_ERROR("HUD aspect clamp not found.");
            return false;
        }
        for (const auto& [address, size] : clamps)
        {
            SPDLOG_INFO("HUD aspect clamp at game+0x{:X} removed.", Game::Offset(address));
            Nop(address, size);
        }
        return true;
    }
}

DWORD WINAPI Setup(void*)
{
    Game::Load();
    const bool requestsHooked = Resolution::Install();
    const bool cameraHooked = Camera::Install();
    const bool hudFixed = !Settings::fixHud || Hud::Install();
    if (!requestsHooked || !cameraHooked || !hudFixed)
    {
        SPDLOG_ERROR("Unsupported game version (resolution {}, camera {}, HUD {}).", requestsHooked, cameraHooked,
                     hudFixed);
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
    SPDLOG_INFO("Hooks installed.");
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
