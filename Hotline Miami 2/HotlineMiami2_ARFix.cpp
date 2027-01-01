#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <map>
#include <set>
#include <intrin.h>

#if !defined(_M_IX86)
#error Hotline Miami 2 is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    constexpr const char* FixName = "HotlineMiami2_ARFix";
    constexpr const wchar_t* GameExe = L"HotlineMiami2.exe";
    constexpr double StockAspect = 16.0 / 9.0;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;

    struct Settings
    {
        bool enabled = true;
        int width = 0;
        int height = 0;
        int hudLayout = 2;
        double fov = 1.0;
    } settings;

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        std::filesystem::path exe(path);
        FixFolder = exe.parent_path();
        return _wcsicmp(exe.filename().c_str(), GameExe) == 0;
    }

    void StartLog()
    {
        try {
            auto logger = spdlog::basic_logger_mt(FixName, (FixFolder / (std::string(FixName) + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    std::filesystem::path IniPath() { return FixFolder / (std::string(FixName) + ".ini"); }

    void ReadConfig(bool liveOnly)
    {
        std::ifstream file(IniPath());
        if (!file) { if (!liveOnly) spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        double fov = settings.fov;
        inipp::get_value(ini.sections["View"], "FOV", fov);
        fov = std::isfinite(fov) ? std::clamp(fov, 1.0, 3.0) : 1.0;
        if (fov != settings.fov) spdlog::info("FOV {}", fov);
        settings.fov = fov;
        int layout = settings.hudLayout;
        inipp::get_value(ini.sections["HUD"], "Layout", layout);
        layout = std::clamp(layout, 0, 2);
        if (layout != settings.hudLayout) spdlog::info("HUD layout {}", layout);
        settings.hudLayout = layout;
        if (liveOnly) return;
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        if (settings.width <= 0 || settings.height <= 0) settings.width = settings.height = 0;
        spdlog::info("Enabled {}, Resolution {}x{}", settings.enabled, settings.width, settings.height);
    }

    namespace LiveConfig
    {
        ULONGLONG nextCheck = 0;
        FILETIME lastWrite{};

        bool Changed()
        {
            const ULONGLONG now = GetTickCount64();
            if (now < nextCheck) return false;
            nextCheck = now + 1000;
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (!GetFileAttributesExW(IniPath().c_str(), GetFileExInfoStandard, &data)) return false;
            if (CompareFileTime(&data.ftLastWriteTime, &lastWrite) == 0) return false;
            const bool first = lastWrite.dwLowDateTime == 0 && lastWrite.dwHighDateTime == 0;
            lastWrite = data.ftLastWriteTime;
            if (first) return false;
            ReadConfig(true);
            return true;
        }
    }

    void SetDpiAware()
    {
        using SetContextFn = BOOL(WINAPI*)(HANDLE);
        auto user32 = GetModuleHandleW(L"user32.dll");
        auto setContext = user32 ? reinterpret_cast<SetContextFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (!setContext || !setContext(reinterpret_cast<HANDLE>(-4))) SetProcessDPIAware();
    }

    namespace Code
    {
        struct Range { std::uint8_t* begin = nullptr; std::uint8_t* end = nullptr; };

        Range Section(const char* name)
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (std::strncmp(reinterpret_cast<const char*>(section->Name), name, 8) == 0)
                    return { base + section->VirtualAddress, base + section->VirtualAddress + section->Misc.VirtualSize };
            return {};
        }

        Range Text() { return Section(".text"); }

        std::vector<std::uint8_t*> Scan(const Range& range, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            std::vector<std::uint8_t*> hits;
            if (!range.begin || bytes.empty()) return hits;
            for (auto at = range.begin; at + bytes.size() <= range.end; ++at) {
                size_t i = 0;
                while (i < bytes.size() && (bytes[i] < 0 || at[i] == bytes[i])) ++i;
                if (i == bytes.size()) hits.push_back(at);
            }
            return hits;
        }

        std::uint8_t* FindOnce(const char* name, const Range& range, const char* pattern)
        {
            auto hits = Scan(range, pattern);
            if (hits.size() == 1) {
                spdlog::info("{} at {:#x}", name, reinterpret_cast<std::uintptr_t>(hits[0]));
                return hits[0];
            }
            spdlog::error("{}: {} matches", name, hits.size());
            return nullptr;
        }

        std::uint8_t* FindOnce(const char* name, const char* pattern) { return FindOnce(name, Text(), pattern); }

        std::vector<std::uint8_t*> ScanBytes(const Range& range, const void* data, size_t size)
        {
            std::vector<std::uint8_t*> hits;
            for (auto at = range.begin; range.begin && at + size <= range.end; ++at)
                if (std::memcmp(at, data, size) == 0) hits.push_back(at);
            return hits;
        }

        std::uint8_t* FindNear(const char* name, std::uint8_t* from, std::ptrdiff_t before, std::ptrdiff_t after, const char* pattern)
        {
            return FindOnce(name, { from - before, from + after }, pattern);
        }

        template <typename T> T Read(const std::uint8_t* at) { T value; std::memcpy(&value, at, sizeof(T)); return value; }

        std::uint8_t* CallTarget(std::uint8_t* call) { return call + 5 + Read<std::int32_t>(call + 1); }
    }

    namespace Screen
    {
        int width = 0, height = 0;

        RECT PrimaryMonitor()
        {
            MONITORINFO info{ sizeof(info) };
            if (GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &info)) return info.rcMonitor;
            return { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        }

        void Choose()
        {
            constexpr int useGameSize = 1;
            if (settings.width == useGameSize) return;
            const RECT rc = PrimaryMonitor();
            const double mw = rc.right - rc.left, mh = rc.bottom - rc.top;
            width = settings.width ? settings.width : int(mw);
            height = settings.height ? settings.height : int(mh);
            if (width > mw || height > mh) {
                const double scale = std::min(mw / width, mh / height);
                width = std::max(1, int(width * scale));
                height = std::max(1, int(height * scale));
            }
            spdlog::info("Window {}x{} on a {}x{} monitor", width, height, int(mw), int(mh));
        }
    }

    namespace Game
    {
        std::uint8_t** manager = nullptr;
        std::uint32_t widthField = 0x20;
        std::uint32_t heightField = 0x24;

        double Aspect()
        {
            if (Screen::width) return double(Screen::width) / Screen::height;
            auto m = manager ? *manager : nullptr;
            if (m) {
                const int w = Code::Read<int>(m + widthField), h = Code::Read<int>(m + heightField);
                if (w > 0 && h > 0) return double(w) / h;
            }
            return StockAspect;
        }
    }

    namespace Config
    {
        SafetyHookMid hook;
        std::int8_t widthLocal = 0, heightLocal = 0, fullscreenLocal = 0;

        bool Install()
        {
            if (!Screen::width) return true;
            auto at = Code::FindOnce("Settings store", "8B 45 ?? A3 ?? ?? ?? ?? 8B 45 ?? A3 ?? ?? ?? ?? 8B 45 ?? A3 ?? ?? ?? ?? 8B 45 ?? A3 ?? ?? ?? ?? C6 45 FC 00");
            if (!at) return false;
            widthLocal = Code::Read<std::int8_t>(at + 2);
            heightLocal = Code::Read<std::int8_t>(at + 10);
            fullscreenLocal = Code::Read<std::int8_t>(at + 26);
            hook = safetyhook::create_mid(at, [](SafetyHookContext& ctx) {
                auto frame = reinterpret_cast<std::uint8_t*>(ctx.ebp);
                *reinterpret_cast<int*>(frame + widthLocal) = Screen::width;
                *reinterpret_cast<int*>(frame + heightLocal) = Screen::height;
                *reinterpret_cast<int*>(frame + fullscreenLocal) = 0;
                spdlog::info("Game resolution set to {}x{} windowed", Screen::width, Screen::height);
            });
            return bool(hook);
        }
    }

    namespace Window
    {
        using CreateWindowExWFn = HWND(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
        using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
        CreateWindowExWFn originalCreateWindowExW = nullptr;
        SetWindowPosFn originalSetWindowPos = nullptr;
        HWND window = nullptr;

        POINT Centered()
        {
            const RECT rc = Screen::PrimaryMonitor();
            return { rc.left + (rc.right - rc.left - Screen::width) / 2, rc.top + (rc.bottom - rc.top - Screen::height) / 2 };
        }

        HWND WINAPI HookCreateWindowExW(DWORD exStyle, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
        {
            const bool main = !parent && (style & WS_CAPTION) == WS_CAPTION;
            if (main) {
                const POINT at = Centered();
                style = (style & WS_VISIBLE) | WS_POPUP;
                exStyle &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
                x = at.x; y = at.y; w = Screen::width; h = Screen::height;
            }
            HWND hwnd = originalCreateWindowExW(exStyle, cls, name, style, x, y, w, h, parent, menu, inst, param);
            if (main) {
                window = hwnd;
                spdlog::info("Window borderless {}x{} at {},{}", w, h, x, y);
            }
            return hwnd;
        }

        BOOL WINAPI HookSetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags)
        {
            if (hwnd == window && !(flags & SWP_NOSIZE)) {
                const POINT at = Centered();
                x = at.x; y = at.y; cx = Screen::width; cy = Screen::height;
                flags &= ~SWP_NOMOVE;
            }
            return originalSetWindowPos(hwnd, after, x, y, cx, cy, flags);
        }

        void** ImportSlot(const char* dll, const char* function)
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            for (auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name; ++desc) {
                if (_stricmp(reinterpret_cast<char*>(base + desc->Name), dll) != 0) continue;
                auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->OriginalFirstThunk);
                auto slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk);
                for (; names->u1.AddressOfData; ++names, ++slots) {
                    if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                    auto entry = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                    if (std::strcmp(entry->Name, function) == 0) return reinterpret_cast<void**>(&slots->u1.Function);
                }
            }
            return nullptr;
        }

        template <typename Fn> bool PatchImport(const char* function, Fn detour, Fn& original)
        {
            void** slot = ImportSlot("USER32.dll", function);
            if (!slot) { spdlog::error("Import {} not found", function); return false; }
            DWORD old;
            VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
            original = reinterpret_cast<Fn>(*slot);
            *slot = reinterpret_cast<void*>(detour);
            VirtualProtect(slot, sizeof(void*), old, &old);
            return true;
        }

        bool Install()
        {
            if (!Screen::width) return true;
            return PatchImport("CreateWindowExW", HookCreateWindowExW, originalCreateWindowExW)
                && PatchImport("SetWindowPos", HookSetWindowPos, originalSetWindowPos);
        }
    }

    namespace Surfaces
    {
        SafetyHookMid reserveHook;
        SafetyHookMid createHook;
        constexpr int MaxSize = 8192;
        constexpr int BackdropWidth = 192;
        constexpr int BackdropHeight = 128;
        double backdropFill = BackdropWidth;
        constexpr double LiveFov = 2.0;
        double fovLimit = 1.0;

        double Wide() { return std::max(1.0, Game::Aspect() / StockAspect) * fovLimit; }
        double Tall() { return std::max(1.0, StockAspect / Game::Aspect()) * fovLimit; }

        void Grow(int& w, int& h)
        {
            w = std::min(MaxSize, int(std::ceil(w * Wide())));
            h = std::min(MaxSize, int(std::ceil(h * Tall())));
        }

        std::uint8_t* FunctionStart(std::uint8_t* inside)
        {
            for (auto at = inside; at > inside - 0x400; --at)
                if (at[-1] == 0xCC && at[0] == 0x55 && at[1] == 0x8B && at[2] == 0xEC) return at;
            return nullptr;
        }

        std::uint8_t* CreateFunction()
        {
            constexpr char message[] = "[GB][Notify] Reusing surface";
            auto strings = Code::ScanBytes(Code::Section(".rdata"), message, sizeof(message) - 1);

            if (strings.size() != 1) { spdlog::error("Surface message: {} matches", strings.size()); return nullptr; }
            std::uint8_t push[5] = { 0x68 };
            const auto address = reinterpret_cast<std::uintptr_t>(strings[0]);
            std::memcpy(push + 1, &address, 4);
            auto refs = Code::ScanBytes(Code::Text(), push, sizeof(push));
            if (refs.size() != 1) { spdlog::error("Surface message push: {} matches", refs.size()); return nullptr; }
            return FunctionStart(refs[0]);
        }

        bool LoadsDouble(const std::uint8_t* at, double value)
        {
            if (at[0] != 0xF2 || at[1] != 0x0F || at[2] != 0x10 || at[3] != 0x05) return false;
            static const Code::Range rdata = Code::Section(".rdata");
            auto constant = Code::Read<const std::uint8_t*>(at + 4);
            return constant >= rdata.begin && constant + sizeof(double) <= rdata.end && Code::Read<double>(constant) == value;
        }

        bool InstallBackdropFill()
        {
            constexpr std::ptrdiff_t CreateWindow = 0x2000;
            constexpr std::ptrdiff_t PairSpan = 0x30;
            const Code::Range text = Code::Text();
            std::vector<std::uint8_t*> creates;
            for (auto at : Code::Scan(text, "F2 0F 10 05"))
                if (LoadsDouble(at, BackdropHeight))
                    for (auto next = at + 8; next < at + PairSpan; ++next)
                        if (LoadsDouble(next, BackdropWidth)) { creates.push_back(at); break; }
            int patched = 0;
            for (auto at : Code::Scan(text, "F2 0F 10 05 ?? ?? ?? ?? F2 0F 11 85 ?? ?? ?? ?? C7 85 ?? ?? ?? ?? 01 00 00 00 C7 45 FC")) {
                if (!LoadsDouble(at, BackdropWidth)) continue;
                if (std::none_of(creates.begin(), creates.end(), [at](std::uint8_t* c) { return c < at && at - c < CreateWindow; })) continue;
                Memory::Write(at + 4, &backdropFill);
                ++patched;
            }
            spdlog::info("Backdrop fill: {} surface creates, {} fill widths", creates.size(), patched);
            return patched > 0;
        }

        bool Install()
        {
            auto block = Code::FindOnce("Surface reservation", "68 ?? ?? ?? ?? 68 ?? ?? ?? ?? 6A 01 8B CE E8");
            auto create = CreateFunction();
            if (!block || !create) return false;
            auto reserve = Code::CallTarget(block + 14);
            spdlog::info("Surface reserve at {:#x}, create at {:#x}", reinterpret_cast<std::uintptr_t>(reserve), reinterpret_cast<std::uintptr_t>(create));
            reserveHook = safetyhook::create_mid(reserve, [](SafetyHookContext& ctx) {
                auto args = reinterpret_cast<int*>(ctx.esp + 4);
                int& w = args[1];
                int& h = args[2];
                if (w == h || w >= 2048) return;
                const int oldW = w, oldH = h;
                Grow(w, h);
                spdlog::info("Surface type {} {}x{} -> {}x{}", args[0], oldW, oldH, w, h);
            });
            createHook = safetyhook::create_mid(create, [](SafetyHookContext& ctx) {
                auto args = reinterpret_cast<int*>(ctx.esp + 4);
                int& w = args[1];
                int& h = args[2];
                if (w != BackdropWidth || h != BackdropHeight) return;
                Grow(w, h);
                backdropFill = w;
                spdlog::info("Backdrop surface {}x{}", w, h);
            });
            return reserveHook && createHook && InstallBackdropFill();
        }
    }
    namespace Rooms
    {
        SafetyHookMid hook;
        const float* stockFactor = nullptr;
        std::int32_t skipListOffset = 0;
        std::uint32_t roomStride = 0;
        std::uint8_t viewOffset = 0;
        std::uint8_t viewStride = 0;
        std::uint32_t viewCount = 0;
        constexpr int SkipListLength = 42;

        enum ViewField { X = -3, Y = -2, Width = -1, Height = 0, PortWidth = 3, PortHeight = 4 };
        struct View { short* fields; short x, y, w, h; };
        std::vector<View> views;
        std::set<std::pair<int, int>> sizes;
        double fov = 1.0;

        double Allowed(double wanted) { return std::min(wanted, Surfaces::fovLimit); }

        bool Gameplay(double w, double h) { return sizes.count({ int(std::lround(w)), int(std::lround(h)) }) > 0; }

        bool Nearest(double& w, double& h)
        {
            for (auto [sw, sh] : sizes)
                if (std::abs(sw - w) <= 1.5 && std::abs(sh - h) <= 1.5) { w = sw; h = sh; return true; }
            return false;
        }

        void ApplyFov(double wanted)
        {
            fov = Allowed(wanted);
            sizes.clear();
            for (auto& v : views) {
                const short w = short(std::lround(v.w * fov)), h = short(std::lround(v.h * fov));
                v.fields[X] = short(v.x - (w - v.w) / 2);
                v.fields[Y] = short(v.y - (h - v.h) / 2);
                v.fields[Width] = w;
                v.fields[Height] = h;
                sizes.insert({ w, h });
            }
            spdlog::info("FOV {:.2f} on {} room views", fov, views.size());
        }

        void Widen(const int* skipList, std::uint8_t* rooms, int count)
        {
            static std::uint8_t* loaded = nullptr;
            if (rooms != loaded) views.clear();
            loaded = rooms;
            const double aspect = Game::Aspect();
            const float factor = *stockFactor;
            int changed = 0;
            for (int r = 0; r < count; ++r) {
                auto room = rooms + r * roomStride;
                const short id = Code::Read<short>(room);
                if (std::find(skipList, skipList + SkipListLength, int(id)) != skipList + SkipListLength) continue;
                for (std::uint32_t v = 0; v < viewCount; ++v) {
                    auto view = reinterpret_cast<short*>(room + viewOffset + v * viewStride);
                    if (view[Width] <= 0 || view[Height] <= 0) continue;
                    if (view[Height] != short(int(view[Width] * factor))) continue;
                    if (aspect == StockAspect) {
                    } else if (aspect < StockAspect) {
                        view[Height] = short(std::lround(view[Width] / aspect));
                        view[PortHeight] = short(std::lround(view[PortWidth] / aspect));
                    } else {
                        const short width = short(std::lround(view[Height] * aspect));
                        view[X] = short(view[X] - (width - view[Width]) / 2);
                        view[Width] = width;
                        view[PortWidth] = short(std::lround(view[PortHeight] * aspect));
                    }
                    views.push_back({ view, view[X], view[Y], view[Width], view[Height] });
                    ++changed;
                }
            }
            spdlog::info("Room views: {} rooms, {} views set to aspect {:.4f}", count, changed, aspect);
            ApplyFov(settings.fov);
        }

        bool Install()
        {
            auto loop = Code::FindOnce("Room view loop", "0F B7 41 FE 66 85 C0 7E ?? 66 83 39 00 7E ?? 98 66 0F 6E C0 0F 5B C0 F3 0F 59 C1 F3 0F 2C C0 66 89 01");
            if (!loop) return false;
            auto factor = Code::FindNear("Room view factor", loop, 0x60, 0, "F3 0F 10 0D ?? ?? ?? ?? 56 57 8B 7D 08");
            auto skip = Code::FindNear("Room skip list", loop, 0x30, 0, "39 8C 85 ?? ?? ?? ?? 74 ?? 40 83 F8 2A");
            auto views = Code::FindNear("Room views", loop, 0x10, 0, "8D 4F ?? BA ?? ?? ?? ??");
            auto next = Code::FindNear("Room stride", loop, 0, 0x100, "81 C7 ?? ?? ?? ?? BA");
            auto viewNext = Code::FindNear("View stride", loop, 0, 0x40, "83 C1 ?? 4A 75");
            auto exit = Code::FindNear("Room loader exit", loop, 0, 0x100, "5F 5E 5B 8B E5 5D C3");
            auto managerCall = Code::FindNear("Game manager", loop, 0, 0x100, "E8 ?? ?? ?? ?? 8B 70 ?? E8 ?? ?? ?? ?? 8B 40 ??");
            if (!factor || !skip || !views || !next || !viewNext || !exit || !managerCall) return false;
            auto getter = Code::CallTarget(managerCall);
            if (getter[0] != 0xA1 || getter[5] != 0xC3) { spdlog::error("Game manager getter has an unknown shape"); return false; }
            Game::manager = Code::Read<std::uint8_t**>(getter + 1);
            Game::widthField = managerCall[7];
            Game::heightField = managerCall[15];
            stockFactor = Code::Read<const float*>(factor + 4);
            skipListOffset = Code::Read<std::int32_t>(skip + 3);
            viewOffset = views[2];
            viewCount = Code::Read<std::uint32_t>(views + 4);
            roomStride = Code::Read<std::uint32_t>(next + 2);
            viewStride = viewNext[2];
            spdlog::info("Rooms: stride {:#x}, views {} x {:#x} at +{:#x}, skip list ebp{:+#x}, factor {}, size fields +{:#x}/+{:#x}",
                roomStride, viewCount, viewStride, viewOffset, skipListOffset, *stockFactor, Game::widthField, Game::heightField);
            if (*stockFactor < 0.5f || *stockFactor > 0.6f || viewCount == 0 || viewCount > 16) { spdlog::error("Room view layout not recognised"); return false; }
            hook = safetyhook::create_mid(exit + 2, [](SafetyHookContext& ctx) {
                auto frame = reinterpret_cast<std::uint8_t*>(ctx.ebp);
                Widen(reinterpret_cast<const int*>(frame + skipListOffset), *reinterpret_cast<std::uint8_t**>(frame + 8), *reinterpret_cast<int*>(frame + 12));
            });
            return bool(hook);
        }
    }

    namespace Hud
    {
        struct Value { double number; std::int32_t type; std::int32_t extra; };
        struct Canvas { double realWidth, realHeight, scale, width, height, shownWidth, shownHeight; };
        constexpr std::int32_t ReferenceType = 3;

        struct Rect { float x, y, w, h; };
        struct Clip { Rect stock, band; float left, top, width, height, shownWidth, shownHeight; };
        using OrthoFn = void(__cdecl*)(Value*, Value*, Value*, Value*, Value*);
        using ProjectionFn = void(__cdecl*)(float, float, float, float, float);
        using ViewportFn = void(__thiscall*)(void*, float, float, float, float);

        SafetyHookInline elementHook;
        SafetyHookMid orthoHook;
        SafetyHookInline projectionHook;
        SafetyHookMid viewportHook;
        SafetyHookInline rectangleHook;
        SafetyHookInline colourRectangleHook;
        SafetyHookInline circleHook;
        SafetyHookInline triangleHook;
        SafetyHookInline lineHook;
        SafetyHookInline surfaceHook;
        OrthoFn ortho = nullptr;
        ProjectionFn projection = nullptr;
        ViewportFn setViewport = nullptr;
        void* renderer = nullptr;
        Rect viewport{};
        Clip clip{};
        bool clipped = false;
        bool own = false;
        bool ending = false;
        std::deque<Rect> queued;
        void* xArray = nullptr;
        void* yArray = nullptr;
        void* widthArray = nullptr;
        void* heightArray = nullptr;
        bool active = false;
        std::uintptr_t originalReturn = 0;
        std::unordered_set<std::uintptr_t> callers;
        Value shownX{}, shownY{}, shownWidth{}, shownHeight{};
        Value orthoArgs[4]{};
        Value restoreArgs[5]{};

        void EndScript();

        __declspec(naked) void ScriptReturn()
        {
            __asm {
                push eax
                push ecx
                push edx
                call EndScript
                pop edx
                pop ecx
                pop eax
                push originalReturn
                ret
            }
        }

        const Value* Resolve(const Value* value)
        {
            if (value->type != ReferenceType) return value;
            auto at = reinterpret_cast<std::uintptr_t>(value);
            for (int i = 0; i < 4; ++i) at = *reinterpret_cast<std::uintptr_t*>(at);
            return reinterpret_cast<const Value*>(at);
        }

        double Number(const Value* value) { return Resolve(value)->number; }

        Value* Replace(Value& replacement, const Value* original, double number)
        {
            replacement = *Resolve(original);
            replacement.number = number;
            return &replacement;
        }

        enum Axis { AxisX, AxisY, AxisWidth, AxisHeight };
        constexpr int CachedViews = 8;
        Value* seen[4][CachedViews]{};

        int AxisOf(void* array)
        {
            if (array == xArray) return AxisX;
            if (array == yArray) return AxisY;
            if (array == widthArray) return AxisWidth;
            if (array == heightArray) return AxisHeight;
            return -1;
        }

        Value* Seen(int axis, int index) { return const_cast<Value*>(seen[axis][index] ? Resolve(seen[axis][index]) : nullptr); }

        bool Current(Canvas& canvas)
        {
            auto width = Seen(AxisWidth, 0), height = Seen(AxisHeight, 0);
            if (!width || !height) return false;
            canvas.realWidth = width->number;
            canvas.realHeight = height->number;
            if (canvas.realWidth <= 0 || canvas.realHeight <= 0) return false;
            canvas.scale = Rooms::Gameplay(canvas.realWidth, canvas.realHeight) ? Rooms::fov : 1.0;
            canvas.width = canvas.realWidth / canvas.scale;
            canvas.height = canvas.realHeight / canvas.scale;
            canvas.shownWidth = canvas.width;
            canvas.shownHeight = canvas.height;
            const double aspect = canvas.width / canvas.height, screen = Game::Aspect();
            if (std::abs(aspect - screen) > screen * 0.02) return canvas.scale != 1;
            if (aspect > StockAspect * 1.01 && settings.hudLayout >= 1) canvas.shownWidth = canvas.height * StockAspect;
            else if (aspect < StockAspect / 1.01 && settings.hudLayout == 1) canvas.shownHeight = canvas.width / StockAspect;
            return canvas.scale != 1 || canvas.shownWidth != canvas.width || canvas.shownHeight != canvas.height;
        }

        bool Near(double a, double b) { return std::abs(a - b) < 0.5; }

        bool InText(std::uintptr_t address)
        {
            static const Code::Range text = Code::Text();
            return address >= reinterpret_cast<std::uintptr_t>(text.begin) && address < reinterpret_cast<std::uintptr_t>(text.end);
        }

        Value* __fastcall ElementDetour(void* array, void*, int index)
        {
            Value* value = elementHook.thiscall<Value*>(array, index);
            const int axis = AxisOf(array);
            if (axis < 0) return value;
            const int slot = std::max(index, 0);
            if (slot < CachedViews) seen[axis][slot] = value;
            if (!active || slot > 0) return value;
            const bool x = axis == AxisX, y = axis == AxisY, w = axis == AxisWidth;
            Canvas canvas;
            if (!Current(canvas)) return value;
            if (x) return Replace(shownX, value, Number(value) + (canvas.realWidth - canvas.shownWidth * canvas.scale) / 2);
            if (y) return Replace(shownY, value, Number(value) + (canvas.realHeight - canvas.shownHeight * canvas.scale) / 2);
            if (w) return Replace(shownWidth, value, canvas.shownWidth);
            return Replace(shownHeight, value, canvas.shownHeight);
        }

        void EndScript()
        {
            active = false;
            Canvas canvas;
            if (!Current(canvas)) return;
            const double values[5] = { 0, 0, canvas.realWidth, canvas.realHeight, 0 };
            for (int i = 0; i < 5; ++i) Replace(restoreArgs[i], &orthoArgs[0], values[i]);
            ending = true;
            ortho(&restoreArgs[0], &restoreArgs[1], &restoreArgs[2], &restoreArgs[3], &restoreArgs[4]);
            ending = false;
        }

        void Switch(const Rect& rect, float x, float y, float w, float h)
        {
            own = true;
            if (w > 0) projection(x, y, w, h, 0);
            setViewport(renderer, rect.x, rect.y, rect.w, rect.h);
            own = false;
        }

        bool OnScreen()
        {
            auto m = Game::manager ? *Game::manager : nullptr;
            if (!m) return true;
            const int w = Code::Read<int>(m + Game::widthField), h = Code::Read<int>(m + Game::heightField);
            return viewport.x == 0 && viewport.y == 0 && int(viewport.w) == w && int(viewport.h) == h;
        }

        void Reload()
        {
            const double old = Rooms::fov;
            Rooms::ApplyFov(settings.fov);
            if (settings.fov > Surfaces::fovLimit) spdlog::warn("FOV above {:.2f} applies after a game restart", Surfaces::fovLimit);
            const double ratio = Rooms::fov / old;
            if (ratio == 1 || !widthArray) return;
            for (int i = 0; i < std::min(int(Rooms::viewCount), CachedViews); ++i) {
                auto w = Seen(AxisWidth, i), h = Seen(AxisHeight, i), x = Seen(AxisX, i), y = Seen(AxisY, i);
                if (!w || !h || !x || !y || w->number <= 0 || h->number <= 0) continue;
                double nw = w->number * ratio, nh = h->number * ratio;
                if (!Rooms::Nearest(nw, nh)) continue;
                x->number -= (nw - w->number) / 2;
                y->number -= (nh - h->number) / 2;
                w->number = nw;
                h->number = nh;
            }
        }

        void __cdecl ProjectionDetour(float x, float y, float w, float h, float angle)
        {
            if (!own && LiveConfig::Changed()) Reload();
            const bool hud = !own && !queued.empty() && queued.front().x == x && queued.front().y == y && queued.front().w == w && queued.front().h == h;
            if (hud) queued.pop_front();
            if (!hud || !renderer || !OnScreen()) {
                projectionHook.ccall<void>(x, y, w, h, angle);
                if (!own && !hud && clipped) {
                    clipped = false;
                    Switch(clip.stock, 0, 0, 0, 0);
                }
                return;
            }
            if (!clipped) {
                const Rect stock = viewport;
                clip = { stock, { stock.x + stock.w * -x / w, stock.y + stock.h * -y / h, stock.w * (w + 2 * x) / w, stock.h * (h + 2 * y) / h }, -x, -y, w, h, w + 2 * x, h + 2 * y };
            }
            projectionHook.ccall<void>(0.0f, 0.0f, clip.shownWidth, clip.shownHeight, angle);
            if (!clipped) {
                Switch(clip.band, 0, 0, 0, 0);
                clipped = true;
            }
        }

        void ViewportHook(SafetyHookContext& ctx)
        {
            if (own) return;
            renderer = reinterpret_cast<void*>(ctx.ecx);
            auto args = reinterpret_cast<const float*>(ctx.esp + 4);
            viewport = { args[0], args[1], args[2], args[3] };
            clipped = false;
        }

        template <typename Draw> void Unclipped(Draw draw)
        {
            Switch(clip.stock, -clip.left, -clip.top, clip.width, clip.height);
            draw();
            Switch(clip.band, 0, 0, clip.shownWidth, clip.shownHeight);
        }

        bool Stretch(float* x, float* y, int count)
        {
            const auto [minX, maxX] = std::minmax_element(x, x + count);
            const auto [minY, maxY] = std::minmax_element(y, y + count);
            if (*maxX <= 0 || *minX >= clip.shownWidth || *maxY <= 0 || *minY >= clip.shownHeight) return false;
            if (*maxX - *minX < clip.shownWidth / 2 && *maxY - *minY < clip.shownHeight / 2) return false;
            bool stretched = false;
            for (int i = 0; i < count; ++i) {
                if (x[i] <= 0) { x[i] = -clip.left; stretched = true; }
                else if (x[i] >= clip.shownWidth) { x[i] = clip.shownWidth + clip.left; stretched = true; }
                if (y[i] <= 0) { y[i] = -clip.top; stretched = true; }
                else if (y[i] >= clip.shownHeight) { y[i] = clip.shownHeight + clip.top; stretched = true; }
            }
            return stretched;
        }

        void __cdecl TriangleDetour(float x1, float y1, float x2, float y2, float x3, float y3, std::uint32_t c1, std::uint32_t c2, std::uint32_t c3, std::uint32_t outline)
        {
            float x[3] = { x1, x2, x3 }, y[3] = { y1, y2, y3 };
            if (clipped && Stretch(x, y, 3)) Unclipped([&] { triangleHook.ccall<void>(x[0], y[0], x[1], y[1], x[2], y[2], c1, c2, c3, outline); });
            else triangleHook.ccall<void>(x1, y1, x2, y2, x3, y3, c1, c2, c3, outline);
        }

        void __cdecl RectangleDetour(float x1, float y1, float x2, float y2, std::uint32_t outline)
        {
            float x[2] = { x1, x2 }, y[2] = { y1, y2 };
            if (clipped && Stretch(x, y, 2)) Unclipped([&] { rectangleHook.ccall<void>(x[0], y[0], x[1], y[1], outline); });
            else rectangleHook.ccall<void>(x1, y1, x2, y2, outline);
        }

        void __cdecl ColourRectangleDetour(float x1, float y1, float x2, float y2, std::uint32_t c1, std::uint32_t c2, std::uint32_t c3, std::uint32_t c4, std::uint32_t outline)
        {
            float x[2] = { x1, x2 }, y[2] = { y1, y2 };
            if (clipped && Stretch(x, y, 2)) Unclipped([&] { colourRectangleHook.ccall<void>(x[0], y[0], x[1], y[1], c1, c2, c3, c4, outline); });
            else colourRectangleHook.ccall<void>(x1, y1, x2, y2, c1, c2, c3, c4, outline);
        }

        void __cdecl LineDetour(float x1, float y1, float x2, float y2, float width, std::uint32_t c1, std::uint32_t c2)
        {
            float x[2] = { x1, x2 }, y[2] = { y1, y2 };
            if (clipped && Stretch(x, y, 2)) Unclipped([&] { lineHook.ccall<void>(x[0], y[0], x[1], y[1], width, c1, c2); });
            else lineHook.ccall<void>(x1, y1, x2, y2, width, c1, c2);
        }

        void __cdecl SurfaceDetour(std::int32_t surface, float x, float y, float xScale, float yScale, float angle, std::uint32_t colour, float alpha)
        {
            const bool fullView = clipped && std::abs(x) <= 2 && std::abs(y) <= 2 && xScale == 1 && yScale == 1 && angle == 0;
            if (fullView) Unclipped([&] { surfaceHook.ccall<void>(surface, x - clip.left, y - clip.top, xScale, yScale, angle, colour, alpha); });
            else surfaceHook.ccall<void>(surface, x, y, xScale, yScale, angle, colour, alpha);
        }

        void __cdecl CircleDetour(float x, float y, float r, std::uint32_t c1, std::uint32_t c2, std::uint32_t outline)
        {
            if (clipped) Unclipped([&] { circleHook.ccall<void>(x, y, r, c1, c2, outline); });
            else circleHook.ccall<void>(x, y, r, c1, c2, outline);
        }

        std::uint8_t* Pushed(const char* name, const char* pattern)
        {
            auto at = Code::FindOnce(name, pattern);
            if (!at) return nullptr;
            auto target = Code::Read<std::uint8_t*>(at + std::strlen(pattern) / 3 + 1);
            return InText(reinterpret_cast<std::uintptr_t>(target)) ? target : nullptr;
        }

        void OrthoHook(SafetyHookContext& ctx)
        {
            if (ending) return;
            auto stack = reinterpret_cast<std::uintptr_t*>(ctx.esp);
            auto args = reinterpret_cast<Value**>(stack + 1);
            Canvas canvas;
            const bool fullView = Number(args[0]) == 0 && Number(args[1]) == 0 && Number(args[4]) == 0 && Current(canvas)
                && (Near(Number(args[2]), canvas.realWidth) || Near(Number(args[2]), canvas.shownWidth))
                && (Near(Number(args[3]), canvas.realHeight) || Near(Number(args[3]), canvas.shownHeight));
            if (!fullView) return;
            if (!active) {
                auto returnSlot = reinterpret_cast<std::uintptr_t*>(ctx.ebp + 4);
                if (!InText(*returnSlot)) return;
                originalReturn = *returnSlot;
                *returnSlot = reinterpret_cast<std::uintptr_t>(&ScriptReturn);
                active = true;
            }
            if (callers.insert(stack[0]).second) spdlog::info("HUD projection set at {:#x}", stack[0]);
            const double values[4] = { -(canvas.width - canvas.shownWidth) / 2, -(canvas.height - canvas.shownHeight) / 2, canvas.width, canvas.height };
            for (int i = 0; i < 4; ++i) args[i] = Replace(orthoArgs[i], args[i], values[i]);
            if (queued.size() > 16) queued.clear();
            queued.push_back({ float(orthoArgs[0].number), float(orthoArgs[1].number), float(orthoArgs[2].number), float(orthoArgs[3].number) });
        }


        bool Install()
        {
            std::map<std::tuple<void*, void*, std::uint8_t*, std::uint8_t*>, int> votes;
            int sites = 0;
            for (auto at : Code::Scan(Code::Text(), "6A 00 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 50 6A 00 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 50 8D 45 ?? 50 8D 45 ?? 50 E8")) {
                auto element = Code::CallTarget(at + 7);
                if (element != Code::CallTarget(at + 20)) continue;
                ++votes[{ Code::Read<void*>(at + 16), Code::Read<void*>(at + 3), element, Code::CallTarget(at + 34) }];
                ++sites;
            }
            auto best = std::max_element(votes.begin(), votes.end(), [](auto& a, auto& b) { return a.second < b.second; });
            if (best == votes.end() || best->second < 3 || best->second * 2 < sites) { spdlog::error("HUD projection calls: {} sites, no clear match", sites); return false; }
            auto [width, height, element, script] = best->first;
            widthArray = width;
            heightArray = height;
            std::map<std::pair<void*, void*>, int> pairs;
            for (auto at : Code::Scan(Code::Text(), "6A 00 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 50 8D 45 ?? 50 6A 00 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B C8 E8"))
                ++pairs[{ Code::Read<void*>(at + 3), Code::Read<void*>(at + 20) }];
            int xVotes = 0, yVotes = 0;
            for (auto& [pair, count] : pairs) {
                if (pair.first == width && count > xVotes) { xArray = pair.second; xVotes = count; }
                if (pair.first == height && count > yVotes) { yArray = pair.second; yVotes = count; }
            }
            if (xVotes < 3 || yVotes < 3) { spdlog::error("HUD view position arrays not found ({} / {} sites)", xVotes, yVotes); return false; }
            spdlog::info("HUD: {} of {} projection calls, view arrays {:#x} {:#x} {:#x} {:#x}, element {:#x}, projection {:#x}", best->second, sites,
                reinterpret_cast<std::uintptr_t>(xArray), reinterpret_cast<std::uintptr_t>(yArray), reinterpret_cast<std::uintptr_t>(width), reinterpret_cast<std::uintptr_t>(height),
                reinterpret_cast<std::uintptr_t>(element), reinterpret_cast<std::uintptr_t>(script));
            auto push = Code::FindNear("HUD projection command", script, 0, 0x100, "F3 0F 11 04 24 68 ?? ?? ?? ?? 51");
            auto viewportCommand = Code::FindOnce("Viewport command", "F3 0F 10 45 14 8B 4E 4C 8D 45 E8 50 C7 45 E8 1F 00 00 00");
            if (!push || !viewportCommand) return false;
            auto projectionStart = Code::Read<std::uint8_t*>(push + 6);
            auto viewportStart = Surfaces::FunctionStart(viewportCommand);
            auto rectangle = Pushed("Rectangle command", "FF 75 18 66 0F 5A C0 83 EC 10 F3 0F 11 5C 24 0C F3 0F 11 54 24 08 F3 0F 11 4C 24 04 F3 0F 11 04 24 68");
            auto colourRectangle = Pushed("Colour rectangle command", "FF 75 28 F2 0F 10 00 57 56 52 51 83 EC 10 66 0F 5A C0 F3 0F 11 5C 24 0C F3 0F 11 54 24 08 F3 0F 11 4C 24 04 F3 0F 11 04 24 68");
            auto surface = Pushed("Surface command", "51 F3 0F 11 2C 24 52 83 EC 14 F3 0F 11 64 24 10 F3 0F 11 5C 24 0C F3 0F 11 54 24 08 F3 0F 11 4C 24 04 F3 0F 11 04 24 50 68");
            auto line = Pushed("Line command", "F2 0F 10 00 52 51 83 EC 14 66 0F 5A C0 F3 0F 11 64 24 10 F3 0F 11 5C 24 0C F3 0F 11 54 24 08 F3 0F 11 4C 24 04 F3 0F 11 04 24 68");
            auto triangle = Pushed("Triangle command", "FF 75 2C F2 0F 10 00 56 52 51 83 EC 18 66 0F 5A C0 F3 0F 11 6C 24 14 F3 0F 11 64 24 10 F3 0F 11 5C 24 0C F3 0F 11 54 24 08 F3 0F 11 4C 24 04 F3 0F 11 04 24 68");
            auto circle = Pushed("Circle command", "FF 75 1C F2 0F 10 00 52 51 66 0F 5A C0 83 EC 0C F3 0F 11 54 24 08 F3 0F 11 4C 24 04 F3 0F 11 04 24 68");
            if (!InText(reinterpret_cast<std::uintptr_t>(projectionStart)) || !viewportStart || !rectangle || !colourRectangle || !line || !triangle || !circle || !surface) {
                spdlog::error("HUD projection, viewport or shape functions not found");
                return false;
            }
            ortho = reinterpret_cast<OrthoFn>(script);
            projection = reinterpret_cast<ProjectionFn>(projectionStart);
            setViewport = reinterpret_cast<ViewportFn>(viewportStart);
            spdlog::info("HUD projection {:#x}, viewport {:#x}, rectangles {:#x} {:#x}, line {:#x}, triangle {:#x}, circle {:#x}", reinterpret_cast<std::uintptr_t>(projectionStart), reinterpret_cast<std::uintptr_t>(viewportStart),
                reinterpret_cast<std::uintptr_t>(rectangle), reinterpret_cast<std::uintptr_t>(colourRectangle), reinterpret_cast<std::uintptr_t>(line), reinterpret_cast<std::uintptr_t>(triangle), reinterpret_cast<std::uintptr_t>(circle));
            elementHook = safetyhook::create_inline(element, ElementDetour);
            orthoHook = safetyhook::create_mid(script, OrthoHook);
            projectionHook = safetyhook::create_inline(projectionStart, ProjectionDetour);
            rectangleHook = safetyhook::create_inline(rectangle, RectangleDetour);
            colourRectangleHook = safetyhook::create_inline(colourRectangle, ColourRectangleDetour);
            circleHook = safetyhook::create_inline(circle, CircleDetour);
            triangleHook = safetyhook::create_inline(triangle, TriangleDetour);
            lineHook = safetyhook::create_inline(line, LineDetour);
            surfaceHook = safetyhook::create_inline(surface, SurfaceDetour);
            viewportHook = safetyhook::create_mid(viewportStart, ViewportHook);
            return elementHook && orthoHook && projectionHook && viewportHook && rectangleHook && colourRectangleHook && triangleHook && lineHook && circleHook && surfaceHook;
        }
    }

    void Init()
    {
        StartLog();
        spdlog::info("{} {}", FixName, VERSION_STRING);
        ReadConfig(false);
        if (!settings.enabled) return;
        Surfaces::fovLimit = std::max(settings.fov, Surfaces::LiveFov);
        SetDpiAware();
        Screen::Choose();
        if (!Rooms::Install()) {
            Rooms::hook = {};
            spdlog::error("Aspect ratio fix disabled");
            MessageBoxA(nullptr, "Hotline Miami 2 AR Fix could not find the game code it needs. The game runs without the fix.", FixName, MB_ICONWARNING);
            return;
        }
        const bool surfaces = Surfaces::Install();
        const bool config = Config::Install();
        const bool window = Window::Install();
        const bool hud = Hud::Install();
        spdlog::info("Aspect ratio on, Surfaces {}, Resolution {}, Window {}, HUD {}", surfaces, config, window, hud);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess()) return TRUE;
        Init();
    }
    return TRUE;
}
