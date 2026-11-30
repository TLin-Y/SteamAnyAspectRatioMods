#include "stdafx.h"
#include <windows.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d9.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <algorithm>

#if !defined(_M_IX86)
#error Metal Gear Rising: Revengeance is a 32-bit game. Compile this project as x86.
#endif

namespace fs = std::filesystem;

namespace
{
    constexpr char kFixName[] = "MetalGearRisingRevengeance_ARFix";
    constexpr float kNativeAspect = 16.0f / 9.0f;
    constexpr float kCanvasWidth = 1280.0f;
    constexpr float kCanvasHeight = 720.0f;
    constexpr float kUiCameraDistancePerPixel = 7.0f / 720.0f;
    constexpr float kMaxFov = 170.0f * 0.0174532925f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    HMODULE thisModule = nullptr;
    fs::path fixPath;

    struct Config
    {
        int width = 1280;
        int height = 800;
        float fovMultiplier = 1.0f;
        bool hudFix = true;
        bool edgeHud = false;
    } config;

    struct Screen
    {
        int width = 1280;
        int height = 800;
        float Aspect() const { return float(width) / float(height); }
    } screen;
}

namespace Memory
{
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

    PIMAGE_NT_HEADERS Headers()
    {
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        return reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
    }

    std::vector<std::uint8_t*> FindAll(const char* signature)
    {
        std::vector<std::uint8_t*> results;
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto nt = Headers();
        auto section = IMAGE_FIRST_SECTION(nt);
        const auto pattern = ParsePattern(signature);
        const size_t n = pattern.size();
        for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
            if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            const size_t size = section->Misc.VirtualSize;
            std::uint8_t* start = base + section->VirtualAddress;
            for (size_t i = 0; i + n <= size; ++i) {
                size_t j = 0;
                while (j < n && (pattern[j] == -1 || start[i + j] == pattern[j])) ++j;
                if (j == n) results.push_back(start + i);
            }
        }
        return results;
    }

    std::uint8_t* FindOne(const char* name, const char* signature)
    {
        auto hits = FindAll(signature);
        if (hits.size() == 1) return hits[0];
        SPDLOG_ERROR("{}: expected 1 match, found {}. Unsupported game version?", name, hits.size());
        return nullptr;
    }

    std::uint8_t* CallTarget(std::uint8_t* call)
    {
        return call + 5 + *reinterpret_cast<std::int32_t*>(call + 1);
    }

    std::vector<std::uint8_t*> FindCallsTo(std::uint8_t* target)
    {
        std::vector<std::uint8_t*> calls;
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto nt = Headers();
        auto section = IMAGE_FIRST_SECTION(nt);
        for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
            if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            std::uint8_t* start = base + section->VirtualAddress;
            const size_t size = section->Misc.VirtualSize;
            for (size_t i = 0; i + 5 <= size; ++i)
                if (start[i] == 0xE8 && CallTarget(start + i) == target) calls.push_back(start + i);
        }
        return calls;
    }

    template <typename T>
    T Read(std::uint8_t* at)
    {
        T value;
        std::memcpy(&value, at, sizeof(T));
        return value;
    }

    void Write(void* address, const void* data, size_t size)
    {
        DWORD oldProtect;
        if (VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            std::memcpy(address, data, size);
            VirtualProtect(address, size, oldProtect, &oldProtect);
        }
    }

    void** FindImport(const char* dll, const char* function)
    {
        auto base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto& dir = Headers()->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        for (auto imp = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(base + dir.VirtualAddress); imp->Name; ++imp) {
            if (_stricmp(reinterpret_cast<char*>(base + imp->Name), dll) != 0) continue;
            auto names = reinterpret_cast<PIMAGE_THUNK_DATA>(base + imp->OriginalFirstThunk);
            auto slots = reinterpret_cast<PIMAGE_THUNK_DATA>(base + imp->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++slots) {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                auto byName = reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(base + names->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(byName->Name), function) == 0)
                    return reinterpret_cast<void**>(&slots->u1.Function);
            }
        }
        return nullptr;
    }

    template <typename T>
    bool HookImport(const char* dll, const char* function, T hook, T& original)
    {
        void** slot = FindImport(dll, function);
        if (!slot) {
            SPDLOG_ERROR("Import {}!{} not found.", dll, function);
            return false;
        }
        original = reinterpret_cast<T>(*slot);
        void* replacement = reinterpret_cast<void*>(hook);
        Write(slot, &replacement, sizeof(void*));
        return true;
    }

    template <typename T>
    void PatchSlot(void** vtable, int index, T hook, T& original)
    {
        void* replacement = reinterpret_cast<void*>(hook);
        if (vtable[index] == replacement) return;
        original = reinterpret_cast<T>(vtable[index]);
        Write(&vtable[index], &replacement, sizeof(void*));
    }

    SafetyHookInline Inline(void* target, void* detour)
    {
        auto hook = safetyhook::create_inline(target, detour, SafetyHookInline::StartDisabled);
        if (hook) (void)hook.enable();
        return hook;
    }
}

namespace Hud
{
    float Scale() { return (std::min)(screen.width / kCanvasWidth, screen.height / kCanvasHeight); }
    float FitX() { return Scale() * kCanvasWidth / screen.width; }
    float FitY() { return Scale() * kCanvasHeight / screen.height; }
    bool Wide() { return screen.Aspect() > kNativeAspect + 0.001f; }
    bool Narrow() { return screen.Aspect() < kNativeAspect - 0.001f; }
    bool Centered() { return config.hudFix && Wide(); }
    bool Anchored() { return config.hudFix && config.edgeHud && Narrow(); }
    bool Active() { return Centered() || Anchored(); }
    float ShapeY() { return (screen.width / kCanvasWidth) / (screen.height / kCanvasHeight); }
    float uiProjection[2] = {};

    RECT Fit(const RECT& r)
    {
        if (Anchored()) {
            const float cy = (r.top + r.bottom) * 0.5f;
            return { r.left, LONG(std::floor(cy + (r.top - cy) * ShapeY())), r.right, LONG(std::ceil(cy + (r.bottom - cy) * ShapeY())) };
        }
        const float cx = screen.width * 0.5f;
        const float cy = screen.height * 0.5f;
        return { LONG(std::floor(cx + (r.left - cx) * FitX())), LONG(std::floor(cy + (r.top - cy) * FitY())),
                 LONG(std::ceil(cx + (r.right - cx) * FitX())), LONG(std::ceil(cy + (r.bottom - cy) * FitY())) };
    }

    void Unfit(float* point)
    {
        point[0] = screen.width * 0.5f + (point[0] - screen.width * 0.5f) / FitX();
        point[1] = screen.height * 0.5f + (point[1] - screen.height * 0.5f) / FitY();
    }
}

namespace Setup
{
    bool InitializeLogging()
    {
        WCHAR dllPath[MAX_PATH] = {};
        if (GetModuleFileNameW(thisModule, dllPath, MAX_PATH) == 0) return false;
        fixPath = fs::path(dllPath).parent_path();
        try {
            auto logger = std::make_shared<spdlog::logger>(kFixName,
                std::make_shared<spdlog::sinks::basic_file_sink_mt>((fixPath / (std::string(kFixName) + ".log")).string(), true));
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("Metal Gear Rising: Revengeance Any Aspect Ratio fix initialized.");
            return true;
        } catch (...) {
            return false;
        }
    }

    void WriteDefaultConfig(const fs::path& path)
    {
        std::ofstream ini(path);
        ini << "[Resolution]\n"
            << "; Game resolution. 0 = desktop resolution.\n"
            << "Width = 1280\nHeight = 800\n\n"
            << "[FOV]\n"
            << "; 1.0 = the 16:9 horizontal FOV. Wider screens see more at the sides.\n"
            << "; 1.1 = 110%, 0.9 = 90% (range 0.5 to 2.0).\n"
            << "Multiplier = 1.0\n\n"
            << "[HUD]\n"
            << "; 1 = on screens wider than 16:9, the HUD and menus stay 16:9 in the middle. 0 = original game HUD.\n"
            << "HudFix = 1\n"
            << "; 1 = on screens taller than 16:9 (16:10, 4:3), keep HUD elements unstretched at the screen edges.\n"
            << "; Some menu tints and logos then sit at the top. 0 = original game HUD.\n"
            << "EdgeHud = 0\n";
    }

    void LoadConfiguration()
    {
        const fs::path path = fixPath / (std::string(kFixName) + ".ini");
        if (!fs::exists(path)) WriteDefaultConfig(path);

        std::ifstream file(path);
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        int hudFix = 1;
        int edgeHud = 0;
        inipp::get_value(ini.sections["Resolution"], "Width", config.width);
        inipp::get_value(ini.sections["Resolution"], "Height", config.height);
        inipp::get_value(ini.sections["FOV"], "Multiplier", config.fovMultiplier);
        inipp::get_value(ini.sections["HUD"], "HudFix", hudFix);
        inipp::get_value(ini.sections["HUD"], "EdgeHud", edgeHud);
        config.hudFix = hudFix != 0;
        config.edgeHud = edgeHud != 0;

        if (config.width < 0 || config.height < 0 || (config.width == 0) != (config.height == 0)) {
            SPDLOG_ERROR("Invalid resolution {}x{}; using the desktop resolution.", config.width, config.height);
            config.width = config.height = 0;
        }
        if (!(config.fovMultiplier >= 0.5f && config.fovMultiplier <= 2.0f)) {
            SPDLOG_ERROR("FOV Multiplier must be 0.5-2.0; using 1.0.");
            config.fovMultiplier = 1.0f;
        }
    }

    void ChooseScreenSize()
    {
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
        const int monitorWidth = mi.rcMonitor.right - mi.rcMonitor.left;
        const int monitorHeight = mi.rcMonitor.bottom - mi.rcMonitor.top;
        screen.width = config.width > 0 ? config.width : monitorWidth;
        screen.height = config.height > 0 ? config.height : monitorHeight;
        if (screen.width > monitorWidth || screen.height > monitorHeight) {
            const double s = (std::min)(double(monitorWidth) / screen.width, double(monitorHeight) / screen.height);
            screen.width = int(screen.width * s);
            screen.height = int(screen.height * s);
        }
        SPDLOG_INFO("Monitor {}x{}, game {}x{}, FOV multiplier {:.2f}, HUD {}.", monitorWidth, monitorHeight,
                    screen.width, screen.height, config.fovMultiplier, Hud::Centered() ? "centred" : Hud::Anchored() ? "at the edges" : "stock");
    }
}

namespace Resolution
{
    std::uint32_t* deviceSize[4] = {};
    std::uint32_t* renderSize[6] = {};

    void HookDeviceSize()
    {
        auto p = Memory::FindOne("Device size switch",
            "83 F8 05 0F 87 ?? ?? ?? ?? FF 24 85 ?? ?? ?? ?? B8 20 03 00 00 A3 ?? ?? ?? ?? A3 ?? ?? ?? ?? B8 58 02 00 00 EB");
        if (!p) return;
        std::uint8_t* heightStores = p + 0x26 + static_cast<std::int8_t>(p[0x25]);
        if (heightStores[0] != 0xA3 || heightStores[5] != 0xA3) {
            SPDLOG_ERROR("Device size switch: unexpected height stores.");
            return;
        }
        deviceSize[0] = Memory::Read<std::uint32_t*>(p + 0x16);
        deviceSize[1] = Memory::Read<std::uint32_t*>(p + 0x1B);
        deviceSize[2] = Memory::Read<std::uint32_t*>(heightStores + 1);
        deviceSize[3] = Memory::Read<std::uint32_t*>(heightStores + 6);
        std::uint8_t* merge = p + 9 + Memory::Read<std::int32_t>(p + 5);
        static SafetyHookMid hook = safetyhook::create_mid(merge, [](SafetyHookContext&) {
            *deviceSize[0] = *deviceSize[1] = screen.width;
            *deviceSize[2] = *deviceSize[3] = screen.height;
        });
    }

    void HookRenderInit()
    {
        auto p = Memory::FindOne("Render size init",
            "A1 ?? ?? ?? ?? A3 ?? ?? ?? ?? 89 35 ?? ?? ?? ?? 89 15 ?? ?? ?? ?? 89 35 ?? ?? ?? ?? DB 05 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? 89 0D ?? ?? ?? ?? DC 35");
        if (!p) return;
        std::uint8_t* merge = p + 0x1C;
        if (Memory::Read<std::uint16_t>(merge + 0x5A) != 0x0D8B || Memory::Read<std::uint16_t>(merge + 0x60) != 0x158B) {
            SPDLOG_ERROR("Render size init: unexpected render size copy.");
            return;
        }
        renderSize[0] = Memory::Read<std::uint32_t*>(p + 6);
        renderSize[1] = Memory::Read<std::uint32_t*>(p + 12);
        renderSize[2] = Memory::Read<std::uint32_t*>(p + 18);
        renderSize[3] = Memory::Read<std::uint32_t*>(p + 24);
        renderSize[4] = Memory::Read<std::uint32_t*>(merge + 0x5C);
        renderSize[5] = Memory::Read<std::uint32_t*>(merge + 0x62);
        static SafetyHookMid hook = safetyhook::create_mid(merge, [](SafetyHookContext&) {
            SPDLOG_INFO("Render size {}x{} -> {}x{}", *renderSize[2], *renderSize[3], screen.width, screen.height);
            *renderSize[0] = *renderSize[2] = *renderSize[4] = screen.width;
            *renderSize[1] = *renderSize[3] = *renderSize[5] = screen.height;
        });
    }

    void HookRenderPreset()
    {
        auto p = Memory::FindOne("Render size preset",
            "D9 02 D9 6C 24 08 DF 7C 24 08 8B 74 24 08 89 35 ?? ?? ?? ?? D9 6C 24 06 D9 01");
        if (!p) return;
        static SafetyHookMid hook = safetyhook::create_mid(p, [](SafetyHookContext& ctx) {
            *reinterpret_cast<float*>(ctx.edx) = float(screen.width);
            *reinterpret_cast<float*>(ctx.ecx) = float(screen.height);
        });
    }

    void Install()
    {
        HookDeviceSize();
        HookRenderInit();
        HookRenderPreset();
    }
}

namespace Window
{
    using CreateWindowExAFn = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
    CreateWindowExAFn oCreateWindowExA = nullptr;

    HWND WINAPI HookedCreateWindowExA(DWORD exStyle, LPCSTR className, LPCSTR title, DWORD style, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
    {
        if (parent) return oCreateWindowExA(exStyle, className, title, style, x, y, w, h, parent, menu, instance, param);
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
        const int left = mi.rcMonitor.left + (mi.rcMonitor.right - mi.rcMonitor.left - screen.width) / 2;
        const int top = mi.rcMonitor.top + (mi.rcMonitor.bottom - mi.rcMonitor.top - screen.height) / 2;
        style = WS_POPUP | (style & WS_VISIBLE);
        exStyle &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME | WS_EX_TOPMOST);
        return oCreateWindowExA(exStyle, className, title, style, left, top, screen.width, screen.height, parent, menu, instance, param);
    }

    void Install()
    {
        Memory::HookImport("USER32.dll", "CreateWindowExA", &HookedCreateWindowExA, oCreateWindowExA);
    }
}

namespace Camera
{
    using PerspectiveFn = void* (__cdecl*)(void*, float, float, float, float, int, int);
    SafetyHookInline perspective;
    SafetyHookInline uiDistance;
    SafetyHookInline worldToScreen;
    std::vector<void*> uiCameraReturns;

    bool IsUiCamera(void* returnAddress)
    {
        for (void* r : uiCameraReturns) if (r == returnAddress) return true;
        return false;
    }

    float WidenedFov(float fovY)
    {
        const float hfov = 2.0f * std::atan(std::tan(fovY * 0.5f) * kNativeAspect);
        const float hfovOut = (std::min)(hfov * config.fovMultiplier, kMaxFov);
        const float tanH = std::tan(hfovOut * 0.5f) * (std::max)(1.0f, screen.Aspect() / kNativeAspect);
        return 2.0f * std::atan(tanH / screen.Aspect());
    }

    void* __cdecl HookedPerspective(void* matrix, float fovY, float aspect, float zn, float zf, int a, int b)
    {
        void* caller = _ReturnAddress();
        if (IsUiCamera(caller)) {
            void* result = perspective.ccall<void*>(matrix, fovY, aspect, zn, zf, a, b);
            const float* m = static_cast<float*>(matrix);
            Hud::uiProjection[0] = std::fabs(m[0]);
            Hud::uiProjection[1] = std::fabs(m[5]);
            return result;
        }
        const bool gameView = std::fabs(aspect - kNativeAspect) < 0.0005f || std::fabs(aspect - screen.Aspect()) < 0.0005f;
        const bool changed = std::fabs(screen.Aspect() - kNativeAspect) > 0.001f || config.fovMultiplier != 1.0f;
        if (gameView && changed && fovY > 0.0f && fovY < 3.1f) {
            fovY = WidenedFov(fovY);
            aspect = screen.Aspect();
        }
        return perspective.ccall<void*>(matrix, fovY, aspect, zn, zf, a, b);
    }

    void __fastcall HookedUiDistance(void* self, void*, float* eye)
    {
        uiDistance.thiscall<void>(self, eye);
        eye[2] = -kUiCameraDistancePerPixel * float(screen.height);
    }

    std::vector<void*> effectProjections;
    void* hudCamera = nullptr;

    int __fastcall HookedWorldToScreen(void* self, void*, float* out, const float* in)
    {
        void* caller = _ReturnAddress();
        const int visible = worldToScreen.thiscall<int>(self, out, in);
        if (!visible || !out || self != hudCamera) return visible;
        for (void* e : effectProjections) if (e == caller) return visible;
        Hud::Unfit(out);
        return visible;
    }

    void HookPerspective()
    {
        auto p = Memory::FindOne("Perspective builder", "51 D9 44 24 0C 56 DC 0D ?? ?? ?? ?? D9 5C 24 10 D9 44 24 10 E8");
        if (!p) return;
        for (auto call : Memory::FindAll("D8 0D ?? ?? ?? ?? D9 1C 24 51 E8 ?? ?? ?? ?? 83 C4 1C C2 14 00"))
            if (Memory::CallTarget(call + 10) == p) uiCameraReturns.push_back(call + 15);
        if (uiCameraReturns.size() != 2) SPDLOG_ERROR("UI cameras: expected 2, found {}.", uiCameraReturns.size());
        perspective = Memory::Inline(p, reinterpret_cast<void*>(&HookedPerspective));
    }

    void HookUiDistance()
    {
        auto p = Memory::FindOne("UI camera distance",
            "8B 44 24 04 D9 EE 8B 0D ?? ?? ?? ?? D9 10 D9 58 04 D9 05 ?? ?? ?? ?? D9 50 08 D9 E8 D9 58 0C 83 F9 05");
        if (p) uiDistance = Memory::Inline(p, reinterpret_cast<void*>(&HookedUiDistance));
    }

    void HookWorldToScreen()
    {
        auto p = Memory::FindOne("World to screen",
            "D9 05 ?? ?? ?? ?? 8B 54 24 08 51 D9 1C 24 8D 81 B0 00 00 00 50 8B 44 24 0C 52 50 E8 ?? ?? ?? ?? C2 08 00");
        if (!p) return;
        static const std::uint8_t cameraFallback[] = { 0x85, 0xC9, 0x75, 0x05, 0xB9 };
        std::vector<std::pair<void*, int>> cameras;
        for (auto call : Memory::FindCallsTo(p)) {
            if (std::search(call - 32, call, std::begin(cameraFallback), std::end(cameraFallback)) != call)
                effectProjections.push_back(call + 5);
            for (std::uint8_t* at = call - 5; at >= call - 48; --at) {
                if (*at != 0xB9) continue;
                void* camera = Memory::Read<void*>(at + 1);
                auto it = std::find_if(cameras.begin(), cameras.end(), [&](const auto& c) { return c.first == camera; });
                if (it == cameras.end()) cameras.push_back({ camera, 1 }); else ++it->second;
                break;
            }
        }
        auto most = std::max_element(cameras.begin(), cameras.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        if (most == cameras.end()) {
            SPDLOG_ERROR("World to screen: main camera not found.");
            return;
        }
        hudCamera = most->first;
        SPDLOG_INFO("World to screen: {} effect call sites left unchanged.", effectProjections.size());
        worldToScreen = Memory::Inline(p, reinterpret_cast<void*>(&HookedWorldToScreen));
    }

    void Install()
    {
        HookPerspective();
        HookUiDistance();
        if (Hud::Centered()) HookWorldToScreen();
    }
}

namespace Direct3D
{
    constexpr UINT kOrthoRegister = 54;
    constexpr UINT kSpriteRegister = 58;
    constexpr UINT kPanelRows[][2] = { { 4, 7 }, { 8, 11 }, { 24, 27 } };

    using Create9Fn = IDirect3D9* (WINAPI*)(UINT);
    using CreateDeviceFn = HRESULT(__stdcall*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
    using ResetFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
    using SetScissorFn = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*);
    using DrawPrimitiveFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
    using DrawIndexedFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    using DrawPrimitiveUPFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
    using DrawIndexedUPFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
    using SetConstantsFn = HRESULT(__stdcall*)(IDirect3DDevice9*, UINT, const float*, UINT);

    Create9Fn oCreate9 = nullptr;
    CreateDeviceFn oCreateDevice = nullptr;
    ResetFn oReset = nullptr;
    SetScissorFn oSetScissor = nullptr;
    DrawPrimitiveFn oDrawPrimitive = nullptr;
    DrawIndexedFn oDrawIndexed = nullptr;
    DrawPrimitiveUPFn oDrawPrimitiveUP = nullptr;
    DrawIndexedUPFn oDrawIndexedUP = nullptr;
    SetConstantsFn oSetConstants = nullptr;

    enum class Layer { None, Ortho, UiCamera };

    struct HudState
    {
        float constants[256][4] = {};
        float stockProjection[8] = {};
        float fittedProjection[8] = {};
        Layer layer = Layer::None;
        RECT gameScissor = {};
        RECT appliedScissor = {};
        bool hasScissor = false;
    } hud;

    void ForceWindowed(D3DPRESENT_PARAMETERS* pp)
    {
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        pp->BackBufferWidth = screen.width;
        pp->BackBufferHeight = screen.height;
    }

    bool IsScreenOrtho(const float* r0, const float* r1)
    {
        auto same = [](float a, float b) { return std::fabs(a - b) < 1e-6f; };
        return same(r0[0], 2.0f / screen.width) && r0[1] == 0.0f && r0[2] == 0.0f && same(r0[3], -1.0f) &&
               r1[0] == 0.0f && same(r1[1], -2.0f / screen.height) && r1[2] == 0.0f && same(r1[3], 1.0f);
    }

    bool IsUiProjection(const float* r0, const float* r1)
    {
        return Hud::uiProjection[0] > 0.0f && std::fabs(std::fabs(r0[0]) - Hud::uiProjection[0]) < 1e-4f &&
               std::fabs(std::fabs(r1[1]) - Hud::uiProjection[1]) < 1e-4f && r0[1] == 0.0f && r1[0] == 0.0f;
    }

    float PanelShift()
    {
        if (!Hud::Centered() || !hud.hasScissor) return 0.0f;
        const float centre = (hud.gameScissor.left + hud.gameScissor.right) * 0.5f;
        return (2.0f * centre / screen.width - 1.0f) * (Hud::FitX() - 1.0f);
    }

    bool IsHudPanelView()
    {
        const auto& c = hud.constants;
        return c[0][0] == 1.0f && c[0][1] == 0.0f && c[0][2] == 0.0f && c[0][3] == 0.0f &&
               c[1][0] == 0.0f && c[1][1] == 1.0f && c[1][2] == 0.0f && c[1][3] == 0.0f &&
               c[2][0] == 0.0f && c[2][1] == 0.0f && c[2][2] == 1.0f && c[2][3] == -10.0f;
    }

    constexpr UINT kMaxMeasuredVertices = 512;

    struct Coverage
    {
        bool valid = false;
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        bool Width() const { return valid && minX <= -0.99f && maxX >= 0.99f; }
        bool Height() const { return valid && minY <= -0.99f && maxY >= 0.99f; }
        void Add(const Coverage& o)
        {
            if (!o.valid) return;
            valid = true;
            minX = (std::min)(minX, o.minX); maxX = (std::max)(maxX, o.maxX);
            minY = (std::min)(minY, o.minY); maxY = (std::max)(maxY, o.maxY);
        }
    };

    struct ElementGroup
    {
        float transform[8] = {};
        Coverage bounds;
    };

    std::vector<ElementGroup> currentGroups;
    std::vector<ElementGroup> previousGroups;

    UINT VertexCount(D3DPRIMITIVETYPE type, UINT primitives)
    {
        switch (type) {
        case D3DPT_TRIANGLELIST: return primitives * 3;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN: return primitives + 2;
        default: return 0;
        }
    }

    Coverage MeasureCoverage(const void* vertices, UINT stride, UINT count)
    {
        Coverage result;
        if (!vertices || count == 0 || count > kMaxMeasuredVertices || stride < 12) return result;
        const auto& c = hud.constants;
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (UINT i = 0; i < count; ++i) {
            const float* v = reinterpret_cast<const float*>(static_cast<const std::uint8_t*>(vertices) + i * stride);
            float world[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            for (int r = 0; r < 3; ++r)
                world[r] = c[kSpriteRegister + r][0] * v[0] + c[kSpriteRegister + r][1] * v[1] + c[kSpriteRegister + r][2] * v[2] + c[kSpriteRegister + r][3];
            float clip[4];
            for (int r = 0; r < 4; ++r)
                clip[r] = c[kOrthoRegister + r][0] * world[0] + c[kOrthoRegister + r][1] * world[1] + c[kOrthoRegister + r][2] * world[2] + c[kOrthoRegister + r][3];
            if (clip[3] <= 1e-6f) return Coverage{};
            minX = (std::min)(minX, clip[0] / clip[3]); maxX = (std::max)(maxX, clip[0] / clip[3]);
            minY = (std::min)(minY, clip[1] / clip[3]); maxY = (std::max)(maxY, clip[1] / clip[3]);
        }
        result.valid = true;
        result.minX = minX; result.maxX = maxX; result.minY = minY; result.maxY = maxY;
        return result;
    }

    Coverage& GroupBounds(std::vector<ElementGroup>& groups, bool create)
    {
        static Coverage none;
        const float* transform = hud.constants[kSpriteRegister];
        for (auto& g : groups)
            if (std::memcmp(g.transform, transform, sizeof(g.transform)) == 0) return g.bounds;
        if (!create || groups.size() >= 128) return none = Coverage{};
        groups.push_back({});
        std::memcpy(groups.back().transform, transform, sizeof(groups.back().transform));
        return groups.back().bounds;
    }

    Coverage MeasureBuffer(IDirect3DDevice9* dev, UINT first, UINT count)
    {
        if (count == 0 || count > kMaxMeasuredVertices) return {};
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT offset = 0, stride = 0;
        if (FAILED(dev->GetStreamSource(0, &vb, &offset, &stride)) || !vb) return {};
        Coverage result;
        void* data = nullptr;
        if (stride >= 12 && SUCCEEDED(vb->Lock(offset + first * stride, count * stride, &data, D3DLOCK_READONLY)) && data) {
            result = MeasureCoverage(data, stride, count);
            vb->Unlock();
        }
        vb->Release();
        return result;
    }

    bool IsUntransformedSprite()
    {
        return std::fabs(hud.constants[kSpriteRegister][0]) == 1.0f && std::fabs(hud.constants[kSpriteRegister + 1][1]) == 1.0f;
    }

    bool IsScreenScaledSprite()
    {
        return std::fabs(hud.constants[kSpriteRegister][0]) == float(screen.width) && std::fabs(hud.constants[kSpriteRegister + 1][1]) == float(screen.height);
    }

    bool IsPlanarTexture(IDirect3DBaseTexture9* texture)
    {
        D3DSURFACE_DESC desc;
        if (!texture || texture->GetType() != D3DRTYPE_TEXTURE || FAILED(static_cast<IDirect3DTexture9*>(texture)->GetLevelDesc(0, &desc))) return false;
        return desc.Format == D3DFMT_L8 || desc.Format == D3DFMT_A8 || desc.Format == D3DFMT_L16;
    }

    bool IsMovieFrame(IDirect3DDevice9* dev)
    {
        bool planar = false;
        for (DWORD stage = 0; stage < 3 && !planar; ++stage) {
            IDirect3DBaseTexture9* texture = nullptr;
            if (FAILED(dev->GetTexture(stage, &texture)) || !texture) continue;
            planar = IsPlanarTexture(texture);
            texture->Release();
        }
        return planar;
    }

    bool IsBackdropTexture(IDirect3DDevice9* dev)
    {
        if (IsUntransformedSprite()) return true;
        if (IsScreenScaledSprite()) return !IsMovieFrame(dev);
        IDirect3DBaseTexture9* texture = nullptr;
        if (FAILED(dev->GetTexture(0, &texture)) || !texture) return true;
        bool backdrop = false;
        D3DSURFACE_DESC desc;
        if (texture->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(texture)->GetLevelDesc(0, &desc)))
            backdrop = (desc.Usage & D3DUSAGE_RENDERTARGET) || (desc.Width <= 64 && desc.Height <= 64);
        texture->Release();
        return backdrop;
    }

    bool IsScreenEffect(IDirect3DDevice9* dev, const Coverage& coverage)
    {
        if (hud.layer == Layer::Ortho) return coverage.Width() && coverage.Height() && IsBackdropTexture(dev);
        if (hud.layer != Layer::UiCamera) return false;
        GroupBounds(currentGroups, true).Add(coverage);
        const Coverage& group = GroupBounds(previousGroups, false);
        return Hud::Centered() ? group.Height() : group.Width();
    }

    void SyncScissor(IDirect3DDevice9* dev, bool fit)
    {
        if (!hud.hasScissor) return;
        const RECT want = fit ? Hud::Fit(hud.gameScissor) : hud.gameScissor;
        if (std::memcmp(&want, &hud.appliedScissor, sizeof(RECT)) == 0) return;
        hud.appliedScissor = want;
        oSetScissor(dev, &want);
    }

    bool DrawingToScreen(IDirect3DDevice9* dev)
    {
        static IDirect3DSurface9* lastTarget = nullptr;
        static bool lastIsScreen = true;
        IDirect3DSurface9* target = nullptr;
        if (FAILED(dev->GetRenderTarget(0, &target)) || !target) return true;
        if (target != lastTarget) {
            D3DSURFACE_DESC desc;
            lastIsScreen = FAILED(target->GetDesc(&desc)) || (int(desc.Width) == screen.width && int(desc.Height) == screen.height);
            lastTarget = target;
        }
        target->Release();
        return lastIsScreen;
    }

    template <typename F>
    HRESULT WithStockProjection(IDirect3DDevice9* dev, F&& draw)
    {
        oSetConstants(dev, kOrthoRegister, hud.stockProjection, 2);
        const HRESULT hr = draw();
        oSetConstants(dev, kOrthoRegister, hud.fittedProjection, 2);
        return hr;
    }

    template <typename F>
    HRESULT Draw(IDirect3DDevice9* dev, const Coverage& coverage, F&& draw)
    {
        const bool fitted = hud.layer != Layer::None && Hud::Centered();
        if (hud.layer != Layer::None && !DrawingToScreen(dev)) {
            SyncScissor(dev, false);
            return fitted ? WithStockProjection(dev, draw) : draw();
        }
        const bool panel = IsHudPanelView();
        SyncScissor(dev, hud.layer != Layer::None || panel);
        if (panel) {
            const float shift = PanelShift();
            if (shift == 0.0f) return draw();
            for (const auto& rows : kPanelRows) {
                float moved[4];
                for (int i = 0; i < 4; ++i) moved[i] = hud.constants[rows[0]][i] + shift * hud.constants[rows[1]][i];
                oSetConstants(dev, rows[0], moved, 1);
            }
            const HRESULT hr = draw();
            for (const auto& rows : kPanelRows) oSetConstants(dev, rows[0], hud.constants[rows[0]], 1);
            return hr;
        }
        if (hud.layer == Layer::None) return draw();
        const bool effect = IsScreenEffect(dev, coverage);
        if (fitted) return effect ? WithStockProjection(dev, draw) : draw();
        if (effect) return draw();
        float shape[4];
        for (int i = 0; i < 4; ++i) shape[i] = hud.constants[kSpriteRegister + 1][i] * (i < 3 ? Hud::ShapeY() : 1.0f);
        oSetConstants(dev, kSpriteRegister + 1, shape, 1);
        const HRESULT hr = draw();
        oSetConstants(dev, kSpriteRegister + 1, hud.constants[kSpriteRegister + 1], 1);
        return hr;
    }

    bool Measurable(UINT n) { return hud.layer == Layer::UiCamera || (hud.layer == Layer::Ortho && n <= 2); }

    HRESULT __stdcall HookedDrawPrimitive(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT start, UINT n)
    {
        const Coverage coverage = Measurable(n) ? MeasureBuffer(d, start, VertexCount(t, n)) : Coverage{};
        return Draw(d, coverage, [&] { return oDrawPrimitive(d, t, start, n); });
    }

    HRESULT __stdcall HookedDrawIndexed(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minIndex, UINT vertices, UINT start, UINT n)
    {
        const Coverage coverage = Measurable(n) ? MeasureBuffer(d, base + minIndex, vertices) : Coverage{};
        return Draw(d, coverage, [&] { return oDrawIndexed(d, t, base, minIndex, vertices, start, n); });
    }

    HRESULT __stdcall HookedDrawPrimitiveUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT n, const void* v, UINT stride)
    {
        const Coverage coverage = Measurable(n) ? MeasureCoverage(v, stride, VertexCount(t, n)) : Coverage{};
        return Draw(d, coverage, [&] { return oDrawPrimitiveUP(d, t, n, v, stride); });
    }

    HRESULT __stdcall HookedDrawIndexedUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT minIndex, UINT vertices, UINT n,
                                         const void* indices, D3DFORMAT format, const void* v, UINT stride)
    {
        const void* first = v ? static_cast<const std::uint8_t*>(v) + minIndex * stride : nullptr;
        const Coverage coverage = Measurable(n) ? MeasureCoverage(first, stride, vertices) : Coverage{};
        return Draw(d, coverage, [&] { return oDrawIndexedUP(d, t, minIndex, vertices, n, indices, format, v, stride); });
    }

    HRESULT __stdcall HookedSetConstants(IDirect3DDevice9* dev, UINT start, const float* data, UINT count)
    {
        if (data && start + count <= 256) std::memcpy(hud.constants[start], data, count * 16);
        const HRESULT hr = oSetConstants(dev, start, data, count);
        if (!data || start > kOrthoRegister + 1 || start + count <= kOrthoRegister) return hr;
        const float* r0 = hud.constants[kOrthoRegister];
        const float* r1 = hud.constants[kOrthoRegister + 1];
        hud.layer = IsScreenOrtho(r0, r1) ? Layer::Ortho : IsUiProjection(r0, r1) ? Layer::UiCamera : Layer::None;
        if (hud.layer == Layer::None || !Hud::Centered()) return hr;
        std::memcpy(hud.stockProjection, r0, sizeof(hud.stockProjection));
        std::memcpy(hud.fittedProjection, hud.stockProjection, sizeof(hud.fittedProjection));
        hud.fittedProjection[0] *= Hud::FitX();
        hud.fittedProjection[3] *= Hud::FitX();
        hud.fittedProjection[5] *= Hud::FitY();
        hud.fittedProjection[7] *= Hud::FitY();
        return oSetConstants(dev, kOrthoRegister, hud.fittedProjection, 2);
    }

    HRESULT __stdcall HookedSetScissor(IDirect3DDevice9* dev, const RECT* r)
    {
        if (r) {
            hud.gameScissor = *r;
            hud.appliedScissor = *r;
            hud.hasScissor = true;
        }
        return oSetScissor(dev, r);
    }

    using PresentFn = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    PresentFn oPresent = nullptr;

    HRESULT __stdcall HookedPresent(IDirect3DDevice9* dev, const RECT* source, const RECT* dest, HWND window, const RGNDATA* dirty)
    {
        previousGroups.swap(currentGroups);
        currentGroups.clear();
        return oPresent(dev, source, dest, window, dirty);
    }

    HRESULT __stdcall HookedReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
    {
        ForceWindowed(pp);
        hud.hasScissor = false;
        return oReset(dev, pp);
    }

    void HookDevice(IDirect3DDevice9* device)
    {
        void** vtable = *reinterpret_cast<void***>(device);
        Memory::PatchSlot(vtable, 16, &HookedReset, oReset);
        if (!Hud::Active()) return;
        Memory::PatchSlot(vtable, 17, &HookedPresent, oPresent);
        Memory::PatchSlot(vtable, 75, &HookedSetScissor, oSetScissor);
        Memory::PatchSlot(vtable, 81, &HookedDrawPrimitive, oDrawPrimitive);
        Memory::PatchSlot(vtable, 82, &HookedDrawIndexed, oDrawIndexed);
        Memory::PatchSlot(vtable, 83, &HookedDrawPrimitiveUP, oDrawPrimitiveUP);
        Memory::PatchSlot(vtable, 84, &HookedDrawIndexedUP, oDrawIndexedUP);
        Memory::PatchSlot(vtable, 94, &HookedSetConstants, oSetConstants);
        SPDLOG_INFO("HUD hooks installed.");
    }

    HRESULT __stdcall HookedCreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags,
                                         D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** device)
    {
        ForceWindowed(pp);
        const HRESULT hr = oCreateDevice(d3d, adapter, type, window, flags, pp, device);
        if (SUCCEEDED(hr) && device && *device) HookDevice(*device);
        else SPDLOG_ERROR("CreateDevice failed: {:08X}", static_cast<unsigned>(hr));
        return hr;
    }

    IDirect3D9* WINAPI HookedCreate9(UINT sdk)
    {
        IDirect3D9* d3d = oCreate9(sdk);
        if (d3d) Memory::PatchSlot(*reinterpret_cast<void***>(d3d), 16, &HookedCreateDevice, oCreateDevice);
        return d3d;
    }

    void Install()
    {
        Memory::HookImport("d3d9.dll", "Direct3DCreate9", &HookedCreate9, oCreate9);
    }
}

namespace
{
    void MakeDpiAware()
    {
        using SetContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto setContext = reinterpret_cast<SetContextFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
        if (!setContext || !setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    }

    void Initialize()
    {
        if (!Setup::InitializeLogging()) return;
        Setup::LoadConfiguration();
        Setup::ChooseScreenSize();
        Resolution::Install();
        Window::Install();
        Camera::Install();
        Direct3D::Install();
        SPDLOG_INFO("Deployment complete.");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        thisModule = module;
        MakeDpiAware();
        Initialize();
    }
    return TRUE;
}
