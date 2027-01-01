#include "stdafx.h"
#include <windows.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <inipp/inipp.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <vector>
#include <string>
#include <cmath>
#include <cstring>

#if !defined(_M_X64)
#error Nioh is a 64-bit game. Compile this project as x64.
#endif

namespace fs = std::filesystem;

namespace
{
    HMODULE exeModule = GetModuleHandleW(nullptr);
    HMODULE thisModule = nullptr;
    fs::path FixPath;
    constexpr char sConfigFile[] = "Nioh_ARFix.ini";
    constexpr char sLogFile[] = "Nioh_ARFix.log";

    int iTargetWidth = 0;
    int iTargetHeight = 0;
    bool keepsGameSize = false;
    float fRenderScale = 1.0f;
    float fFovMultiplier = 1.0f;
    float fTargetAspect = 1.6f;

    constexpr char PATTERN_ASPECTRATIO1[] = "C7 43 50 39 8E E3 3F";
    constexpr char PATTERN_ASPECTRATIO2[] = "00 00 87 44 00 00 F0 44";
    constexpr char PATTERN_ASPECTRATIO3[] = "8B D7 0F 95 05";
    constexpr char PATTERN_RESOLUTION[] = "80 07 00 00 38 04 00 00 00 00 00 00 00 00 00 00";
    constexpr char PATTERN_PERSPECTIVE[] = "40 53 48 83 EC 40 F3 0F 59 0D ?? ?? ?? ?? 48 8B D9 0F 29 74 24 30 0F 28 F3";

    constexpr char PATTERN_MOVIE_RECT[] = "8B 48 50 89 4D ?? 48 8B CB 8B 40 54 C7 45 ?? FF FF FF FF 44 8B 4D ?? 89 45 ?? F3 0F 11 74 24 20 E8";

    SafetyHookMid perspectiveHook;
    SafetyHookMid movieHook;

    std::vector<int> ParsePattern(const char* pattern)
    {
        std::vector<int> bytes;
        const char* end = pattern + std::strlen(pattern);
        for (char* cur = const_cast<char*>(pattern); cur < end; ++cur) {
            if (*cur == ' ') continue;
            if (*cur == '?') {
                if (cur[1] == '?') ++cur;
                bytes.push_back(-1);
            } else {
                bytes.push_back(static_cast<int>(std::strtoul(cur, &cur, 16)));
                --cur;
            }
        }
        return bytes;
    }

    std::vector<std::uint8_t*> FindAll(const char* signature)
    {
        std::vector<std::uint8_t*> results;
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
        auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + dos->e_lfanew);
        auto section = IMAGE_FIRST_SECTION(nt);
        auto pattern = ParsePattern(signature);
        const size_t n = pattern.size();

        for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
            if (std::memcmp(section->Name, ".bind", 5) == 0) continue;
            size_t size = section->Misc.VirtualSize;
            if (size < n) continue;
            std::uint8_t* start = base + section->VirtualAddress;
            for (size_t i = 0; i + n <= size; ++i) {
                bool found = true;
                for (size_t j = 0; j < n; ++j) {
                    if (pattern[j] != -1 && start[i + j] != pattern[j]) { found = false; break; }
                }
                if (found) {
                    results.push_back(start + i);
                    i += n - 1;
                }
            }
        }
        return results;
    }

    void WriteMemory(void* address, const void* data, size_t size)
    {
        DWORD oldProtect;
        if (VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            std::memcpy(address, data, size);
            VirtualProtect(address, size, oldProtect, &oldProtect);
            FlushInstructionCache(GetCurrentProcess(), address, size);
        }
    }

    bool ExpectCount(const char* name, size_t expected, size_t actual)
    {
        if (actual != expected) {
            SPDLOG_ERROR("{}: expected {} match(es), found {}. Unsupported game version?", name, expected, actual);
            return false;
        }
        return true;
    }

    bool InitializeLogging()
    {
        WCHAR dllPath[MAX_PATH] = {};
        if (GetModuleFileNameW(thisModule, dllPath, MAX_PATH) == 0) return false;
        FixPath = fs::path(dllPath).parent_path();

        std::ofstream clearLog(FixPath / sLogFile, std::ios::trunc);
        if (clearLog.is_open()) clearLog.close();

        try {
            auto logger = std::make_shared<spdlog::logger>(
                "Nioh_ARFix",
                std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
                    (FixPath / sLogFile).string(), 5 * 1024 * 1024, 1));
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("Nioh Any Aspect Ratio fix initialized.");
            return true;
        } catch (...) {
            return false;
        }
    }

    void ChooseSize()
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        constexpr int useGameSize = 1;
        keepsGameSize = iTargetWidth == useGameSize;
        if (keepsGameSize) {
            iTargetWidth = 1920;
            iTargetHeight = 1080;
        }
        if (iTargetWidth < 320 || iTargetHeight < 180 || iTargetWidth > 16384 || iTargetHeight > 16384) {
            iTargetWidth = GetSystemMetrics(SM_CXSCREEN);
            iTargetHeight = GetSystemMetrics(SM_CYSCREEN);
        }
    }

    bool LoadConfiguration()
    {
        const fs::path path = FixPath / sConfigFile;
        if (!fs::exists(path)) {
            std::ofstream defaultIni(path);
            defaultIni << "[Resolution]\n"
                       << "; 0 = your screen size. 1 = the resolution picked in the launcher.\n"
                       << "; Any other size is forced, for example 1280 and 800.\n"
                       << "Width = 0\nHeight = 0\n\n"
                       << "; Internal render resolution = Width/Height x RenderScale.\n"
                       << "; Below 1.0 improves performance. Does not affect the UI.\n"
                       << "RenderScale = 1.0\n\n"
                       << "[FOV]\n"
                       << "; 1.0 = the 16:9 horizontal FOV. Wider screens see more at the sides.\n"
                       << "; 1.1 = 110%, 0.9 = 90% (range 0.5 to 2.0).\n"
                       << "Multiplier = 1.0\n";
            defaultIni.close();
            SPDLOG_INFO("Created default config {}.", sConfigFile);
        }

        std::ifstream iniFile(path);
        if (!iniFile) return false;

        inipp::Ini<char> ini;
        ini.parse(iniFile);
        ini.strip_trailing_comments();

        inipp::get_value(ini.sections["Resolution"], "Width", iTargetWidth);
        inipp::get_value(ini.sections["Resolution"], "Height", iTargetHeight);
        inipp::get_value(ini.sections["Resolution"], "RenderScale", fRenderScale);
        inipp::get_value(ini.sections["FOV"], "Multiplier", fFovMultiplier);

        ChooseSize();
        if (!(fRenderScale > 0.1f)) fRenderScale = 1.0f;
        if (fRenderScale > 4.0f) fRenderScale = 4.0f;
        if (!(fFovMultiplier >= 0.5f && fFovMultiplier <= 2.0f)) {
            SPDLOG_ERROR("FOV Multiplier must be 0.5-2.0; using 1.0.");
            fFovMultiplier = 1.0f;
        }

        if (keepsGameSize) SPDLOG_INFO("Resolution: picked in the launcher.");
        else SPDLOG_INFO("Resolution: {}x{}.", iTargetWidth, iTargetHeight);
        SPDLOG_INFO("RenderScale {:.2f}, FOV Multiplier {:.2f}", fRenderScale, fFovMultiplier);
        return true;
    }

    struct ResolutionEntry
    {
        int width, height, unused[2];
        bool IsListed() const {
            return width >= 640 && width <= 7680 && !unused[0] && !unused[1]
                && std::abs(static_cast<float>(width) / static_cast<float>((std::max)(height, 1)) - 16.0f / 9.0f) < 0.01f;
        }
    };

    int ReplaceWholeList(std::uint8_t* known, int width, int height)
    {
        auto* first = reinterpret_cast<ResolutionEntry*>(known);
        auto* last = first;
        while (first[-1].IsListed() && first[-1].width > first->width) --first;
        while (last[1].IsListed() && last[1].width < last->width) ++last;
        const ResolutionEntry replacement{ width, height, {} };
        for (auto* entry = first; entry <= last; ++entry) WriteMemory(entry, &replacement, sizeof(replacement));
        return static_cast<int>(last - first) + 1;
    }

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result) {
        DWORD process = 0;
        RECT client{};
        GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) || GetWindow(window, GW_OWNER)
            || !GetClientRect(window, &client) || client.right < 320 || client.bottom < 180) return TRUE;
        *reinterpret_cast<HWND*>(result) = window;
        return FALSE;
    }

    void FitWindow(HWND window) {
        MONITORINFO monitor{ sizeof(monitor) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        const RECT& screen = monitor.rcMonitor;
        const int screenWidth = screen.right - screen.left, screenHeight = screen.bottom - screen.top;
        const double scale = (std::min)({ 1.0, static_cast<double>(screenWidth) / iTargetWidth, static_cast<double>(screenHeight) / iTargetHeight });
        const int w = static_cast<int>(std::lround(iTargetWidth * scale)), h = static_cast<int>(std::lround(iTargetHeight * scale));
        const int x = screen.left + (screenWidth - w) / 2, y = screen.top + (screenHeight - h) / 2;
        const RECT wanted{ x, y, x + w, y + h };
        RECT current{};
        GetWindowRect(window, &current);
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        const bool framed = (style & WS_OVERLAPPEDWINDOW) != 0;
        if (!framed && EqualRect(&current, &wanted)) return;
        if (framed) SetWindowLongPtrW(window, GWL_STYLE, (style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) | static_cast<LONG_PTR>(WS_POPUP));
        SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SPDLOG_INFO("Borderless window {}x{} at {},{}.", w, h, x, y);
    }

    DWORD WINAPI KeepBorderlessThread(void*) {
        for (;; Sleep(1000)) {
            HWND window = nullptr;
            EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
            if (window) FitWindow(window);
        }
    }

    void KeepBorderless() {
        if (keepsGameSize) return;
        if (HANDLE thread = CreateThread(nullptr, 0, KeepBorderlessThread, nullptr, 0, nullptr)) CloseHandle(thread);
    }

    void ApplyDataPatches()
    {
        const float ratio = static_cast<float>(iTargetWidth) / static_cast<float>(iTargetHeight);
        float ratioWidth = 1920.0f;
        float ratioHeight = 1080.0f;
        if (ratio < 1.77777f) ratioHeight = ratioWidth / ratio;
        else ratioWidth = ratioHeight * ratio;

        auto ar2 = FindAll(PATTERN_ASPECTRATIO2);
        if (ExpectCount("PATTERN_ASPECTRATIO2", 1, ar2.size())) {
            float pair[2] = { ratioHeight, ratioWidth };
            WriteMemory(ar2[0], pair, sizeof(pair));
            SPDLOG_INFO("Aspect ratio #2 patched -> {:.2f}x{:.2f}", ratioWidth, ratioHeight);
        }

        if (keepsGameSize) return;
        auto res = FindAll(PATTERN_RESOLUTION);
        if (ExpectCount("PATTERN_RESOLUTION", 2, res.size())) {
            const int renderWidth = static_cast<int>(std::lround(iTargetWidth * fRenderScale));
            const int renderHeight = static_cast<int>(std::lround(iTargetHeight * fRenderScale));
            const int screens = ReplaceWholeList(res[0], iTargetWidth, iTargetHeight);
            const int renders = ReplaceWholeList(res[1], renderWidth, renderHeight);
            SPDLOG_INFO("Resolution patched -> screen {}x{} ({} entries), render {}x{} ({} entries)",
                        iTargetWidth, iTargetHeight, screens, renderWidth, renderHeight, renders);
        }
    }

    void AdjustFov(SafetyHookContext& ctx)
    {
        const float aspect = ctx.xmm2.f32[0];
        const float fovIn = ctx.xmm1.f32[0];

        static float seen[16];
        static int seenCount = 0;
        bool known = false;
        for (int i = 0; i < seenCount; ++i) known |= std::fabs(seen[i] - aspect) < 0.001f;
        const bool target = std::fabs(aspect - fTargetAspect) < 0.001f;

        if (target && fovIn > 0.0f && fovIn < 3.1f) {
            constexpr float nativeAspect = 16.0f / 9.0f;
            const float hfov = 2.0f * std::atan(std::tan(fovIn * 0.5f) * nativeAspect);
            const float hfovOut = (std::min)(hfov * fFovMultiplier, 170.0f * 0.0174532925f);
            const float tanH = std::tan(hfovOut * 0.5f) * (std::max)(1.0f, aspect / nativeAspect);
            ctx.xmm1.f32[0] = 2.0f * std::atan(tanH / aspect);
        }

        if (!known && seenCount < 16) {
            seen[seenCount++] = aspect;
            SPDLOG_INFO("View aspect {:.4f}: vFOV {:.2f} -> {:.2f}{}", aspect, fovIn * 57.29578f,
                        ctx.xmm1.f32[0] * 57.29578f, target ? "" : " (not the game view, unchanged)");
        }
    }

    void FitMovie(SafetyHookContext& ctx)
    {
        auto rect = reinterpret_cast<int*>(ctx.rdx);
        const int w = rect[2];
        const int h = rect[3];
        if (rect[0] != 0 || rect[1] != 0 || w <= 0 || h <= 0) return;
        // The movie target is stretched to the whole screen afterwards
        constexpr float nativeAspect = 16.0f / 9.0f;
        if (std::fabs(fTargetAspect - nativeAspect) < 0.01f) return;
        if (fTargetAspect > nativeAspect) {
            const int fitW = static_cast<int>(std::lround(w * nativeAspect / fTargetAspect));
            rect[0] = (w - fitW) / 2;
            rect[2] = rect[0] + fitW;
        } else {
            const int fitH = static_cast<int>(std::lround(h * fTargetAspect / nativeAspect));
            rect[1] = (h - fitH) / 2;
            rect[3] = rect[1] + fitH;
        }
        static bool logged = false;
        if (!logged) {
            logged = true;
            SPDLOG_INFO("Movie rect 0,0-{},{} -> {},{}-{},{}", w, h, rect[0], rect[1], rect[2], rect[3]);
        }
    }

    bool CodeIsDecrypted()
    {
        return FindAll(PATTERN_ASPECTRATIO1).size() == 1;
    }

    void ApplyCodePatches()
    {
        const float ratio = static_cast<float>(iTargetWidth) / static_cast<float>(iTargetHeight);

        auto ar1 = FindAll(PATTERN_ASPECTRATIO1);
        if (ExpectCount("PATTERN_ASPECTRATIO1", 1, ar1.size())) {
            WriteMemory(ar1[0] + 3, &ratio, sizeof(ratio));
            SPDLOG_INFO("Aspect ratio #1 patched -> {:.5f}", ratio);
        }

        // setne byte [rip+disp32] -> mov byte [rip+disp32], 0 (same length)
        auto ar3 = FindAll(PATTERN_ASPECTRATIO3);
        if (ExpectCount("PATTERN_ASPECTRATIO3", 2, ar3.size())) {
            for (auto p : ar3) {
                std::uint8_t patch[7] = { 0xC6, 0x05, p[5], p[6], p[7], p[8], 0x00 };
                WriteMemory(p + 2, patch, sizeof(patch));
            }
            SPDLOG_INFO("Aspect ratio #3 patched (2 sites).");
        }

        fTargetAspect = ratio;
        auto persp = FindAll(PATTERN_PERSPECTIVE);
        if (ExpectCount("PATTERN_PERSPECTIVE", 1, persp.size())) {
            auto hook = SafetyHookMid::create(persp[0], AdjustFov);
            if (hook) {
                perspectiveHook = std::move(*hook);
                SPDLOG_INFO("FOV hook installed.");
            } else {
                SPDLOG_ERROR("FOV hook failed.");
            }
        }

        auto movie = FindAll(PATTERN_MOVIE_RECT);
        if (ExpectCount("PATTERN_MOVIE_RECT", 1, movie.size())) {
            auto hook = SafetyHookMid::create(movie[0] + 0x20, FitMovie);
            if (hook) {
                movieHook = std::move(*hook);
                SPDLOG_INFO("Movie hook installed.");
            } else {
                SPDLOG_ERROR("Movie hook failed.");
            }
        }
    }

    DWORD WINAPI WaitForDecryptThread(void*)
    {
        // .text is encrypted by SteamStub until the game entry point runs
        for (int i = 0; i < 30000; ++i) {
            if (CodeIsDecrypted()) {
                ApplyCodePatches();
                SPDLOG_INFO("Deployment complete (after {} ms wait).", i);
                return 0;
            }
            Sleep(1);
        }
        SPDLOG_ERROR("Timed out waiting for game code. Unsupported game version?");
        return 1;
    }

    void Initialize()
    {
        if (!InitializeLogging()) return;
        if (!LoadConfiguration()) return;

        ApplyDataPatches();
        KeepBorderless();

        if (CodeIsDecrypted()) {
            ApplyCodePatches();
            SPDLOG_INFO("Deployment complete.");
        } else {
            SPDLOG_INFO("Game code still encrypted; waiting for SteamStub.");
            if (HANDLE thread = CreateThread(nullptr, 0, WaitForDecryptThread, nullptr, 0, nullptr)) {
                CloseHandle(thread);
            }
        }
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        thisModule = hModule;
        Initialize();
    }
    return TRUE;
}
