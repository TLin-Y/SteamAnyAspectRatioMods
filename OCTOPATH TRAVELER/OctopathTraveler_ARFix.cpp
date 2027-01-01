#include "stdafx.h"
#include "helper.hpp"
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

namespace
{
    static_assert(sizeof(void*) == 8, "Build for Windows x64.");
    constexpr char fixName[] = "OctopathTraveler_ARFix";
    constexpr wchar_t gameExecutable[] = L"Octopath_Traveler-Win64-Shipping.exe";
    constexpr wchar_t resolutionFormat[] = L"%dx%d%s";
    constexpr char constrainTestPattern[] =
        "F6 41 ?? 01 ?? ?? ?? 0F 29 78 ?? ?? ?? ?? F3 0F 10 3D ?? ?? ?? ?? 44 0F 29 48 ?? 45 0F 57 C9 74 ?? "
        "F3 0F 10 51";
    constexpr size_t constrainFlagsOffset = 0x02;
    constexpr size_t unconstrainedBranchOffset = 0x1F;
    constexpr char unconstrainedFovPattern[] = "F3 0F 10 51 ?? F3 0F 5F 15";
    constexpr size_t unconstrainedFovOffset = 0x04;
    constexpr char axisByPointerPattern[] = "80 3A 02";
    constexpr size_t axisSearchLength = 0x60;
    constexpr size_t viewRectOffset = 0x90;
    constexpr size_t maxEntryDistance = 0x40;
    constexpr char intToFloatPattern[] = "0F 5B";
    constexpr char dividePattern[] = "F3 0F 5E";
    constexpr size_t insetSearchLength = 0x70;
    constexpr size_t insetConversions = 2;
    constexpr size_t insetDivisions = 2;
    constexpr size_t insetCallerDepth = 3;
    constexpr ULONG maxStackFrames = 8;
    constexpr wchar_t depthOfFieldQualityName[] = L"r.DepthOfFieldQuality";
    constexpr size_t leaRipLength = 7;
    constexpr size_t cvarDataSearchLength = 0x40;
    constexpr int maxDepthOfFieldQuality = 4;
    constexpr char maxBokehSizeReadPattern[] = "F3 0F 10 ?? 74 0F 00 00";
    constexpr size_t maxBokehSizeReadLength = 8;
    constexpr size_t maxBokehSizeReads = 2;
    constexpr uint8_t xmm1Register = 1;

    constexpr uint8_t constrainAspectRatio = 1;
    constexpr uint8_t perspective = 0;
    constexpr uint8_t maintainYFov = 0;
    constexpr uint8_t maintainXFov = 1;
    constexpr uint8_t majorAxisFov = 2;
    constexpr int windowed = 2;
    constexpr float designAspect = 16.0f / 9.0f;
    constexpr float degToRad = 3.14159265358979f / 180.0f;

    struct ViewLayout
    {
        size_t fov;
        size_t aspect;
        size_t flags;
        size_t projectionMode;
    };

    struct Settings
    {
        LONG width = 0;
        LONG height = 0;
        float fovMultiplier = 1.0f;
        bool depthOfField = true;
    };

    HMODULE ownModule = nullptr;
    std::shared_ptr<spdlog::logger> logFile;
    SafetyHookInline projectionHook;
    SafetyHookInline resolutionHook;
    std::vector<SafetyHookMid> bokehSizeHooks;
    std::atomic<float> screenAspect{designAspect};
    uintptr_t imageBase = 0;
    size_t imageSize = 0;
    ViewLayout layout{};
    Settings settings;
    std::vector<int* volatile*> depthOfFieldCaches;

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

    bool Matches(const uint8_t* bytes, const std::vector<int>& pattern)
    {
        for (size_t i = 0; i < pattern.size(); ++i)
            if (pattern[i] >= 0 && bytes[i] != pattern[i])
                return false;
        return true;
    }

    template <typename Match>
    std::vector<uintptr_t> FindAll(bool executableOnly, size_t length, Match match)
    {
        std::vector<uintptr_t> found;
        const auto end = imageBase + imageSize;
        for (auto cursor = imageBase; cursor < end;)
        {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQuery(reinterpret_cast<void*>(cursor), &region, sizeof(region)))
                break;
            const auto regionEnd = (std::min)(end,
                reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize);
            if (regionEnd <= cursor)
                break;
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
                if (match(bytes + i))
                    found.push_back(cursor + i);
            cursor = regionEnd;
        }
        return found;
    }

    template <typename Match>
    uintptr_t FindUnique(bool executableOnly, size_t length, Match match, bool& ambiguous)
    {
        const auto found = FindAll(executableOnly, length, match);
        ambiguous = found.size() > 1;
        return found.size() == 1 ? found.front() : 0;
    }

    uintptr_t RipTarget(const uint8_t* instruction, size_t length)
    {
        int32_t displacement = 0;
        std::memcpy(&displacement, instruction + length - sizeof(displacement), sizeof(displacement));
        return reinterpret_cast<uintptr_t>(instruction) + length + displacement;
    }

    uintptr_t FindPattern(const char* signature, bool& ambiguous)
    {
        const auto pattern = Memory::PatternToBytes(signature);
        return FindUnique(true, pattern.size(), [&](const uint8_t* bytes) { return Matches(bytes, pattern); },
                          ambiguous);
    }

    uintptr_t FindFormatUser(bool& ambiguous)
    {
        const auto text = FindUnique(false, sizeof(resolutionFormat), [](const uint8_t* bytes) {
            return std::memcmp(bytes, resolutionFormat, sizeof(resolutionFormat)) == 0;
        }, ambiguous);
        if (!text)
            return 0;
        return FindUnique(true, leaRipLength, [text](const uint8_t* bytes) {
            return (bytes[0] & 0xFB) == 0x48 && bytes[1] == 0x8D && (bytes[2] & 0xC7) == 0x05 &&
                RipTarget(bytes, leaRipLength) == text;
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

    std::optional<ViewLayout> ReadViewLayout(uintptr_t constrainTest)
    {
        const auto* code = reinterpret_cast<const uint8_t*>(constrainTest);
        const size_t flags = code[constrainFlagsOffset];
        const auto* branch = code + unconstrainedBranchOffset;
        const auto* unconstrained = branch + 2 + static_cast<int8_t>(branch[1]);
        if (!Matches(unconstrained, Memory::PatternToBytes(unconstrainedFovPattern)))
        {
            logFile->error("Unconstrained branch does not load the FOV");
            return std::nullopt;
        }
        const auto axisCompare = Memory::PatternToBytes(axisByPointerPattern);
        bool axisByPointer = false;
        for (size_t i = 0; i < axisSearchLength && !axisByPointer; ++i)
            axisByPointer = Matches(unconstrained + i, axisCompare);
        if (!axisByPointer)
        {
            logFile->error("Axis constraint is not read through rdx");
            return std::nullopt;
        }
        const ViewLayout result{unconstrained[unconstrainedFovOffset], flags - 4, flags, flags + 4};
        logFile->info("View layout: FOV +0x{:X}, AspectRatio +0x{:X}, flags +0x{:X}, ProjectionMode +0x{:X}",
                      result.fov, result.aspect, result.flags, result.projectionMode);
        return result;
    }

    float HorizontalTangent(float fov, uint8_t axis, float cameraAspect, float screenAspect)
    {
        const float tangent = std::tan((std::min)(fov * settings.fovMultiplier, 170.0f) * 0.5f * degToRad);
        const bool horizontal = axis == maintainXFov || (axis == majorAxisFov && screenAspect >= 1.0f);
        const float designTangent = horizontal ? tangent : tangent * cameraAspect;
        return screenAspect > cameraAspect ? designTangent * screenAspect / cameraAspect : designTangent;
    }

    bool IsExecutable(uintptr_t address, size_t length)
    {
        MEMORY_BASIC_INFORMATION region{};
        if (address < imageBase || address + length > imageBase + imageSize ||
            !VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region)))
            return false;
        const DWORD protection = region.Protect & 0xff;
        return region.State == MEM_COMMIT && !(region.Protect & PAGE_GUARD) &&
            reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize >= address + length &&
            (protection == PAGE_EXECUTE_READ || protection == PAGE_EXECUTE_READWRITE ||
             protection == PAGE_EXECUTE_WRITECOPY);
    }

    size_t CountPattern(const uint8_t* code, size_t length, const std::vector<int>& pattern)
    {
        size_t count = 0;
        for (size_t i = 0; i + pattern.size() <= length; ++i)
            count += Matches(code + i, pattern) ? 1 : 0;
        return count;
    }

    bool ComputesAspectRatioInset(uintptr_t returnAddress)
    {
        if (!IsExecutable(returnAddress, insetSearchLength))
            return false;
        const auto* code = reinterpret_cast<const uint8_t*>(returnAddress);
        static const auto intToFloat = Memory::PatternToBytes(intToFloatPattern);
        static const auto divide = Memory::PatternToBytes(dividePattern);
        return CountPattern(code, insetSearchLength, intToFloat) >= insetConversions &&
            CountPattern(code, insetSearchLength, divide) >= insetDivisions;
    }

    bool IsSceneRender()
    {
        static std::mutex mutex;
        static std::set<uintptr_t> insetCallers;
        static std::set<uintptr_t> otherCallers;
        static uintptr_t viewOptionsReturn = 0;

        void* frames[maxStackFrames]{};
        const USHORT count = RtlCaptureStackBackTrace(0, maxStackFrames, frames, nullptr);
        uintptr_t gameFrames[insetCallerDepth]{};
        size_t depth = 0;
        for (USHORT i = 0; i < count && depth < insetCallerDepth; ++i)
        {
            const auto frame = reinterpret_cast<uintptr_t>(frames[i]);
            if (frame >= imageBase && frame < imageBase + imageSize)
                gameFrames[depth++] = frame;
        }
        const std::scoped_lock lock(mutex);
        for (size_t i = 0; i < depth; ++i)
        {
            const auto frame = gameFrames[i];
            if (otherCallers.contains(frame))
                continue;
            if (!insetCallers.contains(frame))
            {
                const bool inset = ComputesAspectRatioInset(frame);
                (inset ? insetCallers : otherCallers).insert(frame);
                if (!inset)
                    continue;
                logFile->info("UI layer inset at game+0x{:X}", frame - imageBase);
            }
            if (i > 0 && !viewOptionsReturn)
            {
                viewOptionsReturn = gameFrames[i - 1];
                logFile->info("Scene view options at game+0x{:X}", viewOptionsReturn - imageBase);
            }
            return false;
        }
        return !viewOptionsReturn || (depth > 1 && gameFrames[1] == viewOptionsReturn);
    }

    void OnCalculateProjection(void* view, uint8_t* axis, void* viewport, void* data)
    {
        if (Field<uint8_t>(view, layout.projectionMode) != perspective || !IsSceneRender())
            return projectionHook.call<void>(view, axis, viewport, data);
        const RECT rect = Field<RECT>(data, viewRectOffset);
        const LONG width = rect.right - rect.left;
        const LONG height = rect.bottom - rect.top;
        if (width <= 0 || height <= 0)
            return projectionHook.call<void>(view, axis, viewport, data);
        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<uint8_t>(view, layout.flags);
        const float gameFov = fov;
        const uint8_t gameFlags = flags;
        float cameraAspect = designAspect;
        if (gameFlags & constrainAspectRatio)
        {
            const float aspect = Field<float>(view, layout.aspect);
            if (aspect > 0.1f && aspect < 10.0f)
                cameraAspect = aspect;
        }
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        screenAspect.store(aspect, std::memory_order_relaxed);
        const uint8_t gameAxis = axis ? *axis : maintainYFov;
        const float tangent = HorizontalTangent(gameFov, gameAxis, cameraAspect, aspect);
        fov = (std::min)(2.0f * std::atan(tangent) / degToRad, 175.0f);
        flags = static_cast<uint8_t>(gameFlags & ~constrainAspectRatio);
        uint8_t keepWidth = maintainXFov;
        projectionHook.call<void>(view, &keepWidth, viewport, data);
        fov = gameFov;
        flags = gameFlags;
    }

    void OnRequestResolutionChange(int width, int height, int mode)
    {
        if (width != settings.width || height != settings.height || mode != windowed)
            logFile->info("Resolution request {}x{} mode {} -> {}x{} windowed", width, height, mode, settings.width,
                          settings.height);
        resolutionHook.call<void>(static_cast<int>(settings.width), static_cast<int>(settings.height), windowed);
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
        const double fit = (std::min)({1.0, static_cast<double>(monitorWidth) / settings.width,
                                       static_cast<double>(monitorHeight) / settings.height});
        const LONG width = static_cast<LONG>(settings.width * fit);
        const LONG height = static_cast<LONG>(settings.height * fit);
        const LONG x = info.rcMonitor.left + (monitorWidth - width) / 2;
        const LONG y = info.rcMonitor.top + (monitorHeight - height) / 2;
        RECT current{};
        if (!(style & frame) && client.right == width && client.bottom == height && GetWindowRect(window, &current) &&
            current.left == x && current.top == y && current.right - current.left == width &&
            current.bottom - current.top == height)
            return;
        if (style & WS_MAXIMIZE)
            ShowWindow(window, SW_RESTORE);
        style = GetWindowLongPtrW(window, GWL_STYLE);
        SetWindowLongPtrW(window, GWL_STYLE, style & ~frame);
        SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~frameEx);
        SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        logFile->info("Window {}x{} at {},{}", width, height, x, y);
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

    template <typename Detour>
    bool HookFunction(const char* name, uintptr_t function, Detour detour, SafetyHookInline& hook)
    {
        auto created = SafetyHookInline::create(reinterpret_cast<void*>(function), detour,
                                                SafetyHookInline::StartDisabled);
        if (!created)
        {
            logFile->error("{} hook failed: {}", name, static_cast<unsigned>(created.error().type));
            return false;
        }
        hook = std::move(*created);
        if (!hook.enable())
        {
            logFile->error("{} hook could not be enabled", name);
            return false;
        }
        logFile->info("{} hook at game+0x{:X}", name, function - imageBase);
        return true;
    }

    bool InstallProjectionHook()
    {
        const auto site = Find("Projection", [](bool& ambiguous) { return FindPattern(constrainTestPattern, ambiguous); });
        if (!site)
            return false;
        const auto viewLayout = ReadViewLayout(site);
        if (!viewLayout)
            return false;
        layout = *viewLayout;
        const auto function = FunctionStart("Projection", site);
        if (!function || site - function > maxEntryDistance)
        {
            logFile->error("Projection function start not found");
            return false;
        }
        return HookFunction("Projection", function, OnCalculateProjection, projectionHook);
    }

    bool CachesCvarData(const uint8_t* code)
    {
        return code[0] == 0xFF && (code[1] & 0xF8) == 0x50 && code[1] != 0x54 && code[2] == 0x38 &&
            code[3] == 0x48 && code[4] == 0x89 && code[5] == 0x05;
    }

    std::vector<int* volatile*> FindDepthOfFieldQualityCaches()
    {
        const auto names = FindAll(false, sizeof(depthOfFieldQualityName), [](const uint8_t* bytes) {
            return std::memcmp(bytes, depthOfFieldQualityName, sizeof(depthOfFieldQualityName)) == 0;
        });
        const std::set<uintptr_t> nameSet(names.begin(), names.end());
        const auto users = FindAll(true, leaRipLength + cvarDataSearchLength, [&](const uint8_t* bytes) {
            return bytes[0] == 0x48 && bytes[1] == 0x8D && bytes[2] == 0x15 &&
                nameSet.contains(RipTarget(bytes, leaRipLength));
        });
        std::vector<int* volatile*> caches;
        for (const auto user : users)
        {
            const auto* code = reinterpret_cast<const uint8_t*>(user) + leaRipLength;
            for (size_t i = 0; i + 3 + leaRipLength <= cvarDataSearchLength; ++i)
                if (CachesCvarData(code + i))
                {
                    caches.push_back(reinterpret_cast<int* volatile*>(RipTarget(code + i + 3, leaRipLength)));
                    break;
                }
        }
        logFile->info("r.DepthOfFieldQuality: {} names, {} references, {} cached values", names.size(), users.size(),
                      caches.size());
        return caches;
    }

    std::optional<int*> DepthOfFieldQualityData(const std::vector<int* volatile*>& caches)
    {
        int* data = nullptr;
        for (const auto cache : caches)
        {
            int* value = *cache;
            if (!value)
                continue;
            if (data && value != data)
                return std::nullopt;
            data = value;
        }
        return data;
    }

    DWORD WINAPI DepthOfFieldLoop(void*)
    {
        bool reported = false;
        for (;;)
        {
            const auto data = DepthOfFieldQualityData(depthOfFieldCaches);
            if (!data)
            {
                Notify("OctopathTraveler_ARFix: depth of field setting is ambiguous. See OctopathTraveler_ARFix.log.");
                logFile->error("r.DepthOfFieldQuality caches point to different values");
                return 0;
            }
            if (int* quality = *data)
            {
                const int gameValue = quality[0];
                const int renderValue = quality[1];
                if (gameValue < 0 || gameValue > maxDepthOfFieldQuality || renderValue < 0 ||
                    renderValue > maxDepthOfFieldQuality)
                {
                    Notify("OctopathTraveler_ARFix: depth of field setting not recognized. See OctopathTraveler_ARFix.log.");
                    logFile->error("r.DepthOfFieldQuality values {} {} out of range", gameValue, renderValue);
                    return 0;
                }
                if (gameValue || renderValue)
                {
                    quality[0] = 0;
                    quality[1] = 0;
                    if (!reported)
                        logFile->info("Depth of field off (quality was {})", gameValue);
                    reported = true;
                }
            }
            Sleep(1000);
        }
    }

    void ScaleBokehSizeToDesignWidth(SafetyHookContext& ctx)
    {
        ctx.xmm1.f32[0] *= (std::min)(1.0f, designAspect / screenAspect.load(std::memory_order_relaxed));
    }

    bool InstallBokehSizeHooks()
    {
        const auto pattern = Memory::PatternToBytes(maxBokehSizeReadPattern);
        const auto reads = FindAll(true, pattern.size(), [&](const uint8_t* bytes) {
            const uint8_t modrm = bytes[3];
            return Matches(bytes, pattern) && (modrm >> 6) == 2 && ((modrm >> 3) & 7) == xmm1Register &&
                (modrm & 7) != 4;
        });
        logFile->info("Bokeh size reads: {}", reads.size());
        if (reads.size() != maxBokehSizeReads)
            return false;
        for (const auto read : reads)
        {
            auto hook = SafetyHookMid::create(reinterpret_cast<void*>(read + maxBokehSizeReadLength),
                                              ScaleBokehSizeToDesignWidth);
            if (!hook)
            {
                logFile->error("Bokeh size hook failed: {}", static_cast<unsigned>(hook.error().type));
                return false;
            }
            bokehSizeHooks.push_back(std::move(*hook));
            logFile->info("Bokeh size hook at game+0x{:X}", read + maxBokehSizeReadLength - imageBase);
        }
        return true;
    }

    bool DisableDepthOfField()
    {
        depthOfFieldCaches = FindDepthOfFieldQualityCaches();
        if (depthOfFieldCaches.empty())
            return false;
        const HANDLE thread = CreateThread(nullptr, 0, DepthOfFieldLoop, nullptr, 0, nullptr);
        if (!thread)
            return false;
        CloseHandle(thread);
        return true;
    }

    bool InstallResolutionHook()
    {
        const auto site = Find("Resolution", FindFormatUser);
        if (!site)
            return false;
        const auto function = FunctionStart("Resolution", site);
        return function && HookFunction("Resolution", function, OnRequestResolutionChange, resolutionHook);
    }

    Settings ReadSettings(const std::filesystem::path& ini)
    {
        Settings result;
        char value[64]{};
        const auto valueLength = GetPrivateProfileStringA("FOV", "Multiplier", "1.0", value,
                                                          static_cast<DWORD>(std::size(value)), ini.string().c_str());
        const auto parsed = std::from_chars(value, value + valueLength, result.fovMultiplier);
        if (parsed.ec != std::errc{} || !(result.fovMultiplier >= 0.5f && result.fovMultiplier <= 2.0f))
        {
            logFile->warn("FOV Multiplier must be 0.5-2.0; using 1.0");
            result.fovMultiplier = 1.0f;
        }
        result.width = static_cast<LONG>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str()));
        result.height = static_cast<LONG>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str()));
        constexpr LONG useGameSize = 1;
        if (result.width == useGameSize)
        {
            result.width = result.height = 0;
        }
        else if (result.width <= 0 || result.height <= 0 || result.width > 16384 || result.height > 16384)
        {
            result.width = GetSystemMetrics(SM_CXSCREEN);
            result.height = GetSystemMetrics(SM_CYSCREEN);
        }
        result.depthOfField = GetPrivateProfileIntW(L"DepthOfField", L"Enabled", 1, ini.c_str()) != 0;
        return result;
    }

    bool IsGameProcess()
    {
        wchar_t executable[32768]{};
        const auto length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
        return length && length < std::size(executable) &&
            _wcsicmp(std::filesystem::path(executable).filename().c_str(), gameExecutable) == 0;
    }

    DWORD WINAPI Setup(void*)
    {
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
            logFile = spdlog::rotating_logger_mt(fixName, (folder / L"OctopathTraveler_ARFix.log").string(),
                                                 1024 * 1024, 1, true);
            logFile->flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            Notify(error.what());
            return 0;
        }
        settings = ReadSettings(folder / L"OctopathTraveler_ARFix.ini");
        logFile->info("{} {}.{}.{}: Resolution={}x{}, FOV Multiplier={:.3f}, Depth of field={}", fixName,
                      VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH, settings.width, settings.height,
                      settings.fovMultiplier, settings.depthOfField);

        imageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(imageBase + dos->e_lfanew);
        imageSize = nt->OptionalHeader.SizeOfImage;

        if (settings.width > 0)
        {
            if (!InstallResolutionHook())
                Notify("OctopathTraveler_ARFix: resolution change not found. See OctopathTraveler_ARFix.log.");
            if (const HANDLE thread = CreateThread(nullptr, 0, WindowLoop, nullptr, 0, nullptr))
                CloseHandle(thread);
        }
        if (!settings.depthOfField && !DisableDepthOfField())
            Notify("OctopathTraveler_ARFix: depth of field setting not found. See OctopathTraveler_ARFix.log.");
        if (settings.depthOfField && !InstallBokehSizeHooks())
            Notify("OctopathTraveler_ARFix: depth of field size not found. See OctopathTraveler_ARFix.log.");
        if (!InstallProjectionHook())
        {
            Notify("OctopathTraveler_ARFix: unsupported game version. See OctopathTraveler_ARFix.log.");
            return 0;
        }
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        ownModule = module;
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess())
            return TRUE;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr);
        if (!thread)
            return FALSE;
        CloseHandle(thread);
    }
    return TRUE;
}
