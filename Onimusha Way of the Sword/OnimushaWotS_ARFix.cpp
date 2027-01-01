#include "stdafx.h"
#include <windows.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#if !defined(_M_X64)
#error Onimusha: Way of the Sword is a 64-bit game. Compile this project as x64.
#endif

namespace fs = std::filesystem;

namespace
{
    HMODULE exeModule = GetModuleHandleW(nullptr);
    fs::path FixPath;
    constexpr char sConfigFile[] = "OnimushaWotS_ARFix.ini";
    constexpr char sLogFile[] = "OnimushaWotS_ARFix.log";
    constexpr wchar_t sCompatFile[] = L"OnimushaWotS_Compat.asi";
    constexpr char sFrameworkConfig[] = "re2_fw_config.txt";
    constexpr char sLoader[] = "winhttp.dll";
    constexpr char sOldLoader[] = "dinput8.dll";
    constexpr char sRetiredLoader[] = "dinput8.dll.old";

    struct Settings
    {
        bool windowEnabled = true;
        bool borderless = true;
        int width = 0;
        int height = 0;
        bool forceFit = true;
        float fovScale = 1.0f;
    } settings;

    struct Region
    {
        std::uint8_t* start;
        size_t size;
    };

    SafetyHookMid cameraHook{};
    SafetyHookMid projectionHook{};
    std::atomic<std::uintptr_t> mainCamera{ 0 };
    int projectionCameraReg = -1;

    bool FrameworkLoaded()
    {
        const HMODULE framework = GetModuleHandleW(L"dinput8.dll");
        return framework && GetProcAddress(framework, "igGetCurrentContext");
    }

    bool FrameworkFixesAspect()
    {
        if (!FrameworkLoaded()) return false;
        std::ifstream config(FixPath / sFrameworkConfig);
        for (std::string line; std::getline(config, line);) {
            if (line.rfind("Graphics_UltrawideFix=", 0) == 0) return line.find("true") != std::string::npos;
        }
        return false;
    }

    std::uintptr_t Rva(const void* p)
    {
        return reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(exeModule);
    }

    std::vector<Region> ImageRegions(bool executableOnly)
    {
        std::vector<Region> regions;
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto dos = reinterpret_cast<PIMAGE_DOS_HEADER>(base);
        auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + dos->e_lfanew);
        std::uint8_t* end = base + nt->OptionalHeader.SizeOfImage;
        constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

        MEMORY_BASIC_INFORMATION mbi{};
        for (std::uint8_t* addr = base; addr < end; addr = static_cast<std::uint8_t*>(mbi.BaseAddress) + mbi.RegionSize) {
            if (!VirtualQuery(addr, &mbi, sizeof(mbi))) break;
            if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) continue;
            if (executableOnly && !(mbi.Protect & executable)) continue;
            auto start = static_cast<std::uint8_t*>(mbi.BaseAddress);
            size_t size = mbi.RegionSize;
            if (start + size > end) size = end - start;
            regions.push_back({ start, size });
        }
        return regions;
    }

    template <typename T>
    T& At(std::uintptr_t base, size_t offset)
    {
        return *reinterpret_cast<T*>(base + offset);
    }

    constexpr size_t DisplayTypeOffset = 0x70;
    constexpr size_t OutputSizeOffset = 0x30;

    std::uintptr_t sceneViewType = 0;

    constexpr DWORD ReadableProtect = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

    bool Readable(std::uintptr_t start, size_t size)
    {
        const auto end = start + size;
        if (start < 0x10000 || end < start || end > 0x7FFFFFFF0000ull) return false;
        MEMORY_BASIC_INFORMATION mbi{};
        for (auto addr = start; addr < end; addr = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
            if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) return false;
            if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(mbi.Protect & ReadableProtect)) return false;
        }
        return true;
    }

    bool PoolString(std::uintptr_t pool, size_t poolSize, std::uint32_t offset, const char* text)
    {
        const size_t length = std::strlen(text) + 1;
        return offset + length <= poolSize && !std::memcmp(reinterpret_cast<const char*>(pool + offset), text, length);
    }

    bool ReadTypes(std::uintptr_t tdb)
    {
        const auto version = At<std::uint32_t>(tdb, 4);
        if (version < 74 || version > 90) return false;
        const auto numTypes = At<std::uint32_t>(tdb, 0x8);
        const auto numImpls = At<std::uint32_t>(tdb, 0x1C);
        const auto poolSize = At<std::uint32_t>(tdb, 0x58);
        const auto types = At<std::uintptr_t>(tdb, 0x68);
        const auto impls = At<std::uintptr_t>(tdb, 0x70);
        const auto pool = At<std::uintptr_t>(tdb, 0xD8);
        if (!numTypes || numTypes >= (1u << 19) || !numImpls || numImpls >= (1u << 19) || !types || !impls || !pool || !poolSize) return false;
        if (!Readable(types, numTypes * 0x50ull) || !Readable(impls, numImpls * 0x30ull) || !Readable(pool, poolSize)) return false;

        for (std::uint32_t i = 0; i < numTypes; ++i) {
            const auto record = types + i * 0x50ull;
            const auto impl = (At<std::uint64_t>(record, 8) >> 38) & 0x3FFFF;
            if (impl >= numImpls) continue;
            const auto name = At<std::uint32_t>(impls + impl * 0x30, 0);
            const auto ns = At<std::uint32_t>(impls + impl * 0x30, 4);
            if (PoolString(pool, poolSize, name, "SceneView") && PoolString(pool, poolSize, ns, "via")) {
                sceneViewType = At<std::uintptr_t>(record, 0x40);
                SPDLOG_INFO("Type database version {} found; scene view type size 0x{:X}.", version, At<std::uint32_t>(record, 0x14));
                return sceneViewType != 0;
            }
        }
        return false;
    }

    bool ScanForTypes(std::uintptr_t start, size_t size)
    {
        for (size_t i = 0; i + 0x100 <= size; i += 4) {
            if (At<std::uint32_t>(start, i) == 0x00424454u && ReadTypes(start + i)) return true;
        }
        return false;
    }

    bool FindSceneViewType()
    {
        for (int attempt = 0; attempt < 120; ++attempt) {
            for (const auto& r : ImageRegions(false)) {
                if (ScanForTypes(reinterpret_cast<std::uintptr_t>(r.start), r.size)) return true;
            }
            Sleep(1000);
        }
        return false;
    }

    std::set<std::uintptr_t> arenas;

    void ScanHeapRegion(std::uintptr_t start, size_t size, std::vector<std::uintptr_t>& views)
    {
        __try {
            const auto* p = reinterpret_cast<const std::uintptr_t*>(start);
            for (size_t i = 0, n = size / sizeof(std::uintptr_t); i < n; ++i) {
                if (p[i] == sceneViewType) views.push_back(reinterpret_cast<std::uintptr_t>(p + i));
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    std::vector<std::uintptr_t> FindSceneViews(bool full)
    {
        std::vector<std::uintptr_t> views;
        std::set<std::uintptr_t> found;
        MEMORY_BASIC_INFORMATION mbi{};
        for (std::uintptr_t addr = 0x10000; addr < 0x7FFFFFFF0000ull; addr = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
            if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) break;
            if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE || mbi.Protect != PAGE_READWRITE) continue;
            const auto allocation = reinterpret_cast<std::uintptr_t>(mbi.AllocationBase);
            if (!full && !arenas.count(allocation)) continue;
            const size_t before = views.size();
            ScanHeapRegion(reinterpret_cast<std::uintptr_t>(mbi.BaseAddress), mbi.RegionSize, views);
            if (views.size() != before) found.insert(allocation);
        }
        if (full) arenas = found;
        else arenas.insert(found.begin(), found.end());
        return views;
    }

    int FitSceneView(std::uintptr_t view)
    {
        __try {
            auto& displayType = At<std::int32_t>(view, DisplayTypeOffset);
            const float* size = &At<float>(view, OutputSizeOffset);
            if (displayType <= 0 || displayType > 0x20) return 0;
            if (!(size[0] > 0.0f && size[0] < 65536.0f && size[1] > 0.0f && size[1] < 65536.0f)) return 0;
            const int old = displayType;
            displayType = 0;
            return old;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return 0;
    }

    DWORD WINAPI LetterboxThread(void*)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        if (!FindSceneViewType()) {
            SPDLOG_ERROR("Scene view type not found; letterbox not removed.");
            return 1;
        }
        std::set<int> logged;
        for (unsigned tick = 0;; ++tick) {
            const bool full = arenas.empty() || tick % 50 == 0;
            for (auto view : FindSceneViews(full)) {
                if (const int old = FitSceneView(view); old && logged.insert(old).second) {
                    SPDLOG_INFO("Scene view display type {} set to Fit.", old);
                }
            }
            Sleep(200);
        }
    }

    struct Pattern
    {
        std::vector<int> bytes;
    };

    Pattern ParsePattern(const char* text)
    {
        Pattern p;
        for (const char* c = text; *c;) {
            if (*c == ' ') { ++c; continue; }
            if (*c == '?') { p.bytes.push_back(-1); while (*c == '?') ++c; continue; }
            p.bytes.push_back(static_cast<int>(strtoul(std::string(c, 2).c_str(), nullptr, 16)));
            c += 2;
        }
        return p;
    }

    int ScanRegion(const Pattern& pattern, std::uint8_t* start, size_t size, std::uint8_t** found)
    {
        const size_t n = pattern.bytes.size();
        const int first = pattern.bytes[0];
        int count = 0;
        __try {
            for (size_t i = 0; i + n <= size; ++i) {
                if (start[i] != first) continue;
                size_t j = 1;
                while (j < n && (pattern.bytes[j] < 0 || start[i + j] == pattern.bytes[j])) ++j;
                if (j == n) {
                    *found = start + i;
                    ++count;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return count;
    }

    int FindUnique(const Pattern& pattern, std::uint8_t** found)
    {
        int count = 0;
        for (const auto& r : ImageRegions(true)) count += ScanRegion(pattern, r.start, r.size, found);
        return count;
    }

    std::uintptr_t ContextReg(const SafetyHookContext& ctx, int reg)
    {
        switch (reg) {
        case 0: return ctx.rax;
        case 1: return ctx.rcx;
        case 2: return ctx.rdx;
        case 3: return ctx.rbx;
        case 5: return ctx.rbp;
        case 6: return ctx.rsi;
        case 7: return ctx.rdi;
        default: return 0;
        }
    }

    void InstallFOVHooks()
    {
        const Pattern cameraPattern = ParsePattern("75 ?? C4 ?? ?? 5E ?? C5 FA 11 40 44");
        const Pattern projectionPattern = ParsePattern("C5 FA 10 ?? 38 C5 FA 59 05 ?? ?? ?? ?? C5 FA 59 05 ?? ?? ?? ?? C5 FA 10 ?? 30");

        std::uint8_t* cameraSite = nullptr;
        const int cameraCount = FindUnique(cameraPattern, &cameraSite);
        if (cameraCount != 1) {
            SPDLOG_ERROR("Main camera code found {} times (expected 1); FOV not changed.", cameraCount);
            return;
        }
        std::uint8_t* projectionSite = nullptr;
        const int projectionCount = FindUnique(projectionPattern, &projectionSite);
        if (projectionCount != 1) {
            SPDLOG_ERROR("Camera projection code found {} times (expected 1); FOV not changed.", projectionCount);
            return;
        }
        const std::uint8_t modrm = projectionSite[3];
        if ((modrm & 0xC0) != 0x40 || (modrm & 7) == 4 || (projectionSite[24] & 7) != (modrm & 7)) {
            SPDLOG_ERROR("Unexpected camera projection code; FOV not changed.");
            return;
        }
        projectionCameraReg = modrm & 7;

        std::uint8_t* cameraTarget = cameraSite + 7;
        cameraHook = safetyhook::create_mid(cameraTarget, [](SafetyHookContext& ctx) {
            if (ctx.rax) mainCamera = ctx.rax;
        });
        if (!cameraHook) {
            SPDLOG_ERROR("Main camera hook could not be installed.");
            return;
        }

        std::uint8_t* projectionTarget = projectionSite + 21;
        projectionHook = safetyhook::create_mid(projectionTarget, [](SafetyHookContext& ctx) {
            const std::uintptr_t camera = mainCamera;
            if (camera && ContextReg(ctx, projectionCameraReg) == camera) {
                float halfAngle = ctx.xmm0.f32[0] * settings.fovScale;
                if (halfAngle < 0.001f) halfAngle = 0.001f;
                if (halfAngle > 1.48f) halfAngle = 1.48f;
                ctx.xmm0.f32[0] = halfAngle;
            }
        });
        if (projectionHook) {
            SPDLOG_INFO("Camera FOV hooks installed at RVA 0x{:X} / 0x{:X}.", Rva(cameraTarget), Rva(projectionTarget));
        } else {
            SPDLOG_ERROR("Camera FOV hook could not be installed.");
        }
    }

    struct WindowCandidate
    {
        HWND handle = nullptr;
        std::int64_t area = 0;
    };

    BOOL CALLBACK EnumGameWindow(HWND window, LPARAM parameter)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) || IsIconic(window)) return TRUE;

        RECT client{};
        if (!GetClientRect(window, &client)) return TRUE;

        auto& candidate = *reinterpret_cast<WindowCandidate*>(parameter);
        const auto area = static_cast<std::int64_t>(client.right) * client.bottom;
        if (client.right >= 320 && client.bottom >= 180 && area > candidate.area) {
            candidate.handle = window;
            candidate.area = area;
        }
        return TRUE;
    }

    HWND FindGameWindow()
    {
        WindowCandidate candidate{};
        EnumWindows(EnumGameWindow, reinterpret_cast<LPARAM>(&candidate));
        return candidate.handle;
    }

    bool ResizeWindow(HWND window)
    {
        MONITORINFO monitor{ sizeof(MONITORINFO) };
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;

        RECT client{};
        if (!GetClientRect(window, &client)) return false;
        const int width = settings.width ? settings.width : client.right;
        const int height = settings.height ? settings.height : client.bottom;

        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        const LONG_PTR desiredStyle = settings.borderless
            ? (style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE)) | static_cast<LONG_PTR>(WS_POPUP)
            : style;
        RECT frame{ 0, 0, width, height };
        if (!settings.borderless) {
            AdjustWindowRectEx(&frame, static_cast<DWORD>(desiredStyle), GetMenu(window) != nullptr,
                static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
        }

        const int outerWidth = frame.right - frame.left;
        const int outerHeight = frame.bottom - frame.top;
        const RECT bounds = settings.borderless ? monitor.rcMonitor : monitor.rcWork;
        const int x = bounds.left + (bounds.right - bounds.left - outerWidth) / 2;
        const int y = bounds.top + (bounds.bottom - bounds.top - outerHeight) / 2;

        RECT current{};
        GetWindowRect(window, &current);
        if (style == desiredStyle && current.left == x && current.top == y
            && current.right - current.left == outerWidth && current.bottom - current.top == outerHeight) {
            return false;
        }

        if (style != desiredStyle) SetWindowLongPtrW(window, GWL_STYLE, desiredStyle);
        SetWindowPos(window, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SPDLOG_INFO("Window client size set to {}x{}; borderless={}.", width, height, settings.borderless);
        return true;
    }

    void RefreshRenderSize(HWND window)
    {
        RECT current{};
        if (!GetWindowRect(window, &current)) return;
        const int width = current.right - current.left;
        const int height = current.bottom - current.top;
        constexpr UINT flags = SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE;
        SetWindowPos(window, nullptr, 0, 0, width, height - 1, flags);
        Sleep(200);
        SetWindowPos(window, nullptr, 0, 0, width, height, flags);
        SPDLOG_INFO("Render size refreshed.");
    }

    bool InitializeLogging()
    {
        WCHAR exePath[MAX_PATH] = {};
        if (GetModuleFileNameW(exeModule, exePath, MAX_PATH) == 0) return false;
        FixPath = fs::path(exePath).parent_path();

        std::ofstream clearLog(FixPath / sLogFile, std::ios::trunc);
        if (clearLog.is_open()) clearLog.close();

        try {
            auto logger = std::make_shared<spdlog::logger>(
                "OnimushaWotS_ARFix",
                std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
                    (FixPath / sLogFile).string(), 5 * 1024 * 1024, 1));
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("Onimusha: Way of the Sword Any Aspect Ratio fix initialized.");
            return true;
        } catch (...) {
            return false;
        }
    }

    void SkipByteOrderMark(std::ifstream& file)
    {
        constexpr char mark[] = "\xEF\xBB\xBF";
        char start[3]{};
        file.read(start, sizeof(start));
        if (file && !std::memcmp(start, mark, sizeof(start))) return;
        file.clear();
        file.seekg(0);
    }

    void LoadConfiguration()
    {
        const fs::path path = FixPath / sConfigFile;
        if (!fs::exists(path)) {
            std::ofstream defaultIni(path);
            defaultIni << "[Window]\n"
                       << "Enabled = true\n"
                       << "Borderless = true\n"
                       << "Width = 0\n"
                       << "Height = 0\n\n"
                       << "[Letterbox]\n"
                       << "ForceFit = true\n\n"
                       << "[FOV]\n"
                       << "FOVScale = 1.0\n";
        }
        std::ifstream iniFile(path);
        if (iniFile) {
            SkipByteOrderMark(iniFile);
            inipp::Ini<char> ini;
            ini.parse(iniFile);
            ini.strip_trailing_comments();
            inipp::get_value(ini.sections["Window"], "Enabled", settings.windowEnabled);
            inipp::get_value(ini.sections["Window"], "Borderless", settings.borderless);
            inipp::get_value(ini.sections["Window"], "Width", settings.width);
            inipp::get_value(ini.sections["Window"], "Height", settings.height);
            inipp::get_value(ini.sections["Letterbox"], "ForceFit", settings.forceFit);
            inipp::get_value(ini.sections["FOV"], "FOVScale", settings.fovScale);
        }
        constexpr int useGameSize = 1;
        if (settings.width == useGameSize) {
            settings.width = settings.height = 0;
        } else if (settings.width <= 0 || settings.height <= 0 || settings.width > 16384 || settings.height > 16384) {
            settings.width = GetSystemMetrics(SM_CXSCREEN);
            settings.height = GetSystemMetrics(SM_CYSCREEN);
        }
        if (!(settings.fovScale > 0.0f && settings.fovScale <= 2.0f)) {
            SPDLOG_ERROR("FOVScale {} out of range (0 - 2.0); using 1.0.", settings.fovScale);
            settings.fovScale = 1.0f;
        }
        SPDLOG_INFO("Config: Window={} {}x{} borderless={}, ForceFit={}, FOVScale={:.3f}",
            settings.windowEnabled, settings.width, settings.height, settings.borderless,
            settings.forceFit, settings.fovScale);
    }

    bool SameContent(const fs::path& a, const fs::path& b)
    {
        std::error_code error;
        const auto size = fs::file_size(a, error);
        if (error || size != fs::file_size(b, error) || error) return false;
        std::ifstream first(a, std::ios::binary), second(b, std::ios::binary);
        return first && second && std::equal(std::istreambuf_iterator<char>(first), {}, std::istreambuf_iterator<char>(second), {});
    }

    void RetireOldLoader()
    {
        const fs::path old = FixPath / sOldLoader;
        const fs::path retired = FixPath / sRetiredLoader;
        if (!SameContent(old, FixPath / sLoader)) return;
        std::error_code error;
        if (fs::exists(retired, error) && !SameContent(retired, old)) {
            SPDLOG_WARN("{} is from an older version of this mod, but {} already exists; left unchanged.", sOldLoader, sRetiredLoader);
            return;
        }
        fs::rename(old, retired, error);
        if (error) SPDLOG_WARN("Could not rename the old {}: {}.", sOldLoader, error.message());
        else SPDLOG_INFO("Old {} renamed to {}.", sOldLoader, sRetiredLoader);
    }

    DWORD WINAPI MainThread(void*)
    {
        if (!InitializeLogging()) return 1;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        LoadConfiguration();
        RetireOldLoader();
        const bool frameworkFixes = FrameworkFixesAspect();
        if (FrameworkLoaded()) {
            SPDLOG_INFO("REFramework is loaded; its ultrawide fix is {}.", frameworkFixes ? "on, so aspect ratio and FOV are left to it" : "off");
        }
        if (settings.forceFit && !frameworkFixes) {
            if (HANDLE thread = CreateThread(nullptr, 0, LetterboxThread, nullptr, 0, nullptr)) CloseHandle(thread);
        }
        Sleep(5000);

        if (settings.fovScale != 1.0f && !frameworkFixes) InstallFOVHooks();
        if (!settings.windowEnabled) return 0;

        constexpr int settledChecks = 3;
        for (int unchanged = 0;;) {
            if (HWND window = FindGameWindow()) {
                unchanged = ResizeWindow(window) ? 0 : unchanged + 1;
                if (FrameworkLoaded() && settings.width && unchanged == settledChecks) RefreshRenderSize(window);
            }
            Sleep(1000);
        }
    }

    fs::path ModulePath(HMODULE module)
    {
        WCHAR path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
        return length && length < MAX_PATH ? fs::path(path) : fs::path();
    }

    void LoadCompatModuleFirst(HMODULE self)
    {
        if (FrameworkLoaded()) return;
        const fs::path compat = ModulePath(self).replace_filename(sCompatFile);
        std::error_code error;
        if (fs::exists(compat, error)) LoadLibraryW(compat.c_str());
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        LoadCompatModuleFirst(hModule);
        if (HANDLE thread = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr)) {
            CloseHandle(thread);
        }
    }
    return TRUE;
}
