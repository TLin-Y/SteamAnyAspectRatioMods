#include "stdafx.h"
#include "helper.hpp"
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <charconv>
#include <cmath>
#include <cstring>
#include <memory>

namespace
{
    static_assert(sizeof(void*) == 8, "Build for Windows x64.");
    constexpr char fixName[] = "VoM_ARFix";
    constexpr char projectionPattern[] = "F6 41 34 01 49 8B F9 0F 29 70 ?? 48 8B D9";
    constexpr wchar_t resolutionFormat[] = L"%dx%d%s";
    constexpr char cutsceneCapPattern[] =
        "80 BB ?? ?? 00 00 00 F3 0F 11 83 ?? ?? 00 00 74 ?? F3 0F 10 8B ?? ?? 00 00 EB ?? "
        "F3 0F 10 0D ?? ?? ?? ?? 48 8B 07 48 8B CF FF 90 ?? ?? 00 00 C6 83";
    constexpr size_t cutsceneCapLength = 0x23;

    constexpr size_t viewFov = 0x18;
    constexpr size_t viewAspect = 0x30;
    constexpr size_t viewFlags = 0x34;
    constexpr size_t viewProjectionMode = 0x38;
    constexpr size_t dataViewRect = 0x90;
    constexpr uint8_t constrainAspectRatio = 1;
    constexpr uint8_t maintainXFov = 1;
    constexpr int windowed = 2;
    constexpr float designAspect = 16.0f / 9.0f;
    constexpr float degToRad = 3.14159265358979f / 180.0f;

    HMODULE ownModule = nullptr;
    std::shared_ptr<spdlog::logger> logFile;
    SafetyHookInline projectionHook;
    SafetyHookInline resolutionHook;
    uintptr_t imageBase = 0;
    size_t imageSize = 0;
    float fovMultiplier = 1.0f;
    LONG targetWidth = 0;
    LONG targetHeight = 0;
    bool uncapCutscenes = true;

    void Notify(const char* message)
    {
        OutputDebugStringA(message);
        MessageBoxA(nullptr, message, fixName, MB_OK | MB_ICONERROR);
    }

    template <typename T>
    T& Field(void* object, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(object) + offset);
    }

    template <typename Match>
    uintptr_t FindUnique(bool executableOnly, size_t length, Match match, bool& ambiguous)
    {
        ambiguous = false;
        uintptr_t found = 0;
        const auto end = imageBase + imageSize;
        for (auto cursor = imageBase; cursor < end;)
        {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQuery(reinterpret_cast<void*>(cursor), &region, sizeof(region)))
                return 0;
            const auto regionEnd = (std::min)(end,
                reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize);
            if (regionEnd <= cursor)
                return 0;
            const DWORD protection = region.Protect & 0xff;
            const bool executable = protection == PAGE_EXECUTE_READ ||
                protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
            const bool readable = executable || protection == PAGE_READONLY || protection == PAGE_READWRITE ||
                protection == PAGE_WRITECOPY;
            if (region.State != MEM_COMMIT || !readable || (executableOnly && !executable) ||
                (region.Protect & PAGE_GUARD))
            {
                cursor = regionEnd;
                continue;
            }
            const auto* bytes = reinterpret_cast<const uint8_t*>(cursor);
            const size_t size = regionEnd - cursor;
            for (size_t i = 0; i + length <= size; ++i)
            {
                if (!match(bytes + i))
                    continue;
                if (found)
                {
                    ambiguous = true;
                    return 0;
                }
                found = cursor + i;
            }
            cursor = regionEnd;
        }
        return found;
    }

    uintptr_t FindPattern(const char* signature, bool& ambiguous)
    {
        const auto pattern = Memory::PatternToBytes(signature);
        return FindUnique(true, pattern.size(), [&](const uint8_t* bytes) {
            if (bytes[0] != pattern[0])
                return false;
            for (size_t j = 1; j < pattern.size(); ++j)
                if (pattern[j] >= 0 && bytes[j] != pattern[j])
                    return false;
            return true;
        }, ambiguous);
    }

    uintptr_t FindFormatUser(bool& ambiguous)
    {
        const auto text = FindUnique(false, sizeof(resolutionFormat), [](const uint8_t* bytes) {
            return std::memcmp(bytes, resolutionFormat, sizeof(resolutionFormat)) == 0;
        }, ambiguous);
        if (!text)
            return 0;
        return FindUnique(true, 7, [text](const uint8_t* bytes) {
            if (bytes[0] != 0x48 || bytes[1] != 0x8D || (bytes[2] & 0xC7) != 0x05)
                return false;
            int32_t displacement = 0;
            std::memcpy(&displacement, bytes + 3, sizeof(displacement));
            return reinterpret_cast<uintptr_t>(bytes) + 7 + displacement == text;
        }, ambiguous);
    }

    template <typename Search>
    uintptr_t Find(const char* name, Search search)
    {
        uintptr_t address = 0;
        bool ambiguous = false;
        for (int attempt = 0; attempt < 120 && !address && !ambiguous; ++attempt)
        {
            address = search(ambiguous);
            if (!address && !ambiguous)
                Sleep(250);
        }
        if (address)
            logFile->info("{} signature: game+0x{:X}", name, address - imageBase);
        else
            logFile->error("{} signature {}", name, ambiguous ? "is ambiguous" : "not found");
        return address;
    }

    uintptr_t FunctionStart(const char* name, uintptr_t inside)
    {
        DWORD64 base = 0;
        const auto* entry = RtlLookupFunctionEntry(inside, &base, nullptr);
        if (!entry)
        {
            logFile->error("{}: no function entry", name);
            return 0;
        }
        return base + entry->BeginAddress;
    }

    float HorPlusFov(float fov, float cameraAspect, float screenAspect)
    {
        float tangent = std::tan((std::min)(fov * fovMultiplier, 170.0f) * 0.5f * degToRad);
        if (screenAspect > cameraAspect)
            tangent *= screenAspect / cameraAspect;
        return (std::min)(2.0f * std::atan(tangent) / degToRad, 175.0f);
    }

    void OnCalculateProjection(void* view, uint8_t axis, void* viewport, void* data)
    {
        if (Field<uint8_t>(view, viewProjectionMode) != 0)
            return projectionHook.call<void>(view, axis, viewport, data);
        const RECT rect = Field<RECT>(data, dataViewRect);
        const LONG width = rect.right - rect.left;
        const LONG height = rect.bottom - rect.top;
        auto& fov = Field<float>(view, viewFov);
        auto& flags = Field<uint8_t>(view, viewFlags);
        const float gameFov = fov;
        const uint8_t gameFlags = flags;
        float cameraAspect = designAspect;
        if (gameFlags & constrainAspectRatio)
        {
            const float aspect = Field<float>(view, viewAspect);
            if (aspect > 0.1f && aspect < 10.0f)
                cameraAspect = aspect;
        }
        if (width > 0 && height > 0)
            fov = HorPlusFov(gameFov, cameraAspect, static_cast<float>(width) / static_cast<float>(height));
        flags = static_cast<uint8_t>(gameFlags & ~constrainAspectRatio);
        projectionHook.call<void>(view, maintainXFov, viewport, data);
        fov = gameFov;
        flags = gameFlags;
    }

    void OnRequestResolutionChange(int width, int height, int mode)
    {
        if (width != targetWidth || height != targetHeight || mode != windowed)
            logFile->info("Resolution request {}x{} mode {} -> {}x{} windowed", width, height, mode, targetWidth,
                          targetHeight);
        resolutionHook.call<void>(static_cast<int>(targetWidth), static_cast<int>(targetHeight), windowed);
    }

    BOOL CALLBACK FindWindowCallback(HWND window, LPARAM parameter)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
            return TRUE;
        wchar_t className[64]{};
        GetClassNameW(window, className, static_cast<int>(std::size(className)));
        if (std::wcscmp(className, L"UnrealWindow") != 0)
            return TRUE;
        *reinterpret_cast<HWND*>(parameter) = window;
        return FALSE;
    }

    void FixWindow(HWND window)
    {
        constexpr LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
        constexpr LONG_PTR frameEx = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_WINDOWEDGE | WS_EX_STATICEDGE;
        LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        RECT client{};
        if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0)
            return;
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
            return;
        const LONG monitorWidth = info.rcMonitor.right - info.rcMonitor.left;
        const LONG monitorHeight = info.rcMonitor.bottom - info.rcMonitor.top;
        const LONG x = info.rcMonitor.left + (std::max)(0L, (monitorWidth - targetWidth) / 2);
        const LONG y = info.rcMonitor.top + (std::max)(0L, (monitorHeight - targetHeight) / 2);
        RECT current{};
        if (!(style & frame) && client.right == targetWidth && client.bottom == targetHeight &&
            GetWindowRect(window, &current) && current.left == x && current.top == y &&
            current.right - current.left == targetWidth && current.bottom - current.top == targetHeight)
            return;
        if (style & WS_MAXIMIZE)
            ShowWindow(window, SW_RESTORE);
        style = GetWindowLongPtrW(window, GWL_STYLE);
        SetWindowLongPtrW(window, GWL_STYLE, style & ~frame);
        SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~frameEx);
        SetWindowPos(window, nullptr, x, y, targetWidth, targetHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        logFile->info("Window {}x{} at {},{}", targetWidth, targetHeight, x, y);
    }

    DWORD WINAPI WindowLoop(void*)
    {
        for (;;)
        {
            HWND window = nullptr;
            EnumWindows(FindWindowCallback, reinterpret_cast<LPARAM>(&window));
            if (window && !IsIconic(window))
                FixWindow(window);
            Sleep(1000);
        }
    }

    bool InstallProjectionHook()
    {
        const auto site = Find("Projection", [](bool& ambiguous) { return FindPattern(projectionPattern, ambiguous); });
        if (!site)
            return false;
        const auto function = FunctionStart("Projection", site);
        if (!function || site - function > 0x40)
        {
            logFile->error("Projection function start not found");
            return false;
        }
        auto hook = SafetyHookInline::create(reinterpret_cast<void*>(function), OnCalculateProjection);
        if (!hook)
        {
            logFile->error("Projection hook failed: {}", static_cast<unsigned>(hook.error().type));
            return false;
        }
        projectionHook = std::move(*hook);
        logFile->info("Projection hook at game+0x{:X}", function - imageBase);
        return true;
    }

    bool UncapCutscenes()
    {
        const auto site = Find("Cutscene FPS", [](bool& ambiguous) { return FindPattern(cutsceneCapPattern, ambiguous); });
        if (!site)
            return false;
        auto* code = reinterpret_cast<uint8_t*>(site);
        uint8_t patch[cutsceneCapLength];
        std::memset(patch, 0x90, sizeof(patch));
        std::memcpy(patch, code + 7, 8);
        const uint8_t keepLimit[] = {0x0F, 0x28, 0xC8};
        std::memcpy(patch + 8, keepLimit, sizeof(keepLimit));
        DWORD oldProtect = 0;
        if (!VirtualProtect(code, sizeof(patch), PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            logFile->error("VirtualProtect failed: {}", GetLastError());
            return false;
        }
        std::memcpy(code, patch, sizeof(patch));
        VirtualProtect(code, sizeof(patch), oldProtect, &oldProtect);
        FlushInstructionCache(GetCurrentProcess(), code, sizeof(patch));
        logFile->info("Cutscene frame rate cap removed");
        return true;
    }

    bool InstallResolutionHook()
    {
        const auto site = Find("Resolution", FindFormatUser);
        if (!site)
            return false;
        const auto function = FunctionStart("Resolution", site);
        if (!function)
            return false;
        auto hook = SafetyHookInline::create(reinterpret_cast<void*>(function), OnRequestResolutionChange);
        if (!hook)
        {
            logFile->error("Resolution hook failed: {}", static_cast<unsigned>(hook.error().type));
            return false;
        }
        resolutionHook = std::move(*hook);
        logFile->info("Resolution hook at game+0x{:X}", function - imageBase);
        return true;
    }

    DWORD WINAPI Setup(void*)
    {
        wchar_t executable[32768]{};
        const auto exeLength = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
        if (!exeLength || exeLength >= std::size(executable) ||
            _wcsicmp(std::filesystem::path(executable).filename().c_str(), L"VisionsofMana-Win64-Shipping.exe") != 0)
            return 0;
        wchar_t modulePath[32768]{};
        const auto length = GetModuleFileNameW(ownModule, modulePath, static_cast<DWORD>(std::size(modulePath)));
        if (!length || length >= std::size(modulePath))
        {
            Notify("Cannot locate the fix module.");
            return 0;
        }
        const auto folder = std::filesystem::path(modulePath).parent_path();
        try
        {
            logFile = spdlog::rotating_logger_mt(fixName, (folder / L"VoM_ARFix.log").string(), 1024 * 1024, 1, true);
            logFile->flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            Notify(error.what());
            return 0;
        }
        const auto ini = (folder / L"VoM_ARFix.ini").wstring();
        char value[64]{};
        const auto valueLength = GetPrivateProfileStringA("FOV", "Multiplier", "1.0", value,
                                                          static_cast<DWORD>(std::size(value)),
                                                          (folder / L"VoM_ARFix.ini").string().c_str());
        const auto parsed = std::from_chars(value, value + valueLength, fovMultiplier);
        if (parsed.ec != std::errc{} || !(fovMultiplier >= 0.5f && fovMultiplier <= 2.0f))
        {
            logFile->warn("FOV Multiplier must be 0.5-2.0; using 1.0");
            fovMultiplier = 1.0f;
        }
        targetWidth = static_cast<LONG>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str()));
        targetHeight = static_cast<LONG>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str()));
        constexpr LONG useGameSize = 1;
        if (targetWidth == useGameSize)
        {
            targetWidth = targetHeight = 0;
        }
        else if (targetWidth <= 0 || targetHeight <= 0 || targetWidth > 16384 || targetHeight > 16384)
        {
            targetWidth = GetSystemMetrics(SM_CXSCREEN);
            targetHeight = GetSystemMetrics(SM_CYSCREEN);
        }
        wchar_t flag[16]{};
        GetPrivateProfileStringW(L"Framerate", L"UncapCutscenes", L"true", flag, static_cast<DWORD>(std::size(flag)),
                                 ini.c_str());
        uncapCutscenes = _wcsicmp(flag, L"true") == 0 || std::wcscmp(flag, L"1") == 0;
        logFile->info("{} {}.{}.{}: Resolution={}x{}, FOV Multiplier={:.3f}, UncapCutscenes={}", fixName, VERSION_MAJOR,
                      VERSION_MINOR, VERSION_PATCH, targetWidth, targetHeight, fovMultiplier, uncapCutscenes);

        imageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(imageBase + dos->e_lfanew);
        imageSize = nt->OptionalHeader.SizeOfImage;

        if (targetWidth > 0)
        {
            if (!InstallResolutionHook())
                Notify("VoM_ARFix: resolution change not found. See VoM_ARFix.log.");
            if (const HANDLE thread = CreateThread(nullptr, 0, WindowLoop, nullptr, 0, nullptr))
                CloseHandle(thread);
        }
        if (uncapCutscenes && !UncapCutscenes())
            Notify("VoM_ARFix: cutscene frame rate cap not found. See VoM_ARFix.log.");
        if (!InstallProjectionHook())
            Notify("VoM_ARFix: unsupported game version. See VoM_ARFix.log.");
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        ownModule = module;
        DisableThreadLibraryCalls(module);
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr);
        if (!thread)
            return FALSE;
        CloseHandle(thread);
    }
    return TRUE;
}
