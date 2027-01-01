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

    void Read()
    {
        fovMultiplier = ReadMultiplier();
        customResolution = ReadResolution();
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), FOV multiplier {:.2f}.", customResolution.width,
                    customResolution.height, fovMultiplier.load());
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

    bool Patch(std::uint8_t* address, std::initializer_list<std::uint8_t> bytes)
    {
        DWORD oldProtect = 0;
        if (!VirtualProtect(address, bytes.size(), PAGE_EXECUTE_READWRITE, &oldProtect))
            return false;
        std::ranges::copy(bytes, address);
        VirtualProtect(address, bytes.size(), oldProtect, &oldProtect);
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

namespace Letterbox
{
    constexpr std::size_t aspectDisplacement = 4;
    constexpr std::size_t branchOffset = 0x18;
    constexpr std::uint8_t shortJne = 0x75;
    constexpr std::size_t layoutLength = 0x120;
    constexpr std::size_t constantLoadLength = 8;

    bool UsesLayoutSize(std::uint8_t* site)
    {
        const Game::Pattern floatConstant("F3 0F ? ? ? ? ? ?");
        bool width = false;
        bool height = false;
        for (std::uint8_t* const load : floatConstant.FindAll({ site, layoutLength }))
        {
            const std::uint8_t modrm = load[3];
            if ((modrm & 0xC7) != 0x05)
                continue;
            const auto value = Game::RipRelativeFloat(load + 4);
            width = width || value == 1920.0f;
            height = height || value == 1080.0f;
        }
        return width && height;
    }

    bool Remove()
    {
        const auto site = Game::FindUnique("UI letterbox",
                                          "F3 0F 10 0D ? ? ? ? 0F 5B D2 0F 5B DB 0F 28 C2 F3 0F 5E C3 0F 2E C1 75 ?");
        if (!site || Game::RipRelativeFloat(site + aspectDisplacement) != originalAspect || !UsesLayoutSize(site) ||
            site[branchOffset] != shortJne)
            return false;
        return Game::Patch(site + branchOffset, { 0x90, 0x90 });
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

DWORD WINAPI Setup(void*)
{
    const bool loaded = Game::Load();
    if (loaded)
        Resolution::FindVariable();
    const bool letterboxRemoved = loaded && Letterbox::Remove();
    const bool cameraHooked = loaded && Camera::Install();
    if (!letterboxRemoved || !cameraHooked)
    {
        SPDLOG_ERROR("Unsupported game version (letterbox {}, camera {}).", letterboxRemoved, cameraHooked);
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
