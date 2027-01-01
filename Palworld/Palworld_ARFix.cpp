#include "stdafx.h"
#include "helper.hpp"
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cwchar>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace
{
    static_assert(sizeof(void*) == 8, "Build for Windows x64.");
    constexpr char fixName[] = "Palworld_ARFix";
    constexpr char projectionPattern[] =
        "F3 0F 10 43 30 F3 0F 5F 05 ?? ?? ?? ?? F3 0F 59 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? "
        "F3 41 0F 5E C5 E8 ?? ?? ?? ?? F3 0F 10 4B 44";
    constexpr size_t projectionHookOffset = 0x24;
    constexpr char uiScalePattern[] =
        "F3 0F 59 86 C0 01 00 00 48 8B 5C 24 40 48 8B 74 24 48 F3 0F 5F 05";
    constexpr char applySlotLayoutPattern[] =
        "48 8B C4 48 83 EC 58 0F 10 41 38 48 89 58 08 48 89 70 10 33 F6 48 89 78 F8 "
        "48 8B F9 48 8B 89 80 00 00 00 48 85 C9 74";
    constexpr char staticNamePattern[] = "41 B8 01 00 00 00 48 8D 15 ?? ?? ?? ?? 48 8D 0D ?? ?? ?? ?? E9";
    constexpr float referenceAspect = 16.0f / 9.0f;
    constexpr float degToRad = 3.14159265358979f / 180.0f;

    HMODULE ownModule = nullptr;
    std::shared_ptr<spdlog::logger> logFile;
    SafetyHookMid fovHook;
    SafetyHookMid uiScaleHook;
    SafetyHookInline slotLayoutHook;
    float uiScale = 1.0f;
    float hudMaxAspect = referenceAspect;
    uintptr_t imageBase = 0;
    size_t imageSize = 0;
    int targetWidth = 0;
    int targetHeight = 0;
    bool keepsGameSize = false;
    float fovMultiplier = 1.0f;
    bool logStats = false;
    std::atomic<uint64_t> calls{0};
    std::atomic<int32_t> lastWidth{0}, lastHeight{0};
    std::atomic<bool> lastMaintainX{false};
    std::atomic<float> lastFovIn{0}, lastFovOut{0};

    void Notify(const char* message)
    {
        OutputDebugStringA(message);
        MessageBoxA(nullptr, message, fixName, MB_OK | MB_ICONERROR);
    }

    uintptr_t FindUnique(const char* signature, bool& ambiguous)
    {
        ambiguous = false;
        const auto pattern = Memory::PatternToBytes(signature);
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
            if (region.State != MEM_COMMIT || !executable || (region.Protect & PAGE_GUARD))
            {
                cursor = regionEnd;
                continue;
            }
            const auto* bytes = reinterpret_cast<const uint8_t*>(cursor);
            const size_t size = regionEnd - cursor;
            for (size_t i = 0; i + pattern.size() <= size; ++i)
            {
                if (bytes[i] != pattern[0])
                    continue;
                size_t j = 1;
                while (j < pattern.size() && (pattern[j] < 0 || bytes[i + j] == pattern[j]))
                    ++j;
                if (j != pattern.size())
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

    std::vector<uintptr_t> FindEvery(const char* signature)
    {
        std::vector<uintptr_t> found;
        for (auto* match : Memory::PatternScanAll(GetModuleHandleW(nullptr), signature))
            found.push_back(reinterpret_cast<uintptr_t>(match));
        return found;
    }

    uintptr_t Find(const char* name, const char* signature)
    {
        uintptr_t address = 0;
        bool ambiguous = false;
        for (int attempt = 0; attempt < 120 && !address && !ambiguous; ++attempt)
        {
            address = FindUnique(signature, ambiguous);
            if (!address && !ambiguous)
                Sleep(250);
        }
        if (address)
            logFile->info("{} signature: game+0x{:X}", name, address - imageBase);
        else
            logFile->error("{} signature {}", name, ambiguous ? "is ambiguous" : "not found");
        return address;
    }

    void AdjustFov(SafetyHookContext& ctx)
    {
        const auto* rect = reinterpret_cast<const int32_t*>(ctx.rdi + 0x120);
        const int32_t width = rect[2] - rect[0];
        const int32_t height = rect[3] - rect[1];
        if (width <= 0 || height <= 0)
            return;
        const float halfIn = ctx.xmm0.f32[0];
        if (!(halfIn > 0.0f && halfIn < 1.57f))
            return;
        const bool maintainX = ctx.xmm11.f32[0] == 1.0f;
        float tanReference = std::tan(halfIn);
        if (!maintainX)
            tanReference *= referenceAspect;
        const float screenAspect = static_cast<float>(width) / static_cast<float>(height);
        const float fovReference = 2.0f * std::atan(tanReference);
        const float fov = (std::min)(fovReference * fovMultiplier, 170.0f * degToRad);
        const float tanHorizontal = std::tan(fov * 0.5f) * (std::max)(1.0f, screenAspect / referenceAspect);
        const float halfOut = std::atan(tanHorizontal);
        ctx.xmm0.f32[0] = halfOut;
        ctx.xmm11.f32[0] = 1.0f;
        ctx.xmm7.f32[0] = screenAspect;

        if (logStats)
        {
            calls.fetch_add(1, std::memory_order_relaxed);
            lastWidth = width;
            lastHeight = height;
            lastMaintainX = maintainX;
            lastFovIn = fovReference / degToRad;
            lastFovOut = 2.0f * halfOut / degToRad;
        }
    }

    void ScaleUi(SafetyHookContext& ctx)
    {
        ctx.xmm0.f32[0] *= uiScale;
    }

    bool InstallUiScaleHook()
    {
        const auto site = Find("UI scale", uiScalePattern);
        if (!site)
            return false;
        auto hook = SafetyHookMid::create(reinterpret_cast<void*>(site), ScaleUi);
        if (!hook)
        {
            logFile->error("UI scale hook failed: {}", static_cast<unsigned>(hook.error().type));
            return false;
        }
        uiScaleHook = std::move(*hook);
        logFile->info("UI scale hook at game+0x{:X}", site - imageBase);
        return true;
    }

    DWORD WINAPI StatsLoop(void*)
    {
        uint64_t previous = 0;
        for (;;)
        {
            Sleep(5000);
            const auto now = calls.load();
            logFile->info("Projection calls={} view={}x{} axis={} 16:9 hfov {:.2f} -> hfov {:.2f}",
                          now - previous, lastWidth.load(), lastHeight.load(),
                          lastMaintainX.load() ? "X" : "Y", lastFovIn.load(), lastFovOut.load());
            previous = now;
        }
    }

    void ChooseSize()
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        constexpr int useGameSize = 1;
        keepsGameSize = targetWidth == useGameSize;
        if (targetWidth < 320 || targetHeight < 180 || targetWidth > 16384 || targetHeight > 16384)
        {
            targetWidth = GetSystemMetrics(SM_CXSCREEN);
            targetHeight = GetSystemMetrics(SM_CYSCREEN);
        }
        if (keepsGameSize)
            logFile->info("Resolution: picked in the game.");
        else
            logFile->info("Resolution: {}x{}.", targetWidth, targetHeight);
    }

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result)
    {
        DWORD process = 0;
        RECT client{};
        GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) || GetWindow(window, GW_OWNER)
            || !GetClientRect(window, &client) || client.right < 320 || client.bottom < 180) return TRUE;
        *reinterpret_cast<HWND*>(result) = window;
        return FALSE;
    }

    void FitWindow(HWND window)
    {
        MONITORINFO monitor{ sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        const RECT& screen = monitor.rcMonitor;
        const int screenWidth = screen.right - screen.left, screenHeight = screen.bottom - screen.top;
        const double scale = (std::min)({ 1.0, static_cast<double>(screenWidth) / targetWidth, static_cast<double>(screenHeight) / targetHeight });
        const int w = static_cast<int>(std::lround(targetWidth * scale)), h = static_cast<int>(std::lround(targetHeight * scale));
        const int x = screen.left + (screenWidth - w) / 2, y = screen.top + (screenHeight - h) / 2;
        const RECT wanted{ x, y, x + w, y + h };
        RECT current{};
        GetWindowRect(window, &current);
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        const bool framed = (style & WS_OVERLAPPEDWINDOW) != 0;
        if (!framed && EqualRect(&current, &wanted)) return;
        if (framed) SetWindowLongPtrW(window, GWL_STYLE, (style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) | static_cast<LONG_PTR>(WS_POPUP));
        SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        logFile->info("Borderless window {}x{} at {},{}.", w, h, x, y);
    }

    DWORD WINAPI KeepBorderlessThread(void*)
    {
        for (;; Sleep(1000))
        {
            HWND window = nullptr;
            EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
            if (window) FitWindow(window);
        }
    }

    void KeepBorderless()
    {
        if (keepsGameSize) return;
        if (HANDLE thread = CreateThread(nullptr, 0, KeepBorderlessThread, nullptr, 0, nullptr)) CloseHandle(thread);
    }


    namespace Hud
    {
        using NameConstructor = void* (*)(uint64_t* name, const wchar_t* text, int findType);
        using NameSet = std::set<uint32_t>;

        constexpr double canvasHeight = 1080.0;
        NameConstructor constructName = nullptr;

        struct SlotLayout
        {
            float left, top, right, bottom;
            double minimumX, minimumY, maximumX, maximumY;
        };

        template <typename Value>
        Value& Field(void* object, size_t offset)
        {
            return *reinterpret_cast<Value*>(static_cast<uint8_t*>(object) + offset);
        }

        uint32_t NameOf(void* object) { return Field<uint32_t>(object, 0x18); }
        uint32_t ClassNameOf(void* object) { return NameOf(Field<void*>(object, 0x10)); }

        uint32_t MakeName(const wchar_t* text)
        {
            constexpr int addName = 1;
            uint64_t name = 0;
            constructName(&name, text, addName);
            return static_cast<uint32_t>(name);
        }

        NameSet MakeNames(std::initializer_list<const wchar_t*> texts)
        {
            NameSet names;
            for (const auto* text : texts)
                names.insert(MakeName(text));
            return names;
        }

        bool IsEdgePanel(void* slot)
        {
            static const NameSet edgePanels = MakeNames({
                L"WBP_PlayerSideInfo_Separated_C", L"WBP_QuestAndBaseCampInfoCanvas_C", L"WBP_PalLogWidget_C",
                L"WBP_TutorialMessage_Temp_C", L"WBP_PLLvExp_C", L"WBP_PalLvExp_List_C", L"WBP_PalInfo_C",
                L"WBP_CrimeList_C", L"WBP_PalActionBar_C" });
            static const uint32_t buildHint = MakeName(L"CanvasPanelConstructionMenu");
            void* const content = Field<void*>(slot, 0x30);
            return content && (edgePanels.contains(ClassNameOf(content)) || NameOf(content) == buildHint);
        }

        float ScreenAspect()
        {
            RECT client{ 0, 0, targetWidth, targetHeight };
            if (keepsGameSize)
            {
                HWND window = nullptr;
                EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
                if (window)
                    GetClientRect(window, &client);
            }
            return static_cast<float>(client.right) / static_cast<float>((std::max)(client.bottom, 1L));
        }

        void OnApplySlotLayout(void* slot)
        {
            const float screenAspect = IsEdgePanel(slot) ? ScreenAspect() : 0.0f;
            if (screenAspect <= hudMaxAspect)
                return slotLayoutHook.call<void>(slot);

            auto& layout = Field<SlotLayout>(slot, 0x38);
            const SlotLayout original = layout;
            const auto margin = static_cast<float>(canvasHeight * (screenAspect - hudMaxAspect) / 2.0 / uiScale);
            const bool fillsWidth = layout.minimumX == 0.0 && layout.maximumX == 1.0;
            if (fillsWidth)
                layout.right += margin;
            layout.left += layout.minimumX == 1.0 ? -margin : margin;
            slotLayoutHook.call<void>(slot);
            layout = original;
        }

        void FindNameConstructor()
        {
            std::map<uintptr_t, int> votes;
            const auto relative = [](uintptr_t at) { return at + 4 + *reinterpret_cast<const int32_t*>(at); };
            for (const auto site : FindEvery(staticNamePattern))
            {
                const auto text = relative(site + 9);
                if (text < imageBase || text + 4 > imageBase + imageSize)
                    continue;
                const auto* letters = reinterpret_cast<const wchar_t*>(text);
                if (letters[0] > 0 && letters[0] < 0x80 && letters[1] < 0x80)
                    ++votes[relative(site + 21)];
            }
            const auto best = std::ranges::max_element(votes, {}, [](const auto& vote) { return vote.second; });
            constexpr int minVotes = 100;
            if (best != votes.end() && best->second >= minVotes)
                constructName = reinterpret_cast<NameConstructor>(best->first);
        }

        bool Install()
        {
            FindNameConstructor();
            const auto applyLayout = Find("Panel layout", applySlotLayoutPattern);
            if (!constructName || !applyLayout)
                return false;
            slotLayoutHook = safetyhook::create_inline(reinterpret_cast<void*>(applyLayout), OnApplySlotLayout);
            logFile->info("HUD limited to {:.3f}:1 on wider screens: {}", hudMaxAspect, slotLayoutHook ? "on" : "failed");
            return static_cast<bool>(slotLayoutHook);
        }
    }

    float ReadAspect(const wchar_t* section, const wchar_t* key, float defaultAspect, const std::wstring& ini)
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(section, key, L"", text, static_cast<DWORD>(std::size(text)), ini.c_str());
        float width = 0.0f, height = 0.0f;
        if (swscanf_s(text, L"%f:%f", &width, &height) == 2 && width > 0.0f && height > 0.0f)
            return (std::max)(width / height, referenceAspect);
        return std::wcscmp(text, L"0") == 0 ? std::numeric_limits<float>::infinity() : defaultAspect;
    }

    bool InstallFovHook()
    {
        const auto site = Find("Projection", projectionPattern);
        if (!site)
            return false;
        auto hook = SafetyHookMid::create(reinterpret_cast<void*>(site + projectionHookOffset), AdjustFov);
        if (!hook)
        {
            logFile->error("FOV hook failed: {}", static_cast<unsigned>(hook.error().type));
            return false;
        }
        fovHook = std::move(*hook);
        logFile->info("FOV hook at game+0x{:X}", site + projectionHookOffset - imageBase);
        return true;
    }

    DWORD WINAPI Setup(void*)
    {
        wchar_t executable[32768]{};
        const auto exeLength = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
        if (!exeLength || exeLength >= std::size(executable) ||
            _wcsicmp(std::filesystem::path(executable).filename().c_str(),
                     L"Palworld-Win64-Shipping.exe") != 0)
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
            logFile = spdlog::rotating_logger_mt(fixName, (folder / L"Palworld_ARFix.log").string(),
                                                 1024 * 1024, 1, true);
            logFile->flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            Notify(error.what());
            return 0;
        }
        const auto ini = (folder / L"Palworld_ARFix.ini").wstring();
        targetWidth = GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str());
        targetHeight = GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str());
        ChooseSize();
        char value[64]{};
        const auto valueLength = GetPrivateProfileStringA("FOV", "Multiplier", "1.0", value,
                                                          static_cast<DWORD>(std::size(value)),
                                                          (folder / L"Palworld_ARFix.ini").string().c_str());
        const auto parsed = std::from_chars(value, value + valueLength, fovMultiplier);
        if (parsed.ec != std::errc{} || !(fovMultiplier >= 0.5f && fovMultiplier <= 2.0f))
        {
            logFile->warn("FOV Multiplier must be 0.5-2.0; using 1.0");
            fovMultiplier = 1.0f;
        }
        const auto scaleLength = GetPrivateProfileStringA("UI", "Scale", "1.0", value,
                                                          static_cast<DWORD>(std::size(value)),
                                                          (folder / L"Palworld_ARFix.ini").string().c_str());
        const auto scaleParsed = std::from_chars(value, value + scaleLength, uiScale);
        if (scaleParsed.ec != std::errc{} || !(uiScale >= 0.5f && uiScale <= 2.0f))
        {
            logFile->warn("UI Scale must be 0.5-2.0; using 1.0");
            uiScale = 1.0f;
        }
        hudMaxAspect = ReadAspect(L"HUD", L"MaxRatio", referenceAspect, ini);
        logStats = GetPrivateProfileIntW(L"Debug", L"LogStats", 0, ini.c_str()) != 0;
        logFile->info("{} {}.{}.{}: FOV Multiplier={:.3f}, UI Scale={:.3f}", fixName,
                      VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH, fovMultiplier,
                      uiScale);
        KeepBorderless();

        imageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(imageBase + dos->e_lfanew);
        imageSize = nt->OptionalHeader.SizeOfImage;

        if (!InstallFovHook())
        {
            Notify("Palworld_ARFix: unsupported game version. See Palworld_ARFix.log.");
            return 0;
        }
        if (std::isfinite(hudMaxAspect) && !Hud::Install())
            logFile->warn("HUD MaxRatio is not applied");
        if (uiScale != 1.0f && !InstallUiScaleHook())
            logFile->warn("UI Scale is not applied");
        if (logStats)
            if (const HANDLE thread = CreateThread(nullptr, 0, StatsLoop, nullptr, 0, nullptr))
                CloseHandle(thread);
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        ownModule = module;
        DisableThreadLibraryCalls(module);
        const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr);
        if (!thread)
            return FALSE;
        CloseHandle(thread);
    }
    return TRUE;
}
