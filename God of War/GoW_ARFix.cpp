#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <optional>
#include <span>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

constexpr float wideAspect = 16.0f / 9.0f;

namespace Config
{
    constexpr float minimumMultiplier = 0.5f;
    constexpr float maximumMultiplier = 2.0f;

    float fovMultiplier = 1.0f;

    void Load(const std::filesystem::path& ini)
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"FOV", L"Multiplier", L"1.0", text, static_cast<DWORD>(std::size(text)), ini.c_str());
        const float value = std::wcstof(text, nullptr);
        if (value >= minimumMultiplier && value <= maximumMultiplier)
            fovMultiplier = value;
        else
            SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minimumMultiplier, maximumMultiplier);
        SPDLOG_INFO("FOV Multiplier {:.3f}.", fovMultiplier);
    }
}

namespace Game
{
    using Bytes = std::span<std::uint8_t>;
    using Pattern = std::vector<int>;

    constexpr int any = -1;

    Bytes image;
    std::vector<Bytes> code;

    void Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        image = { base, nt->OptionalHeader.SizeOfImage };
        code.clear();
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
            if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
                code.push_back({ base + section.VirtualAddress, section.Misc.VirtualSize });
    }

    bool Contains(Bytes area, const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= area.data() && byte + size <= area.data() + area.size();
    }

    std::vector<std::uint8_t*> FindAll(const Pattern& pattern, std::span<const Bytes> areas = code)
    {
        const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == any || wanted == actual; };
        std::vector<std::uint8_t*> found;
        for (const Bytes area : areas)
        {
            const auto next = [&](auto from) {
                return std::search(from, area.end(), pattern.begin(), pattern.end(), isSame);
            };
            for (auto match = next(area.begin()); match != area.end(); match = next(match + 1))
                found.push_back(&*match);
        }
        return found;
    }

    template <typename Value>
    Value Read(const void* address)
    {
        Value value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    }

    std::vector<std::uint8_t*> FindBetween(std::uint8_t* from, std::uint8_t* to, const Pattern& pattern)
    {
        const Bytes area{ from, static_cast<std::size_t>(to - from) };
        return FindAll(pattern, { &area, 1 });
    }

    std::uint8_t* RipTarget(std::uint8_t* instructionEnd)
    {
        return instructionEnd + Read<std::int32_t>(instructionEnd - sizeof(std::int32_t));
    }

    std::optional<float> RipFloat(std::uint8_t* instructionEnd)
    {
        const auto target = RipTarget(instructionEnd);
        if (!Contains(image, target, sizeof(float)))
            return std::nullopt;
        return Read<float>(target);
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

    std::size_t Offset(const void* address)
    {
        return static_cast<const std::uint8_t*>(address) - image.data();
    }
}

namespace Hooks
{
    std::vector<SafetyHookMid> installed;

    bool Add(std::uint8_t* address, safetyhook::MidHookFn handler, const char* name)
    {
        auto hook = safetyhook::create_mid(address, handler, safetyhook::MidHook::StartDisabled);
        if (!hook || !hook.enable())
        {
            SPDLOG_ERROR("{} hook failed at game+0x{:X}.", name, Game::Offset(address));
            return false;
        }
        SPDLOG_INFO("{} hook at game+0x{:X}.", name, Game::Offset(address));
        installed.push_back(std::move(hook));
        return true;
    }
}

namespace Movie
{
    struct Frame
    {
        std::uint32_t width;
        std::uint32_t height;
    };

    constexpr std::uint32_t fullScreenWidth = 1280;
    constexpr std::size_t storeSearchLength = 10;
    constexpr std::uint8_t storeHandle[] = { 0x48, 0x89, 0x05 };

    const Game::Pattern callImport{ 0xFF, 0x15, Game::any, Game::any, Game::any, Game::any };

    void** handle = nullptr;

    std::uint32_t OpenWidth()
    {
        __try
        {
            const auto frame = static_cast<const Frame*>(*handle);
            return frame ? frame->width : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
    }

    bool IsFullScreen()
    {
        return handle && OpenWidth() >= fullScreenWidth;
    }

    void** HandleStoredAfter(std::uint8_t* call, const void* binkOpen)
    {
        std::uint8_t* const callEnd = call + callImport.size();
        const auto slot = Game::RipTarget(callEnd);
        if (!Game::Contains(Game::image, slot, sizeof(void*)) || Game::Read<const void*>(slot) != binkOpen)
            return nullptr;
        std::uint8_t* const searchEnd = callEnd + storeSearchLength;
        const auto store = std::search(callEnd, searchEnd, std::begin(storeHandle), std::end(storeHandle));
        if (store == searchEnd)
            return nullptr;
        const auto target = Game::RipTarget(store + std::size(storeHandle) + sizeof(std::int32_t));
        return Game::Contains(Game::image, target, sizeof(void*)) ? reinterpret_cast<void**>(target) : nullptr;
    }

    bool Find()
    {
        const HMODULE bink = GetModuleHandleW(L"bink2w64.dll");
        const auto binkOpen = bink ? reinterpret_cast<const void*>(GetProcAddress(bink, "BinkOpen")) : nullptr;
        if (!binkOpen)
            return false;
        std::vector<void**> handles;
        for (std::uint8_t* const call : Game::FindAll(callImport))
            if (void** const found = HandleStoredAfter(call, binkOpen))
                handles.push_back(found);
        std::ranges::sort(handles);
        const auto duplicates = std::ranges::unique(handles);
        handles.erase(duplicates.begin(), duplicates.end());
        if (handles.size() != 1)
        {
            SPDLOG_ERROR("Movie handle found {} times.", handles.size());
            return false;
        }
        handle = handles.front();
        SPDLOG_INFO("Movie handle at game+0x{:X}.", Game::Offset(handle));
        return true;
    }
}

namespace AspectFit
{
    struct PresetLoad
    {
        std::size_t endOffset;
        float value;
    };

    const Game::Pattern fitToPreset{
        0x0F, 0x28, 0xD9,
        0xF3, 0x0F, 0x5E, 0xDA,
        0x77, Game::any,
        0xF3, 0x0F, 0x10, 0x35, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x2F, 0xDE, 0x76, Game::any,
        0xF3, 0x0F, 0x10, 0x35, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x2F, 0xDE, 0x73, Game::any,
        0xF3, 0x0F, 0x10, 0x35, Game::any, Game::any, Game::any, Game::any,
        0xEB, Game::any,
        0xF3, 0x0F, 0x10, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x2F, 0xD8, 0x72, Game::any,
        0x0F, 0x28, 0xF0,
        0xF3, 0x0F, 0x59, 0xD6,
    };
    constexpr std::size_t fitOffset = 61;
    constexpr PresetLoad presets[] = {
        { 17, 1.6f }, { 30, 21.0f / 9.0f }, { 43, wideAspect }, { 53, 43.0f / 18.0f },
    };

    const Game::Pattern storeAppliedPreset{ 0xF3, 0x0F, 0x11, 0x35, Game::any, Game::any, Game::any, Game::any };
    constexpr float refitRequest = -1.0f;
    constexpr DWORD movieCheckMs = 50;

    std::atomic<float> screenAspect{ wideAspect };
    std::atomic<bool> boxMovie{ false };
    float* appliedPreset = nullptr;

    void FitToScreen(SafetyHookContext& context)
    {
        const float aspect = context.xmm3.f32[0];
        if (!(aspect > 0.0f && std::isfinite(aspect)))
            return;
        context.xmm6.f32[0] = boxMovie ? (std::min)(aspect, wideAspect) : aspect;
        if (screenAspect.exchange(aspect) != aspect)
            SPDLOG_INFO("Screen aspect {:.4f}.", aspect);
    }

    DWORD WINAPI FollowMovies(void*)
    {
        for (;; Sleep(movieCheckMs))
        {
            const bool fullScreen = Movie::IsFullScreen();
            if (boxMovie.exchange(fullScreen) == fullScreen)
                continue;
            *reinterpret_cast<volatile float*>(appliedPreset) = refitRequest;
            SPDLOG_INFO("Full-screen movie {}.", fullScreen ? "started, kept 16:9" : "ended");
        }
    }

    float* FindAppliedPreset(std::uint8_t* fit)
    {
        std::uint8_t* const start = Game::FunctionStart(fit);
        if (!start || start >= fit)
            return nullptr;
        const auto stores = Game::FindBetween(start, fit, storeAppliedPreset);
        if (stores.size() != 1)
            return nullptr;
        std::uint8_t* const target = Game::RipTarget(stores.front() + storeAppliedPreset.size());
        return Game::Contains(Game::image, target, sizeof(float)) ? reinterpret_cast<float*>(target) : nullptr;
    }

    void KeepMovies16x9(std::uint8_t* fit)
    {
        appliedPreset = FindAppliedPreset(fit);
        if (!appliedPreset || !Movie::Find())
        {
            SPDLOG_WARN("Full-screen movies are stretched to the screen.");
            return;
        }
        SPDLOG_INFO("Applied aspect preset at game+0x{:X}.", Game::Offset(appliedPreset));
        if (const HANDLE thread = CreateThread(nullptr, 0, FollowMovies, nullptr, 0, nullptr))
            CloseHandle(thread);
    }

    bool HasPresets(std::uint8_t* match)
    {
        return std::ranges::all_of(presets, [&](const PresetLoad& preset) {
            const auto value = Game::RipFloat(match + preset.endOffset);
            return value && std::abs(*value - preset.value) < 1e-4f;
        });
    }

    bool Install()
    {
        const auto found = Game::FindAll(fitToPreset);
        if (found.size() != 1 || !HasPresets(found.front()))
        {
            SPDLOG_ERROR("Aspect preset fit found {} times.", found.size());
            return false;
        }
        if (!Hooks::Add(found.front() + fitOffset, FitToScreen, "Aspect fit"))
            return false;
        KeepMovies16x9(found.front());
        return true;
    }
}

namespace Fov
{
    constexpr int expectedSites = 2;
    constexpr std::size_t loadLength = 8;
    constexpr std::size_t storeSearchLength = 0x40;
    constexpr std::uint8_t storeViewFov[] = { 0xF3, 0x0F, 0x11, 0x81, 0xA8, 0x01, 0x00, 0x00 };
    constexpr std::uint8_t storeProjectionFov[] = { 0xF3, 0x0F, 0x11, 0x80, 0x90, 0x00, 0x00, 0x00 };
    constexpr float maximumDegrees = 160.0f;

    const Game::Pattern loadCameraFov{ 0xF3, 0x0F, 0x10, Game::any, 0xF0, 0x08, 0x00, 0x00 };

    float Widen(float degrees)
    {
        constexpr float toRadians = std::numbers::pi_v<float> / 180.0f;
        const float scaled = (std::min)(degrees * Config::fovMultiplier, maximumDegrees);
        const float narrowing = (std::max)(1.0f, wideAspect / AspectFit::screenAspect.load());
        const float halfTangent = std::tan(scaled * 0.5f * toRadians) * narrowing;
        return (std::min)(2.0f * std::atan(halfTangent) / toRadians, maximumDegrees);
    }

    void OnCopyToView(SafetyHookContext& context)
    {
        const float degrees = context.xmm0.f32[0];
        if (degrees > 0.0f && degrees < maximumDegrees)
            context.xmm0.f32[0] = Widen(degrees);
    }

    bool LoadsIntoXmm0(const std::uint8_t* match)
    {
        constexpr std::uint8_t modDisp32 = 0x80, modMask = 0xC0, regMask = 0x38;
        const std::uint8_t modrm = match[3];
        return (modrm & modMask) == modDisp32 && (modrm & regMask) == 0;
    }

    bool CopiesToView(const std::uint8_t* match)
    {
        const std::span next{ match + loadLength, storeSearchLength };
        const auto stores = [&](std::span<const std::uint8_t> bytes) {
            return !std::ranges::search(next, bytes).empty();
        };
        return LoadsIntoXmm0(match) && stores(storeViewFov) && stores(storeProjectionFov);
    }

    bool Install()
    {
        std::vector<std::uint8_t*> sites = Game::FindAll(loadCameraFov);
        std::erase_if(sites, [](const std::uint8_t* site) { return !CopiesToView(site); });
        if (sites.size() != expectedSites)
        {
            SPDLOG_ERROR("Camera FOV copy found {} times, expected {}.", sites.size(), expectedSites);
            return false;
        }
        return std::ranges::all_of(sites, [](std::uint8_t* site) {
            return Hooks::Add(site + loadLength, OnCopyToView, "Camera FOV");
        });
    }
}

std::filesystem::path ModulePath(HMODULE module)
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    return path;
}

bool CodeIsReady()
{
    Game::Load();
    return Game::FindAll(AspectFit::fitToPreset).size() == 1;
}

void Install()
{
    const bool aspect = AspectFit::Install();
    const bool fov = Fov::Install();
    if (!aspect || !fov)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
}

DWORD WINAPI InstallWhenCodeIsReady(void*)
{
    constexpr int attempts = 100;
    constexpr DWORD retryDelayMs = 100;
    for (int attempt = 0; attempt < attempts && !CodeIsReady(); ++attempt)
        Sleep(retryDelayMs);
    Install();
    return 0;
}

void OpenLog(const std::filesystem::path& file)
{
    try
    {
        spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, file.string(), true));
        spdlog::flush_on(spdlog::level::info);
    }
    catch (const spdlog::spdlog_ex& error)
    {
        OutputDebugStringA(error.what());
    }
}

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    const auto folder = ModulePath(module).parent_path();
    OpenLog(folder / (sFixName + ".log"));
    std::error_code error;
    const auto executable = ModulePath(nullptr);
    SPDLOG_INFO("{} v{}.{}.{}, {} ({} bytes).", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH,
                executable.filename().string(), std::filesystem::file_size(executable, error));
    Config::Load(folder / (sFixName + ".ini"));
    if (CodeIsReady())
        Install();
    else if (const HANDLE thread = CreateThread(nullptr, 0, InstallWhenCodeIsReady, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
