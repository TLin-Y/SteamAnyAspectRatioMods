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

namespace Settings
{
    constexpr float minMultiplier = 0.5f;
    constexpr float maxMultiplier = 2.0f;
    constexpr int maxDimension = 16384;
    constexpr ULONGLONG reloadIntervalMilliseconds = 1000;

    std::filesystem::path file;
    std::atomic<float> fovMultiplier = 1.0f;
    std::atomic<bool> centerHud = true;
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
        const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, file.c_str())),
                         static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, file.c_str())) };
        if (size.width > maxDimension || size.height > maxDimension)
            return {};
        return size;
    }

    void Read()
    {
        fovMultiplier = ReadMultiplier();
        customResolution = ReadResolution();
        centerHud = GetPrivateProfileIntW(L"HUD", L"Center", 1, file.c_str()) != 0;
        SPDLOG_INFO("Resolution {}x{} (0 = in-game), FOV multiplier {:.2f}, HUD centre {}.", customResolution.width,
                    customResolution.height, fovMultiplier.load(), centerHud.load());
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

    std::uint8_t* RipRelativeTarget(std::uint8_t* displacement)
    {
        return displacement + sizeof(std::int32_t) + Field<std::int32_t>(displacement, 0);
    }

    std::optional<float> RipRelativeFloat(std::uint8_t* displacement)
    {
        const auto target = RipRelativeTarget(displacement);
        if (!Contains(image, target, sizeof(float)))
            return std::nullopt;
        return Field<float>(target, 0);
    }

    std::uint8_t* FindUnique(const char* name, const Pattern& pattern)
    {
        const auto found = pattern.FindAll(code);
        if (found.size() != 1)
        {
            SPDLOG_ERROR("{}: {} matches.", name, found.size());
            return nullptr;
        }
        SPDLOG_INFO("{} at game+0x{:X}.", name, found.front() - image.data());
        return found.front();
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

    std::vector<std::uint8_t*> CallersOf(const std::uint8_t* function)
    {
        constexpr std::uint8_t callOpcode = 0xE8;
        constexpr std::size_t callLength = 5;
        std::vector<std::uint8_t*> callers;
        for (std::size_t at = 0; at + callLength <= code.size(); ++at)
            if (code[at] == callOpcode && RipRelativeTarget(&code[at + 1]) == function)
                callers.push_back(&code[at]);
        return callers;
    }

    std::vector<std::size_t> VirtualSlotsOf(const std::uint8_t* function)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(image.data());
        const auto wanted = reinterpret_cast<std::uintptr_t>(function);
        const auto isCode = [](std::uintptr_t value) {
            return Contains(code, reinterpret_cast<const void*>(value), 1);
        };
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(image.data())->e_lfanew);
        std::vector<std::size_t> slots;
        const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
        for (WORD index = 0; index < nt->FileHeader.NumberOfSections; ++index, ++section)
        {
            if (section->Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_WRITE))
                continue;
            const auto first = reinterpret_cast<const std::uintptr_t*>(base + section->VirtualAddress);
            const std::size_t count = section->Misc.VirtualSize / sizeof(std::uintptr_t);
            for (std::size_t at = 1; at < count; ++at)
            {
                if (first[at] != wanted)
                    continue;
                std::size_t start = at;
                while (start > 0 && isCode(first[start - 1]))
                    --start;
                slots.push_back((at - start) * sizeof(std::uintptr_t));
            }
        }
        return slots;
    }

    std::uint8_t* PrimaryStart(std::uint8_t* address)
    {
        constexpr std::uint8_t chainInfo = 4;
        DWORD64 base = 0;
        auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
        while (entry)
        {
            const auto unwind = reinterpret_cast<const std::uint8_t*>(base + entry->UnwindData);
            if (!((unwind[0] >> 3) & chainInfo))
                return reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress);
            const std::uint8_t codes = unwind[2];
            entry = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<std::uint8_t*>(unwind + 4 + ((codes + 1) & ~1) * 2));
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

namespace Movie
{
    constexpr std::size_t handleOffsetAt = 3;
    constexpr std::size_t statusOffsetAt = 17;
    constexpr std::uint8_t playing = 5;

    std::size_t playerHandle = 0;
    std::size_t status = 0;
    constexpr ULONGLONG holdMilliseconds = 250;

    SafetyHookInline hook;
    std::atomic<ULONGLONG> lastPlayingFrame = 0;
    std::atomic<bool> wasPlaying = false;

    bool IsPlaying()
    {
        const bool now = GetTickCount64() - lastPlayingFrame < holdMilliseconds;
        if (now != wasPlaying.exchange(now))
            SPDLOG_INFO("Movie {}.", now ? "started" : "stopped");
        return now;
    }

    void OnUpdate(void* component)
    {
        hook.call<void>(component);
        if (Field<void*>(component, playerHandle) && Field<std::uint8_t>(component, status) == playing)
            lastPlayingFrame = GetTickCount64();
    }

    bool Install()
    {
        const auto check = Game::FindUnique("Movie update",
                                            "48 83 BB ? ? 00 00 00 0F 84 ? ? ? ? 0F B6 83 ? ? 00 00 83 F8 08 0F 87");
        if (!check)
            return false;
        playerHandle = Field<std::uint32_t>(check, handleOffsetAt);
        status = Field<std::uint32_t>(check, statusOffsetAt);
        SPDLOG_INFO("Movie player +0x{:X}, status +0x{:X}.", playerHandle, status);
        return Game::Hook(hook, Game::PrimaryStart(check), OnUpdate);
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
    bool axisByPointer = false;
    std::uint8_t* projectionFunction = nullptr;
    SafetyHookInline layoutHook;
    thread_local bool inLayout = false;

    float HorPlusFov(float fov, float cameraAspect, Size screen)
    {
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float widening = (std::max)(1.0f, screen.Aspect() / cameraAspect);
        return std::atan(std::tan(fov * halfRadians) * widening) / halfRadians;
    }

    void CallOriginal(void* view, void* viewport, void* data)
    {
        const void* axis = axisByPointer ? static_cast<const void*>(&maintainXFov)
                                         : reinterpret_cast<const void*>(static_cast<std::uintptr_t>(maintainXFov));
        hook.call<void>(view, axis, viewport, data);
    }

    void OnCalculateProjection(void* view, const void*, void* viewport, void* data)
    {
        const RECT rect = Field<RECT>(data, dataViewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());

        auto& fov = Field<float>(view, viewFov);
        auto& flags = Field<std::uint8_t>(view, viewFlags);
        auto& aspect = Field<float>(view, viewAspect);
        const float gameFov = fov;
        const std::uint8_t gameFlags = flags;
        const float gameAspect = aspect;

        const bool moviePlaying = Movie::IsPlaying();
        const bool boxUi = moviePlaying || (Settings::centerHud && screen.IsValid() && screen.Aspect() > originalAspect);
        if (moviePlaying || (inLayout && boxUi))
        {
            flags |= constrainAspectRatio;
            aspect = originalAspect;
            CallOriginal(view, viewport, data);
            flags = gameFlags;
            aspect = gameAspect;
            return;
        }
        if (inLayout)
        {
            flags &= ~constrainAspectRatio;
            CallOriginal(view, viewport, data);
            flags = gameFlags;
            return;
        }

        const bool isConstrained = (flags & constrainAspectRatio) != 0;
        const float cameraAspect = isConstrained ? Field<float>(view, viewAspect) : originalAspect;
        if (screen.IsValid() && cameraAspect > 0.1f && cameraAspect < 10.0f)
            fov = HorPlusFov((std::min)(gameFov * Settings::fovMultiplier, maxFov), cameraAspect, screen);
        flags &= ~constrainAspectRatio;
        CallOriginal(view, viewport, data);
        fov = gameFov;
        flags = gameFlags;
    }

    std::uintptr_t OnLayout(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d)
    {
        inLayout = true;
        const std::uintptr_t value = layoutHook.call<std::uintptr_t>(a, b, c, d);
        inLayout = false;
        return value;
    }

    bool Install()
    {
        constexpr std::size_t searchedLength = 0x400;
        const auto function = Game::FindFunction("CalculateProjectionMatrixGivenView", "F6 41 30 01",
                                                 { "F3 0F 10 ? 2C", "F3 0F 10 ? 18 F3 0F 5F", "80 ? 54 01" });
        if (!function)
            return false;
        const Game::Bytes body{ function, searchedLength };
        axisByPointer = !Game::Pattern("80 3A 02").FindAll(body).empty();
        const bool axisByValue = !Game::Pattern("80 FA 02").FindAll(body).empty();
        if (axisByPointer == axisByValue)
        {
            SPDLOG_ERROR("Aspect ratio axis argument not recognised.");
            return false;
        }
        SPDLOG_INFO("Aspect ratio axis passed by {}.", axisByPointer ? "pointer" : "value");
        projectionFunction = function;
        return Game::Hook(hook, function, OnCalculateProjection);
    }

    std::set<std::size_t> CallerSlots(const std::uint8_t* projection)
    {
        std::set<std::size_t> slots;
        for (std::uint8_t* const call : Game::CallersOf(projection))
            if (std::uint8_t* const caller = Game::PrimaryStart(call))
                for (const std::size_t slot : Game::VirtualSlotsOf(caller))
                    slots.insert(slot);
        return slots;
    }

    bool InstallHud(const std::uint8_t* projection)
    {
        constexpr std::size_t mathLength = 0x120;
        constexpr std::size_t wanted = 2;
        const Game::Pattern toFloat("0F 5B");
        const Game::Pattern divide("F3 ? 0F 5E");
        const Game::Pattern divideShort("F3 0F 5E");
        std::set<std::uint8_t*> functions;
        for (const std::size_t slot : projection ? CallerSlots(projection) : std::set<std::size_t>{})
        {
            const std::string slotBytes = fmt::format("{:02X} {:02X} {:02X} {:02X}", slot & 0xFF, (slot >> 8) & 0xFF,
                                                      (slot >> 16) & 0xFF, (slot >> 24) & 0xFF);
            const Game::Pattern virtualCall(("FF 90 " + slotBytes + " 84 C0").c_str());
            for (std::uint8_t* const call : virtualCall.FindAll(Game::code))
            {
                if (!Game::Contains(Game::code, call, mathLength))
                    continue;
                const Game::Bytes math{ call, mathLength };
                const std::size_t divisions = divideShort.FindAll(math).size() + divide.FindAll(math).size();
                if (toFloat.FindAll(math).size() >= wanted && divisions >= wanted)
                    if (std::uint8_t* const start = Game::PrimaryStart(call))
                        functions.insert(start);
            }
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("UI layout: {} candidates.", functions.size());
            return false;
        }
        SPDLOG_INFO("UI layout at game+0x{:X}.", *functions.begin() - Game::image.data());
        return Game::Hook(layoutHook, *functions.begin(), OnLayout);
    }
}

DWORD WINAPI Setup(void*)
{
    const bool loaded = Game::Load();
    if (loaded)
        Resolution::FindVariable();
    const bool cameraHooked = loaded && Camera::Install();
    const bool hudHooked = loaded && Camera::InstallHud(Camera::projectionFunction);
    const bool movieHooked = loaded && Movie::Install();
    if (!cameraHooked || !hudHooked || !movieHooked)
    {
        SPDLOG_ERROR("Unsupported game version (camera {}, HUD {}, movie {}).", cameraHooked, hudHooked, movieHooked);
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
