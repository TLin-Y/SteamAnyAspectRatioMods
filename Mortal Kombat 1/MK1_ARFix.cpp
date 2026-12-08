#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <initializer_list>
#include <numbers>
#include <optional>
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

constexpr wchar_t gameExecutable[] = L"MK12.exe";
constexpr float originalAspect = 16.0f / 9.0f;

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
    constexpr ULONGLONG reloadIntervalMilliseconds = 1000;

    std::filesystem::path file;
    std::atomic<float> fovMultiplier = 1.0f;
    std::atomic<bool> hudFix = true;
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

    bool ReadHudFix()
    {
        wchar_t text[16]{};
        GetPrivateProfileStringW(L"HUD", L"HUDFix", L"1", text, static_cast<DWORD>(std::size(text)), file.c_str());
        const std::wstring_view value = text;
        return value != L"0" && _wcsicmp(text, L"false") != 0;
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
        hudFix = ReadHudFix();
        SPDLOG_INFO("FOV multiplier {:.2f}, HUD fix {}.", fovMultiplier.load(), hudFix.load());
    }

    void Load(const std::filesystem::path& ini)
    {
        file = ini;
        loadedWriteTime = WriteTime();
        SPDLOG_INFO("{} {}.{}.{}", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        Read();
    }

    void ReloadWhenChanged()
    {
        static ULONGLONG nextCheck = 0;
        if (GetTickCount64() < nextCheck)
            return;
        nextCheck = GetTickCount64() + reloadIntervalMilliseconds;
        const FILETIME time = WriteTime();
        if (CompareFileTime(&time, &loadedWriteTime) == 0)
            return;
        loadedWriteTime = time;
        Read();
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

        std::uint8_t* FindFirst(Bytes area) const
        {
            const auto found = FindAll(area);
            return found.empty() ? nullptr : found.front();
        }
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

    template <typename Replacement>
    bool Hook(SafetyHookInline& hook, std::uint8_t* function, Replacement replacement)
    {
        if (function)
            hook = safetyhook::create_inline(function, replacement, SafetyHookInline::StartDisabled);
        return hook && hook.enable();
    }
}

namespace Camera
{
    struct PropertyFormat
    {
        std::size_t offsetField;
        std::size_t bitSetterField;
    };

    constexpr PropertyFormat propertyFormats[] = { { 0x24, 0x30 }, { 0x38, 0x48 }, { 0x32, 0x38 } };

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
        std::size_t projectionMode = 0;
        std::size_t viewRect = 0;

        bool IsSupported() const
        {
            return fov && aspect > fov && flags > aspect && projectionMode > flags && constrainAspectBit;
        }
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
        else if (property.IsNamed("ProjectionMode"))
            found.projectionMode = property.Offset();
        else if (property.IsNamed("bConstrainAspectRatio") && Game::IsCode(setter, setBit.bytes.size()) &&
                 !setBit.FindAll({ const_cast<std::uint8_t*>(setter), setBit.bytes.size() }).empty())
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

    struct Projection
    {
        std::uint8_t* function = nullptr;
        std::size_t viewRect = 0;
    };

    std::vector<Projection> FindProjectionFunctions()
    {
        constexpr std::size_t maxStartDistance = 0x100;
        constexpr std::size_t searchedLength = 0x500;
        constexpr std::size_t extentsCallWindow = 0x40;
        const Game::Pattern testConstrainAspect{ 0xF6, Game::Pattern::anyByte, static_cast<int>(layout.flags),
                                                 layout.constrainAspectBit };
        const Game::Pattern limitFov{ 0xF3, 0x0F, 0x5F, Game::Pattern::anyByte, static_cast<int>(layout.fov) };
        const Game::Pattern axisByValue("80 FA 02");
        const Game::Pattern loadAspect{ 0xF3, 0x0F, 0x10, Game::Pattern::anyByte, static_cast<int>(layout.aspect) };
        const Game::Pattern addToRect("49 81 C1 ? ? 00 00 E8");
        std::vector<Projection> functions;
        for (std::uint8_t* const test : testConstrainAspect.FindAll(Game::code))
        {
            std::uint8_t* const start = Game::FunctionStart(test);
            if (!start || start > test || test - start > maxStartDistance || !Game::IsCode(start, searchedLength) ||
                std::ranges::any_of(functions, [&](const Projection& known) { return known.function == start; }))
                continue;
            const Game::Bytes body{ start, searchedLength };
            std::uint8_t* const aspectLoad = loadAspect.FindFirst({ test, extentsCallWindow });
            std::uint8_t* const rectOffset = aspectLoad ? addToRect.FindFirst({ aspectLoad, extentsCallWindow }) : nullptr;
            if (!rectOffset || limitFov.FindAll(body).empty() || axisByValue.FindAll(body).empty())
                continue;
            functions.push_back({ start, Field<std::uint32_t>(rectOffset, 3) });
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

    std::optional<float> DesignAspect(void* view, bool isConstrained)
    {
        constexpr std::uint8_t perspective = 0;
        constexpr float minAspect = 0.1f;
        constexpr float maxAspect = 10.0f;
        const float aspect = Field<float>(view, layout.aspect);
        if (Field<std::uint8_t>(view, layout.projectionMode) != perspective || aspect < minAspect || aspect > maxAspect)
            return std::nullopt;
        return isConstrained ? aspect : (std::max)(aspect, originalAspect);
    }

    void OnCalculateProjection(void* view, std::uint8_t axisConstraint, void* viewport, void* data)
    {
        constexpr std::uint8_t maintainXFov = 1;
        Settings::ReloadWhenChanged();
        const RECT rect = Field<RECT>(data, layout.viewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<std::uint8_t>(view, layout.flags);
        const bool isConstrained = (flags & layout.constrainAspectBit) != 0;
        const std::optional<float> designAspect = DesignAspect(view, isConstrained);
        if (!screen.IsValid() || !designAspect)
            return hook.call<void>(view, axisConstraint, viewport, data);
        const Temporary newFov(fov, HorPlusFov(fov, *designAspect, screen.Aspect()));
        const Temporary newFlags(flags, static_cast<std::uint8_t>(flags & ~layout.constrainAspectBit));
        hook.call<void>(view, maintainXFov, viewport, data);
    }

    std::uint8_t* FindProjectionFunction()
    {
        layout = FindLayout();
        const auto functions = layout.IsSupported() ? FindProjectionFunctions() : std::vector<Projection>{};
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("Camera FOV +0x{:X}, aspect +0x{:X}, flags +0x{:X}; {} projection candidate(s).", layout.fov,
                         layout.aspect, layout.flags, functions.size());
            return nullptr;
        }
        layout.viewRect = functions.front().viewRect;
        SPDLOG_INFO("Camera FOV +0x{:X}, aspect +0x{:X}, flags +0x{:X}, view rect +0x{:X}; projection at game+0x{:X}.",
                    layout.fov, layout.aspect, layout.flags, layout.viewRect, Game::Offset(functions.front().function));
        return functions.front().function;
    }

    bool Install()
    {
        return Game::Hook(hook, FindProjectionFunction(), OnCalculateProjection);
    }
}

namespace Interface
{
    struct Viewport
    {
        int bufferWidth;
        int bufferHeight;
        int left;
        int top;
        int width;
        int height;
        int scissor[4];
        unsigned flags;
        float scale;
        float aspect;
    };
    static_assert(sizeof(Viewport) == 0x34);

    constexpr std::size_t maxNameLength = 96;
    constexpr std::size_t namePath[] = { 0x18, 0x188, 0x80 };

    SafetyHookInline hook;

    void* ReadPointer(void* at)
    {
        __try
        {
            return *static_cast<void**>(at);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    bool CopyText(const char* from, char (&to)[maxNameLength])
    {
        __try
        {
            for (std::size_t i = 0; i + 1 < maxNameLength; ++i)
            {
                to[i] = from[i];
                if (from[i] == '\0')
                    return true;
            }
            return false;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    std::string MovieName(void* movie)
    {
        void* level = movie;
        for (const std::size_t offset : namePath)
            level = level ? ReadPointer(static_cast<std::uint8_t*>(level) + offset) : nullptr;
        char text[maxNameLength]{};
        if (!level || !CopyText(static_cast<const char*>(level), text))
            return {};
        std::string_view name = text;
        if (const auto quote = name.find('"'); quote != std::string_view::npos)
            name.remove_prefix(quote + 1);
        return std::string(name.substr(0, name.find('.')));
    }

    enum class Fit
    {
        stock,
        cover,
        top,
        bottomAndCentred,
    };

    Fit FitFor(std::string_view movie)
    {
        if (movie == "ui_LetterBox")
            return Fit::cover;
        if (!Settings::hudFix)
            return Fit::stock;
        if (movie == "ui_HUD_Health" || movie == "ui_HUD_HealthTop")
            return Fit::top;
        if (movie == "ui_HUD_SuperMeter")
            return Fit::bottomAndCentred;
        return Fit::stock;
    }

    Viewport Fitted(const Viewport& view, Fit fit)
    {
        Viewport fitted = view;
        const int stageWidth = view.height * 16 / 9;
        const int stageHeight = view.width * 9 / 16;
        const bool isNarrow = stageHeight < view.height;
        if (isNarrow && fit == Fit::cover)
        {
            fitted.width = stageWidth;
            fitted.left = view.left + (view.width - stageWidth) / 2;
        }
        if (isNarrow && fit == Fit::top)
            fitted.height = stageHeight;
        if (isNarrow && fit == Fit::bottomAndCentred)
        {
            fitted.height = stageHeight;
            fitted.top = view.top + view.height - stageHeight;
        }
        return fitted;
    }

    void OnSetViewport(void* movie, const Viewport* view)
    {
        const Fit fit = FitFor(MovieName(movie));
        if (fit == Fit::stock)
            return hook.call<void>(movie, view);
        const Viewport fitted = Fitted(*view, fit);
        hook.call<void>(movie, &fitted);
    }

    std::uint8_t* FindSetViewport()
    {
        const Game::Pattern compareViewport(
            "40 53 56 57 48 81 EC 80 00 00 00 48 8B DA 48 8D B1 ? ? 00 00 48 8B F9 48 8B D6 48 8B CB 41 B8 34 00 00 00 E8");
        const auto found = compareViewport.FindAll(Game::code);
        if (found.size() != 1)
        {
            SPDLOG_ERROR("MovieImpl::SetViewport: {} candidates.", found.size());
            return nullptr;
        }
        SPDLOG_INFO("MovieImpl::SetViewport at game+0x{:X}.", Game::Offset(found.front()));
        return found.front();
    }

    bool Install()
    {
        return Game::Hook(hook, FindSetViewport(), OnSetViewport);
    }
}

namespace BattleHud
{
    constexpr std::size_t minGroupAnchors = 4;

    SafetyHookInline layoutHook;
    SafetyHookMid aspectTestHook;
    thread_local bool isLayingOut = false;

    struct EdgeAnchor
    {
        std::uint8_t* function = nullptr;
        std::uint8_t* aspectTest = nullptr;
    };

    EdgeAnchor FindEdgeAnchor()
    {
        constexpr std::size_t callLength = 6;
        constexpr std::size_t constantField = callLength + 3;
        const Game::Pattern aspectTest("FF 90 78 01 00 00 0F 2F 05 ? ? ? ? 76");
        std::vector<EdgeAnchor> found;
        for (std::uint8_t* const call : aspectTest.FindAll(Game::code))
        {
            const auto threshold = reinterpret_cast<const float*>(call + constantField + sizeof(std::int32_t) +
                                                                 Field<std::int32_t>(call, constantField));
            if (Game::Contains(Game::image, threshold, sizeof(float)) && *threshold == originalAspect)
                found.push_back({ Game::FunctionStart(call), call + callLength });
        }
        return found.size() == 1 ? found.front() : EdgeAnchor{};
    }

    using CallCounts = std::vector<std::pair<std::uint8_t*, std::size_t>>;

    CallCounts CallersOf(const std::uint8_t* target)
    {
        constexpr std::uint8_t callOpcode = 0xE8;
        constexpr std::size_t callLength = 5;
        CallCounts callers;
        for (const Game::Bytes section : Game::code)
            for (std::size_t at = 0; at + callLength <= section.size(); ++at)
            {
                std::uint8_t* const call = section.data() + at;
                if (*call != callOpcode || call + callLength + Field<std::int32_t>(call, 1) != target)
                    continue;
                std::uint8_t* const start = Game::FunctionStart(call);
                if (!start)
                    continue;
                const auto known = std::ranges::find_if(callers, [&](const auto& item) { return item.first == start; });
                if (known == callers.end())
                    callers.emplace_back(start, 1);
                else
                    ++known->second;
            }
        return callers;
    }

    bool Calls(const CallCounts& callers, const std::uint8_t* function)
    {
        return std::ranges::any_of(callers, [&](const auto& item) { return item.first == function; });
    }

    std::uint8_t* FindBattleLayout(std::uint8_t* edgeAnchor)
    {
        std::vector<std::uint8_t*> groups, singles;
        for (const auto& [function, count] : CallersOf(edgeAnchor))
            (count >= minGroupAnchors ? groups : singles).push_back(function);
        if (groups.size() != 1 || singles.size() != 1)
            return nullptr;
        const CallCounts groupCallers = CallersOf(groups.front());
        const CallCounts singleCallers = CallersOf(singles.front());
        std::vector<std::uint8_t*> layouts;
        for (const auto& [function, count] : groupCallers)
            if (Calls(singleCallers, function))
                layouts.push_back(function);
        return layouts.size() == 1 ? layouts.front() : nullptr;
    }

    void OnLayout(void* hud, void* first, void* second, void* third)
    {
        const Temporary laidOut(isLayingOut, true);
        layoutHook.call<void>(hud, first, second, third);
    }

    void OnAspectTest(SafetyHookContext& context)
    {
        if (isLayingOut && Settings::hudFix)
            context.xmm0.f32[0] = (std::min)(context.xmm0.f32[0], originalAspect);
    }

    bool Install()
    {
        const EdgeAnchor anchor = FindEdgeAnchor();
        std::uint8_t* const layout = anchor.function ? FindBattleLayout(anchor.function) : nullptr;
        if (!layout)
        {
            SPDLOG_ERROR("Battle HUD layout not found; the meters stay at the screen edges.");
            return false;
        }
        aspectTestHook = safetyhook::create_mid(anchor.aspectTest, OnAspectTest);
        if (!aspectTestHook || !Game::Hook(layoutHook, layout, OnLayout))
            return false;
        SPDLOG_INFO("Edge anchor at game+0x{:X}, battle HUD layout at game+0x{:X}.", Game::Offset(anchor.function),
                    Game::Offset(layout));
        return true;
    }
}

DWORD WINAPI Setup(void*)
{
    Game::Load();
    Interface::Install();
    BattleHud::Install();
    if (!Camera::Install())
    {
        SPDLOG_ERROR("Unsupported game version.");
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
