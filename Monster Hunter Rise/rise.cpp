#include "stdafx.h"
#include "version.h"
#include "helper.hpp"

#ifdef _DEBUG
    #define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_DEBUG
#else
    #define SPDLOG_ACTIVE_LEVEL SPDLOG_LEVEL_INFO
#endif

#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <safetyhook.hpp>
#include <inipp/inipp.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <atomic>
#include <mutex>
#include <set>
#include <string>

HMODULE exeModule = GetModuleHandle(NULL);
HMODULE thisModule;

std::shared_ptr<spdlog::logger> logger;
std::string sLogFile = sFixName + ".log";
std::filesystem::path ExePath;
std::string sExeName;

inipp::Ini<char> ini;
std::string sConfigFile = sFixName + ".ini";
std::filesystem::path FixPath;

float fTargetWidth = 0.0f;
float fTargetHeight = 0.0f;
float fTargetRatio = 1.6f;
bool bFitScreen = true;
bool bAlignHud = true;
float fFovMultiplier = 1.0f;

template<typename T>
T GetConfigAndLog(inipp::Ini<char>& ini, const std::string& section, const std::string& key, T defaultValue)
{
    T value = defaultValue;
    inipp::get_value(ini.sections[section], key, value);
    SPDLOG_INFO("Config Parse: [{}]: {} = {}", section, key, value);
    return value;
}

void Logging()
{
    WCHAR dllPath[_MAX_PATH] = {0};
    GetModuleFileNameW(thisModule, dllPath, MAX_PATH);
    FixPath = dllPath;
    FixPath = FixPath.remove_filename();

    WCHAR gameExePath[_MAX_PATH] = {0};
    GetModuleFileNameW(exeModule, gameExePath, MAX_PATH);
    ExePath = gameExePath;
    sExeName = ExePath.filename().string();
    ExePath = ExePath.remove_filename();

    try
    {
        std::ofstream file(ExePath / sLogFile, std::ios::trunc);
        if (file.is_open()) file.close();

        logger = std::make_shared<spdlog::logger>(sFixName, std::make_shared<spdlog::sinks::rotating_file_sink_mt>((ExePath / sLogFile).string(), 10 * 1024 * 1024, 1));
        spdlog::set_default_logger(logger);
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
        spdlog::flush_on(spdlog::level::debug);
        spdlog::set_level(spdlog::level::debug);

        SPDLOG_INFO("----------");
        SPDLOG_INFO("{:s} v{:s}", sFixName, sFixVersion);
        SPDLOG_INFO("----------");
    }
    catch (const spdlog::spdlog_ex &ex) {}
}

namespace Window {
int width = 0;
int height = 0;
bool keepsGameSize = false;

void ChooseSize() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    constexpr int useGameSize = 1;
    keepsGameSize = width == useGameSize;
    if (width < 320 || height < 180 || width > 16384 || height > 16384) {
        width = GetSystemMetrics(SM_CXSCREEN);
        height = GetSystemMetrics(SM_CYSCREEN);
    }
    if (keepsGameSize) SPDLOG_INFO("Resolution: picked in the game.");
    else SPDLOG_INFO("Resolution: {}x{}.", width, height);
}

float Ratio() { return static_cast<float>(width) / static_cast<float>(height); }

BOOL CALLBACK FindGameWindow(HWND window, LPARAM result) {
    DWORD process = 0;
    RECT client{};
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) || GetWindow(window, GW_OWNER)
        || !GetClientRect(window, &client) || client.right < 320 || client.bottom < 180) return TRUE;
    *reinterpret_cast<HWND*>(result) = window;
    return FALSE;
}

void Fit(HWND window) {
    MONITORINFO monitor{ sizeof(monitor) };
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const RECT& screen = monitor.rcMonitor;
    const int screenWidth = screen.right - screen.left, screenHeight = screen.bottom - screen.top;
    const double scale = (std::min)({ 1.0, static_cast<double>(screenWidth) / width, static_cast<double>(screenHeight) / height });
    const int w = static_cast<int>(std::lround(width * scale)), h = static_cast<int>(std::lround(height * scale));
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

DWORD WINAPI Thread(void*) {
    for (;; Sleep(1000)) {
        HWND window = nullptr;
        EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
        if (window) Fit(window);
    }
}

void Install() {
    if (keepsGameSize) return;
    if (HANDLE thread = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(thread);
}
}

bool AutomaticRatio() { return !(fTargetWidth > 0.0f && fTargetHeight > 0.0f); }

void Configuration()
{
    std::ifstream iniFile(FixPath / sConfigFile);
    if (!iniFile) {
        SPDLOG_WARN("Could not locate config file {}. Using defaults.", sConfigFile);
    }

    SPDLOG_INFO("Config File: {}", (FixPath / sConfigFile).string());
    ini.parse(iniFile);
    ini.strip_trailing_comments();

    fTargetWidth = GetConfigAndLog(ini, "AspectRatio", "TargetWidth", 0.0f);
    fTargetHeight = GetConfigAndLog(ini, "AspectRatio", "TargetHeight", 0.0f);
    bFitScreen = GetConfigAndLog(ini, "FitScreen", "Enabled", true);
    bAlignHud = GetConfigAndLog(ini, "FitScreen", "AlignHUD", true);
    fFovMultiplier = std::clamp(GetConfigAndLog(ini, "FOV", "Multiplier", 1.0f), 0.5f, 2.0f);

    Window::width = GetConfigAndLog(ini, "Resolution", "Width", 0);
    Window::height = GetConfigAndLog(ini, "Resolution", "Height", 0);
    Window::ChooseSize();
    fTargetRatio = AutomaticRatio() ? Window::Ratio() : fTargetWidth / fTargetHeight;

    SPDLOG_INFO("Target Ratio: {}{}", fTargetRatio, AutomaticRatio() ? " (automatic)" : "");
    SPDLOG_INFO("----------");
}

constexpr size_t CameraVerticalOffset = 0x40;
constexpr size_t CameraAspectOffset = 0x44;
constexpr float DefaultRatio = 16.0f / 9.0f;

float AdjustFov(float fov, float ratio, bool vertical)
{
    constexpr float Degrees = 180.0f / 3.14159265f;
    if (!(fov > 1.0f && fov < 179.0f)) return fov;
    fov = std::min(fov * fFovMultiplier, 170.0f);
    if (vertical || !(ratio > DefaultRatio + 0.01f && ratio < 16.0f)) return fov;
    const float halfTan = std::tan(fov * 0.5f / Degrees) / DefaultRatio * ratio;
    return std::min(2.0f * std::atan(halfTan) * Degrees, 170.0f);
}

void ApplyMHRFovFix()
{
    std::uint8_t* FovScanResult = Memory::PatternScan(exeModule, "F3 0F 10 47 38 F3 0F 59 05 ?? ?? ?? ?? 0F 29 74 24 30 F3 0F 10 77 30");

    if (!FovScanResult) {
        SPDLOG_ERROR("MHR FOV Fix: Pattern scan failed. Check if game updated.");
        return;
    }
    SPDLOG_INFO("MHR FOV Fix: Found pattern! Hooking...");

    static SafetyHookMid FovMidHook{};
    FovMidHook = safetyhook::create_mid(FovScanResult + 5,
        [](SafetyHookContext& ctx) {
            const bool vertical = *reinterpret_cast<std::uint8_t*>(ctx.rdi + CameraVerticalOffset) != 0;
            const float ratio = *reinterpret_cast<float*>(ctx.rdi + CameraAspectOffset);
            ctx.xmm0.f32[0] = AdjustFov(ctx.xmm0.f32[0], ratio, vertical);
        });
}

void ApplyMHRAspectRatioFix()
{
    std::uint8_t* ARScanResult = Memory::PatternScan(exeModule, "F3 44 0F 5E F6 F3 44 0F 11 70 44");

    if (ARScanResult) {
        SPDLOG_INFO("MHR Aspect Ratio Fix: Found pattern! Hooking...");

        static SafetyHookMid ARMidHook{};
        ARMidHook = safetyhook::create_mid(ARScanResult,
            [](SafetyHookContext& ctx) {
                float width = ctx.xmm14.f32[0];
                float height = ctx.xmm6.f32[0];

                if (height > 0.001f) {
                    float originalRatio = width / height;

                    if (std::fabs(originalRatio - DefaultRatio) < 0.05f) {
                        ctx.xmm14.f32[0] = height * fTargetRatio;
                    }
                }
            });
    }
    else {
        SPDLOG_ERROR("MHR Aspect Ratio Fix: Pattern scan failed. Check if game updated.");
    }
}

namespace FitScreen
{
    constexpr size_t DisplayTypeOffset = 0x68;
    constexpr size_t OutputSizeOffset = 0x30;
    constexpr size_t NameOffset = 0x10;
    constexpr size_t ParentOffset = 0x30;
    constexpr size_t NextOffset = 0x38;
    constexpr size_t DirtyOffset = 0x4E;
    constexpr size_t FlagsOffset = 0x50;
    constexpr size_t ChildOffset = 0x118;
    constexpr size_t GuiViewOffset = 0x78;
    constexpr size_t GameObjectOffset = 0x10;
    constexpr size_t GameObjectNameOffset = 0x28;
    constexpr std::uint64_t AdjustBit = 1ull << 17;
    constexpr int AnchorShift = 38;
    constexpr std::uint64_t AnchorMask = 0xFull << AnchorShift;

    enum Anchor : std::uint64_t { LeftTop = 0, LeftBottom = 2, CenterTop = 3, CenterCenter = 4, CenterBottom = 5 };

    std::uintptr_t sceneViewType = 0;
    std::uintptr_t guiViewType = 0;
    std::atomic<bool> wideScreen{ false };
    std::set<std::uintptr_t> arenas;
    std::set<std::uintptr_t> blocks;
    std::set<std::string> logged;
    constexpr std::uintptr_t BlockSize = 0x10000;
    constexpr size_t ChunkSize = 16u << 20;

    template <typename T>
    T& At(std::uintptr_t base, size_t offset)
    {
        return *reinterpret_cast<T*>(base + offset);
    }

    bool Pointer(std::uintptr_t p)
    {
        return p > 0x10000 && p < 0x7FFFFFFF0000ull && !(p & 7);
    }

    void LogOnce(const char* text)
    {
        if (logged.insert(text).second) SPDLOG_INFO("{}", text);
    }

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

    bool PoolString(std::uintptr_t pool, size_t poolSize, std::int32_t offset, const char* text)
    {
        const size_t length = std::strlen(text) + 1;
        return offset >= 0 && static_cast<size_t>(offset) + length <= poolSize && !std::memcmp(reinterpret_cast<const char*>(pool + offset), text, length);
    }

    bool ReadTypes(std::uintptr_t tdb)
    {
        const auto version = At<std::uint32_t>(tdb, 4);
        if (version < 69 || version > 90) return false;
        const auto numTypes = At<std::uint32_t>(tdb, version <= 71 ? 0xC : 0x8);
        if (!numTypes || numTypes >= (1u << 19)) return false;
        const auto types = At<std::uintptr_t>(tdb, 0x60);
        const auto impls = At<std::uintptr_t>(tdb, 0x68);
        const auto pool = At<std::uintptr_t>(tdb, 0xD0);
        const auto bytes = At<std::uintptr_t>(tdb, 0xD8);
        if (!Pointer(types) || !Pointer(impls) || !pool || bytes <= pool || bytes - pool > (1ull << 30)) return false;
        if (!Readable(types, numTypes * 0x48ull) || !Readable(pool, bytes - pool)) return false;

        std::uint64_t implCount = 0;
        for (std::uint32_t i = 0; i < numTypes; ++i) {
            implCount = std::max<std::uint64_t>(implCount, ((At<std::uint64_t>(types + i * 0x48ull, 8) >> 38) & 0x3FFFF) + 1);
        }
        if (!Readable(impls, implCount * 0x30)) return false;

        const size_t poolSize = bytes - pool;
        std::uintptr_t scene = 0, gui = 0;
        for (std::uint32_t i = 0; i < numTypes; ++i) {
            const auto record = types + i * 0x48ull;
            const auto impl = impls + ((At<std::uint64_t>(record, 8) >> 38) & 0x3FFFF) * 0x30;
            const auto name = At<std::int32_t>(impl, 0);
            const auto ns = At<std::int32_t>(impl, 4);
            if (PoolString(pool, poolSize, name, "SceneView") && PoolString(pool, poolSize, ns, "via")) scene = At<std::uintptr_t>(record, 0x40);
            else if (PoolString(pool, poolSize, name, "View") && PoolString(pool, poolSize, ns, "via.gui")) gui = At<std::uintptr_t>(record, 0x40);
        }
        if (!scene || !gui) return false;
        sceneViewType = scene;
        guiViewType = gui;
        return true;
    }

    bool ScanImageRegion(std::uintptr_t start, size_t size)
    {
        for (size_t i = 0; i + 0x100 <= size; i += 4) {
            if (At<std::uint32_t>(start, i) == 0x00424454u && ReadTypes(start + i)) return true;
        }
        return false;
    }

    bool FindTypes()
    {
        const auto base = reinterpret_cast<std::uintptr_t>(exeModule);
        const auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
        const auto end = base + nt->OptionalHeader.SizeOfImage;
        for (int attempt = 0; attempt < 150; ++attempt) {
            MEMORY_BASIC_INFORMATION mbi{};
            for (auto addr = base; addr < end; addr = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
                if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) break;
                if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) continue;
                const auto start = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
                if (ScanImageRegion(start, std::min<size_t>(mbi.RegionSize, end - start))) return true;
            }
            Sleep(2000);
        }
        return false;
    }

    std::vector<std::uintptr_t> blockBuffer(BlockSize / sizeof(std::uintptr_t));

    void Collect(const std::uintptr_t* p, size_t count, std::uintptr_t base, std::vector<std::uintptr_t>& scenes, std::vector<std::uintptr_t>& guis)
    {
        const auto own = reinterpret_cast<std::uintptr_t>(blockBuffer.data());
        for (size_t i = 0; i < count; ++i) {
            if (p[i] != sceneViewType && p[i] != guiViewType) continue;
            const auto address = base + i * sizeof(std::uintptr_t);
            if (address - own < BlockSize) continue;
            (p[i] == sceneViewType ? scenes : guis).push_back(address);
        }
    }

    bool ReadAndCollect(std::uintptr_t start, size_t size, std::vector<std::uintptr_t>& scenes, std::vector<std::uintptr_t>& guis)
    {
        SIZE_T read = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(start), blockBuffer.data(), size, &read) || read != size) return false;
        Collect(blockBuffer.data(), size / sizeof(std::uintptr_t), start, scenes, guis);
        return true;
    }

    size_t ReadBlock(std::uintptr_t start, size_t size, std::vector<std::uintptr_t>& scenes, std::vector<std::uintptr_t>& guis)
    {
        if (ReadAndCollect(start, size, scenes, guis)) return size;
        size_t read = 0;
        for (size_t page = 0; page < size; page += 0x1000) {
            if (ReadAndCollect(start + page, 0x1000, scenes, guis)) read += 0x1000;
        }
        return read;
    }

    size_t scannedBytes = 0;

    void Scan(bool full, std::vector<std::uintptr_t>& scenes, std::vector<std::uintptr_t>& guis)
    {
        std::set<std::uintptr_t> found;
        MEMORY_BASIC_INFORMATION mbi{};
        for (std::uintptr_t addr = 0x10000; addr < 0x7FFFFFFF0000ull; addr = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
            if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) break;
            if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE || mbi.Protect != PAGE_READWRITE) continue;
            const auto allocation = reinterpret_cast<std::uintptr_t>(mbi.AllocationBase);
            if (!full && !arenas.count(allocation)) continue;
            const size_t before = scenes.size() + guis.size();
            const auto start = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
            for (size_t offset = 0; offset < mbi.RegionSize; offset += BlockSize) {
                const size_t size = std::min<size_t>(BlockSize, mbi.RegionSize - offset);
                ReadBlock(start + offset, size, scenes, guis);
                scannedBytes += size;
                if (scannedBytes % ChunkSize < BlockSize) Sleep(1);
            }
            if (scenes.size() + guis.size() != before) found.insert(allocation);
        }
        if (full) arenas = found;
        else arenas.insert(found.begin(), found.end());
    }

    void ScanBlocks(std::vector<std::uintptr_t>& scenes, std::vector<std::uintptr_t>& guis)
    {
        for (auto it = blocks.begin(); it != blocks.end();) {
            if (ReadBlock(*it, BlockSize, scenes, guis)) ++it;
            else it = blocks.erase(it);
        }
    }

    void AddBlocks(const std::vector<std::uintptr_t>& views)
    {
        for (auto view : views) blocks.insert(view & ~(BlockSize - 1));
    }

    int FixSceneView(std::uintptr_t view, float& width, float& height)
    {
        __try {
            auto& displayType = At<std::int32_t>(view, DisplayTypeOffset);
            const float* size = &At<float>(view, OutputSizeOffset);
            if (displayType < 0 || displayType > 0x20) return 0;
            if (!(size[0] > 0.0f && size[0] < 65536.0f && size[1] > 0.0f && size[1] < 65536.0f)) return 0;
            if (size[0] > width) {
                width = size[0];
                height = size[1];
            }
            if (displayType == 0) return 0;
            const int old = displayType;
            displayType = 0;
            return old;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return 0;
    }

    __forceinline bool SetAnchor(std::uintptr_t object, Anchor from, Anchor to)
    {
        auto& flags = At<std::uint64_t>(object, FlagsOffset);
        if (!(flags & AdjustBit) || ((flags & AnchorMask) >> AnchorShift) != from) return false;
        flags = (flags & ~AnchorMask) | (static_cast<std::uint64_t>(to) << AnchorShift);
        At<std::uint16_t>(object, DirtyOffset) |= 1;
        return true;
    }

    bool ViewName(std::uintptr_t view, char* out, size_t size)
    {
        __try {
            if (At<std::uintptr_t>(view, ParentOffset) != 0) return false;
            std::uintptr_t gui = 0;
            for (size_t offset = 0x10; offset <= 0x40; offset += 8) {
                const auto candidate = At<std::uintptr_t>(view, offset);
                if (Pointer(candidate) && At<std::uintptr_t>(candidate, GuiViewOffset) == view) {
                    gui = candidate;
                    break;
                }
            }
            if (!gui) return false;
            const auto gameObject = At<std::uintptr_t>(gui, GameObjectOffset);
            if (!Pointer(gameObject)) return false;
            const auto text = At<std::uintptr_t>(gameObject, GameObjectNameOffset);
            if (!Pointer(text)) return false;
            const int length = At<int>(text, 0x10);
            if (length <= 0 || static_cast<size_t>(length) >= size) return false;
            for (int i = 0; i < length; ++i) {
                const wchar_t c = At<wchar_t>(text, 0x14 + i * 2);
                out[i] = c < 128 ? static_cast<char>(c) : '?';
            }
            out[length] = 0;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    __forceinline bool CenterColumn(std::uintptr_t object)
    {
        auto& flags = At<std::uint64_t>(object, FlagsOffset);
        const auto anchor = (flags & AnchorMask) >> AnchorShift;
        if (!(flags & AdjustBit) || anchor > 8 || anchor / 3 == 1) return false;
        flags = (flags & ~AnchorMask) | ((CenterTop + anchor % 3) << AnchorShift);
        At<std::uint16_t>(object, DirtyOffset) |= 1;
        return true;
    }

    int FixGuiView(std::uintptr_t view, const char* name)
    {
        __try {
            if (!std::strcmp(name, "LoadingGui")) return 0;
            if (wideScreen) return CenterColumn(view) ? 1 : 0;
            if (!std::strncmp(name, "hud_mapwindow", 13)) return SetAnchor(view, LeftTop, LeftBottom) ? 1 : 0;
            if (!std::strcmp(name, "hud_itemactionslider")) {
                int changed = SetAnchor(view, CenterTop, CenterBottom) ? 1 : 0;
                auto child = At<std::uintptr_t>(view, ChildOffset);
                for (int n = 0; Pointer(child) && At<std::uintptr_t>(child, ParentOffset) == view && n < 64; ++n) {
                    if (SetAnchor(child, CenterTop, CenterBottom)) ++changed;
                    child = At<std::uintptr_t>(child, NextOffset);
                }
                return changed;
            }
            return SetAnchor(view, CenterTop, CenterCenter) ? 1 : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return 0;
    }

    struct NamedView
    {
        std::uintptr_t view;
        std::string name;
    };

    std::mutex knownMutex;
    std::vector<NamedView> known;

    bool IsGuiView(std::uintptr_t view)
    {
        __try {
            return At<std::uintptr_t>(view, 0) == guiViewType;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return false;
    }

    DWORD WINAPI FixerThread(void*)
    {
        std::vector<NamedView> views;
        for (;;) {
            {
                std::lock_guard lock(knownMutex);
                views = known;
            }
            for (const auto& entry : views) {
                if (IsGuiView(entry.view)) FixGuiView(entry.view, entry.name.c_str());
            }
            Sleep(8);
        }
    }

    DWORD WINAPI Thread(void*)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        if (!FindTypes()) {
            SPDLOG_ERROR("Fit Screen: scene view types not found.");
            return 1;
        }
        SPDLOG_INFO("Fit Screen: scene view types found.");
        if (bAlignHud) {
            if (HANDLE fixer = CreateThread(NULL, 0, FixerThread, 0, NULL, 0)) CloseHandle(fixer);
        }

        constexpr unsigned MinInterval = 10, MaxInterval = 160;
        unsigned interval = MinInterval, nextScan = 0, scans = 0;
        double slowest[2]{};
        std::vector<std::uintptr_t> lastGuis;
        for (unsigned tick = 0;; ++tick) {
            std::vector<std::uintptr_t> scenes, guis;
            ScanBlocks(scenes, guis);
            std::sort(guis.begin(), guis.end());
            if (!std::includes(lastGuis.begin(), lastGuis.end(), guis.begin(), guis.end()) && tick + MinInterval < nextScan) {
                interval = MinInterval;
                nextScan = tick + MinInterval;
            }
            if (tick >= nextScan) {
                const bool full = arenas.empty() || scans++ % 4 == 0;
                std::vector<std::uintptr_t> allScenes, allGuis;
                LARGE_INTEGER t0{}, t1{}, frequency{};
                QueryPerformanceCounter(&t0);
                scannedBytes = 0;
                Scan(full, allScenes, allGuis);
                QueryPerformanceCounter(&t1);
                QueryPerformanceFrequency(&frequency);
                const double ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / frequency.QuadPart;
                if (ms > slowest[full] * 1.5 + 1.0) {
                    slowest[full] = ms;
                    SPDLOG_INFO("Fit Screen: {} scan {} MB in {:.0f} ms, {} views.", full ? "full" : "arena", scannedBytes >> 20, ms, allGuis.size());
                }
                std::sort(allGuis.begin(), allGuis.end());
                std::sort(scenes.begin(), scenes.end());
                std::sort(allScenes.begin(), allScenes.end());
                const bool missed = !std::includes(guis.begin(), guis.end(), allGuis.begin(), allGuis.end())
                    || !std::includes(scenes.begin(), scenes.end(), allScenes.begin(), allScenes.end());
                AddBlocks(allScenes);
                AddBlocks(allGuis);
                scenes = std::move(allScenes);
                guis = std::move(allGuis);
                interval = missed || scenes.empty() ? MinInterval : std::min(interval * 2, MaxInterval);
                nextScan = tick + interval;
            }
            lastGuis = guis;
            float width = 0.0f, height = 0.0f;
            for (auto view : scenes) {
                if (const int old = FixSceneView(view, width, height)) {
                    LogOnce(("Fit Screen: scene view display type " + std::to_string(old) + " set to Fit.").c_str());
                }
            }
            if (height > 0.0f) {
                const bool wide = width / height > DefaultRatio + 0.01f;
                if (wide != wideScreen.exchange(wide)) SPDLOG_INFO("Fit Screen: {}x{}, HUD kept in {}.", width, height, wide ? "the center 16:9" : "the full screen");
            }
            std::vector<NamedView> named;
            char name[128];
            for (auto view : guis) {
                if (ViewName(view, name, sizeof(name))) named.push_back({ view, name });
            }
            {
                std::lock_guard lock(knownMutex);
                known = std::move(named);
            }
            Sleep(100);
        }
    }
}

DWORD __stdcall Main(void*)
{
    Logging();
    Configuration();

    if (bFitScreen) {
        if (HANDLE fitHandle = CreateThread(NULL, 0, FitScreen::Thread, 0, NULL, 0)) {
            CloseHandle(fitHandle);
        }
    }
    Window::Install();

    SPDLOG_INFO("Waiting 15 seconds for DRM initialization...");
    Sleep(15000);

    if (bFitScreen && AutomaticRatio()) SPDLOG_INFO("The camera follows the shape of the picture.");
    else ApplyMHRAspectRatioFix();
    ApplyMHRFovFix();
    return true;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        thisModule = hModule;
        if (HANDLE mainHandle = CreateThread(NULL, 0, Main, 0, NULL, 0)) {
            SetThreadPriority(mainHandle, THREAD_PRIORITY_HIGHEST);
            CloseHandle(mainHandle);
        }
        break;
    }
    return TRUE;
}
