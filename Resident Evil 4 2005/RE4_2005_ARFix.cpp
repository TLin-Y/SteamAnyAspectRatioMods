#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d9.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <regex>
#include <span>
#include <string>

#pragma comment(lib, "shell32.lib")

#if !defined(_M_IX86)
#error Resident Evil 4 (2005) is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    constexpr float WideAspect = 16.0f / 9.0f;
    constexpr float StockCameraAspect = 4.0f / 3.0f;
    constexpr double StockWidthScale = 1280.0;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path fixFolder;

    struct Settings
    {
        int width = 0;
        int height = 0;
        float fov = 1.0f;
    } settings;

    void OpenLog()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        fixFolder = std::filesystem::path(path).remove_filename();
        try {
            auto logger = spdlog::basic_logger_mt("RE4", (fixFolder / "RE4_2005_ARFix.log").string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    void ReadSettings()
    {
        std::ifstream file(fixFolder / "RE4_2005_ARFix.ini");
        if (!file) spdlog::warn("INI not found, using defaults");
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        inipp::get_value(ini.sections["FOV"], "Multiplier", settings.fov);
        constexpr int useGameSize = 1;
        if (settings.width == useGameSize) {
            settings.width = settings.height = 0;
        } else if (settings.width <= 0 || settings.height <= 0) {
            settings.width = GetSystemMetrics(SM_CXSCREEN);
            settings.height = GetSystemMetrics(SM_CYSCREEN);
        }
        settings.fov = std::clamp(settings.fov, 0.5f, 2.0f);
        spdlog::info("Resolution {}x{}, FOV {}", settings.width, settings.height, settings.fov);
    }

    namespace Code
    {
        std::uint8_t* Base() { return reinterpret_cast<std::uint8_t*>(exeModule); }

        std::span<std::uint8_t> Text()
        {
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base() + reinterpret_cast<IMAGE_DOS_HEADER*>(Base())->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (std::memcmp(section->Name, ".text", 6) == 0)
                    return { Base() + section->VirtualAddress, section->Misc.VirtualSize };
            return {};
        }

        std::vector<std::uint8_t*> FindAll(const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            auto text = Text();
            std::vector<std::uint8_t*> hits;
            if (text.size() < bytes.size()) return hits;
            for (size_t i = 0; i <= text.size() - bytes.size(); ++i) {
                size_t j = 0;
                while (j < bytes.size() && (bytes[j] == -1 || text[i + j] == bytes[j])) ++j;
                if (j == bytes.size()) hits.push_back(text.data() + i);
            }
            return hits;
        }

        std::uint8_t* FindOne(const char* name, const char* pattern)
        {
            auto hits = FindAll(pattern);
            if (hits.size() != 1) { spdlog::error("{}: {} matches", name, hits.size()); return nullptr; }
            spdlog::info("{}: exe+{:x}", name, hits[0] - Base());
            return hits[0];
        }

        template <class T> T* Operand(std::uint8_t* at) { return *reinterpret_cast<T**>(at); }

        std::uint8_t* CallTarget(std::uint8_t* call)
        {
            auto target = call + 5 + *reinterpret_cast<std::int32_t*>(call + 1);
            while (*target == 0xE9) target = target + 5 + *reinterpret_cast<std::int32_t*>(target + 1);
            return target;
        }

        bool InGame(const std::uint8_t* at)
        {
            auto text = Text();
            return at >= text.data() && at < text.data() + text.size();
        }

        std::vector<std::uint8_t*> X87Reads(const void* from)
        {
            std::vector<std::uint8_t*> operands;
            auto text = Text();
            for (size_t i = 2; i + 4 <= text.size(); ++i) {
                if (*reinterpret_cast<const void* const*>(&text[i]) != from) continue;
                const std::uint8_t opcode = text[i - 2], modrm = text[i - 1];
                if (opcode >= 0xD8 && opcode <= 0xDF && (modrm & 0xC7) == 0x05) operands.push_back(&text[i]);
            }
            return operands;
        }

        void Redirect(std::uint8_t* operand, const void* to)
        {
            DWORD old;
            VirtualProtect(operand, 4, PAGE_EXECUTE_READWRITE, &old);
            *reinterpret_cast<const void**>(operand) = to;
            VirtualProtect(operand, 4, old, &old);
        }

        void SetCallTarget(std::uint8_t* call, const std::uint8_t* target)
        {
            Redirect(call + 1, reinterpret_cast<const void*>(target - (call + 5)));
            FlushInstructionCache(GetCurrentProcess(), call, 5);
        }
    }

    namespace Screen
    {
        int* width = nullptr;
        int* height = nullptr;

        float Aspect()
        {
            if (width && height && *width > 0 && *height > 0) return float(*width) / float(*height);
            if (settings.width > 0 && settings.height > 0) return float(settings.width) / float(settings.height);
            return WideAspect;
        }

        float Stretch() { return Aspect() / WideAspect; }

        bool Find()
        {
            auto site = Code::FindOne("Screen size", "89 0D ?? ?? ?? ?? 5E 5B 8B E5 5D C3");
            if (!site) return false;
            const auto widthStore = site - 5;
            height = Code::Operand<int>(site + 2);
            width = *widthStore == 0xA3 ? Code::Operand<int>(widthStore + 1) : height + 1;
            return true;
        }
    }

    namespace Layout
    {
        double widthScale = StockWidthScale;
        float cameraAspect = StockCameraAspect;
        float vertPlus = 1.0f;
        bool menu = false;

        void Update()
        {
            const float stretch = Screen::Stretch();
            const float layout = menu ? (std::max)(1.0f, stretch) : stretch;
            if (StockWidthScale * layout == widthScale && StockCameraAspect * layout == cameraAspect) return;
            widthScale = StockWidthScale * layout;
            cameraAspect = StockCameraAspect * layout;
            vertPlus = layout < 1.0f ? 1.0f / layout : 1.0f;
            spdlog::info("Aspect {}{}: width scale {}", Screen::Aspect(), menu ? " (menu)" : "", widthScale);
        }

        bool SetMenu(bool value)
        {
            if (menu == value) return false;
            menu = value;
            Update();
            return true;
        }

        const double* Find()
        {
            auto site = Code::FindOne("Width scale", "DC 0D ?? ?? ?? ?? DE F9 D9 5D F8 8B 10 8B 92 ?? ?? ?? ?? FF D2");
            if (!site) return nullptr;
            auto stock = Code::Operand<double>(site + 2);
            if (*stock != StockWidthScale) { spdlog::error("Width scale is {}, expected 1280", *stock); return nullptr; }
            return stock;
        }

        bool Redirect(const double* stockWidthScale, const float* stockCameraAspect)
        {
            Update();
            const auto widthReads = Code::X87Reads(stockWidthScale);
            const auto aspectReads = Code::X87Reads(stockCameraAspect);
            for (auto read : widthReads) Code::Redirect(read, &widthScale);
            for (auto read : aspectReads) Code::Redirect(read, &cameraAspect);
            spdlog::info("Readers: width scale {}, camera aspect {}", widthReads.size(), aspectReads.size());
            return !widthReads.empty() && !aspectReads.empty();
        }
    }

    namespace Camera
    {
        constexpr int CachedFov = 0x18;

        SafetyHookInline setter;
        SafetyHookInline projection;
        SafetyHookInline textureProjection;
        std::vector<float*> cachedFovs;
        std::vector<uintptr_t> sceneCalls;
        int scenes = 0;

        void InvalidateCachedFovs()
        {
            for (auto fov : cachedFovs) *fov = -1.0f;
        }

        void SetMenu(bool value)
        {
            if (Layout::SetMenu(value)) InvalidateCachedFovs();
        }

        float Adjust(float& aspect, float fovY, bool scene)
        {
            if (aspect == StockCameraAspect) aspect = Layout::cameraAspect;
            if (aspect != Layout::cameraAspect) return fovY;
            const float vertPlus = Layout::vertPlus;
            const float multiplier = scene && !Layout::menu ? settings.fov : 1.0f;
            const double half = fovY * std::numbers::pi / 360.0;
            return float(std::atan(std::tan(half) * vertPlus * multiplier) * 360.0 / std::numbers::pi);
        }

        void __fastcall Setter(std::uint8_t* camera, void*, float fovY, float aspect, float zNear, float zFar)
        {
            auto cached = reinterpret_cast<float*>(camera + CachedFov);
            if (std::find(cachedFovs.begin(), cachedFovs.end(), cached) == cachedFovs.end() && cachedFovs.size() < 64) cachedFovs.push_back(cached);
            Layout::Update();
            fovY = Adjust(aspect, fovY, false);
            setter.thiscall<void>(camera, fovY, aspect, zNear, zFar);
        }

        void __cdecl Projection(float* m, float fovY, float aspect, float zNear, float zFar)
        {
            const bool scene = std::find(sceneCalls.begin(), sceneCalls.end(), reinterpret_cast<uintptr_t>(_ReturnAddress())) != sceneCalls.end();
            if (scene) ++scenes;
            Layout::Update();
            fovY = Adjust(aspect, fovY, scene);
            projection.ccall<void>(m, fovY, aspect, zNear, zFar);
        }

        void __cdecl TextureProjection(float* m, float fovY, float aspect, float scaleS, float scaleT, float transS, float transT)
        {
            fovY = Adjust(aspect, fovY, false);
            textureProjection.ccall<void>(m, fovY, aspect, scaleS, scaleT, transS, transT);
        }

        bool IsTextureProjection(std::uint8_t* body)
        {
            static constexpr std::uint8_t scaleByS[] = { 0xD8, 0x75, 0x10, 0xD8, 0x4D, 0x14 };
            return std::search(body, body + 0x50, std::begin(scaleByS), std::end(scaleByS)) != body + 0x50;
        }

        const float* InstallSetter()
        {
            auto sites = Code::FindAll("D9 05 ?? ?? ?? ?? D9 5C 24 04 D9 ?? C0 00 00 00 D9 1C 24 E8");
            std::uint8_t* target = nullptr;
            const float* aspect = nullptr;
            for (auto site : sites) {
                auto constant = Code::Operand<float>(site + 2);
                if (*constant != StockCameraAspect) continue;
                auto t = Code::CallTarget(site + 19);
                if ((target && t != target) || (aspect && constant != aspect)) { spdlog::error("Camera setter: callers disagree"); return nullptr; }
                target = t;
                aspect = constant;
            }
            if (!target) { spdlog::error("Camera setter not found"); return nullptr; }
            spdlog::info("Camera setter: exe+{:x}", target - Code::Base());
            setter = safetyhook::create_inline(target, &Setter);
            return setter ? aspect : nullptr;
        }

        bool InstallProjections(const float* stockAspect)
        {
            std::uint8_t* plain = nullptr;
            std::uint8_t* texture = nullptr;
            for (auto site : Code::FindAll("D9 05 ?? ?? ?? ?? D9 5C 24 04 D9 ?? 34 01 00 00 D9 1C 24 ?? E8")) {
                if (Code::Operand<float>(site + 2) != stockAspect) continue;
                auto t = Code::CallTarget(site + 20);
                const bool isTexture = IsTextureProjection(t);
                auto& slot = isTexture ? texture : plain;
                if (slot && slot != t) { spdlog::error("Camera projections: callers disagree"); return false; }
                slot = t;
                if (!isTexture) sceneCalls.push_back(reinterpret_cast<uintptr_t>(site + 25));
            }
            if (!plain || !texture) { spdlog::error("Camera projections not found"); return false; }
            spdlog::info("Camera projections: exe+{:x}, exe+{:x}", plain - Code::Base(), texture - Code::Base());
            projection = safetyhook::create_inline(plain, &Projection);
            textureProjection = safetyhook::create_inline(texture, &TextureProjection);
            return projection && textureProjection;
        }
    }

    namespace Hud
    {
        constexpr int UnitSize = 0x144;
        constexpr int Parent = 0x68;
        constexpr int Position = 0x94;
        constexpr int Size = 0xDC;
        constexpr float Unset = -20000.0f;

        std::uint8_t* idSystem = nullptr;
        SafetyHookInline update;
        std::vector<std::pair<float*, float>> saved;

        void Scale(float factor, float rootHeight)
        {
            auto count = *reinterpret_cast<std::uint32_t*>(idSystem);
            auto units = *reinterpret_cast<std::uint8_t**>(idSystem + 0x50);
            if (!units || count > 1024) return;
            for (std::uint32_t i = 0; i < count; ++i) {
                auto unit = units + i * UnitSize;
                const bool root = *reinterpret_cast<void**>(unit + Parent) == nullptr;
                for (int field : { Position, Position + 4, Size, Size + 4 }) {
                    auto value = reinterpret_cast<float*>(unit + field);
                    if (*value == Unset || *value == 0.0f) continue;
                    saved.emplace_back(value, *value);
                    *value *= factor * (root && field == Position + 4 ? rootHeight : 1.0f);
                }
            }
        }

        void __fastcall Update(void* self, void*)
        {
            saved.clear();
            const float factor = Layout::menu ? 1.0f : settings.fov;
            const float rootHeight = Layout::menu ? 1.0f : Layout::vertPlus;
            if (factor != 1.0f || rootHeight != 1.0f) Scale(factor, rootHeight);
            update.thiscall<void>(self);
            for (auto [value, original] : saved) *value = original;
        }

        bool Install()
        {
            auto site = Code::FindOne("HUD update", "F7 80 1C 50 00 00 00 00 04 00 74 ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? A1");
            if (!site) return false;
            idSystem = Code::Operand<std::uint8_t>(site + 13);
            update = safetyhook::create_inline(Code::CallTarget(site + 17), &Update);
            return bool(update);
        }
    }

    namespace View
    {
        constexpr int MenuWidth = 640;
        constexpr int OverlayFrames = 6;

        int idleFrames = 0;

        SafetyHookInline viewport;

        void __cdecl Viewport(int width, int height)
        {
            Camera::SetMenu((width & 0xFFFF) == MenuWidth);
            idleFrames = 0;
            viewport.ccall<void>(width, height);
        }

        bool Install()
        {
            auto site = Code::FindOne("Viewport", "55 8B EC A1 ?? ?? ?? ?? DB 05 ?? ?? ?? ?? 83 EC 08 85 C0 79 06 D8 05 ?? ?? ?? ?? 0F B7 4D 08");
            if (!site) return false;
            viewport = safetyhook::create_inline(site, &Viewport);
            return bool(viewport);
        }
    }

    namespace Interface
    {
        SafetyHookInline ortho;
        std::vector<uintptr_t> sites;

        void __cdecl Ortho(float* m, float top, float bottom, float left, float right, float zNear, float zFar)
        {
            const float stretch = Screen::Stretch();
            if (stretch != 1.0f && std::find(sites.begin(), sites.end(), reinterpret_cast<uintptr_t>(_ReturnAddress())) != sites.end()) {
                if (stretch > 1.0f) {
                    const float middle = (left + right) / 2.0f;
                    left = middle + (left - middle) * stretch;
                    right = middle + (right - middle) * stretch;
                } else if (!Layout::menu) {
                    const float middle = (top + bottom) / 2.0f;
                    top = middle + (top - middle) / stretch;
                    bottom = middle + (bottom - middle) / stretch;
                }
            }
            ortho.ccall<void>(m, top, bottom, left, right, zNear, zFar);
        }

        bool Install()
        {
            const char* patterns[] = {
                "E8 ?? ?? ?? ?? 8D 4D ?? 6A ?? 51 E8 ?? ?? ?? ?? 8D 55 ?? 52 E8 ?? ?? ?? ?? 8D 45 ?? 6A ?? 50 E8 ?? ?? ?? ?? 6A ?? E8 ?? ?? ?? ?? 8B 4D",
                "E8 ?? ?? ?? ?? 8D 4D ?? 6A ?? 51 E8 ?? ?? ?? ?? 8D 55 ?? 52 8D 45 ?? 50 8D 4D ?? 51 56 E8 ?? ?? ?? ?? 8B 4D ?? 83 C4",
                "E8 ?? ?? ?? ?? 8D 4D ?? 6A ?? 51 E8 ?? ?? ?? ?? 8D 95 ?? ?? ?? ?? 52",
                "E8 ?? ?? ?? ?? 8D 4D ?? 6A ?? 51 E8 ?? ?? ?? ?? 8D 55 ?? 52 8D 45 ?? 50 8D 4D ?? 51 56 E8 ?? ?? ?? ?? 8B 4D ?? 33 CD",
                "E8 ?? ?? ?? ?? 8D 45 ?? 6A 01 50 E8 ?? ?? ?? ?? 8D 4D ?? 51 8D 55 ?? 52 8D 45 ?? 50 56 E8 ?? ?? ?? ?? 8B 4D ?? 33 CD",
            };
            std::uint8_t* target = nullptr;
            std::vector<std::uint8_t*> callsToOtherMods;
            for (auto pattern : patterns)
                for (auto site : Code::FindAll(pattern)) {
                    sites.push_back(reinterpret_cast<uintptr_t>(site + 5));
                    auto t = Code::CallTarget(site);
                    if (!Code::InGame(t)) { callsToOtherMods.push_back(site); continue; }
                    if (target && t != target) { spdlog::error("Interface ortho: callers disagree"); return false; }
                    target = t;
                }
            if (!target) { spdlog::error("Interface ortho not found"); return false; }
            for (auto call : callsToOtherMods) Code::SetCallTarget(call, target);
            spdlog::info("Interface ortho: exe+{:x}, {} callers, {} taken back from another mod", target - Code::Base(), sites.size(), callsToOtherMods.size());
            ortho = safetyhook::create_inline(target, &Ortho);
            return bool(ortho);
        }
    }

    namespace Display
    {
        constexpr UINT GameRefreshRate = 60;

        using ModeCountFn = UINT(__stdcall*)(IDirect3D9*, UINT, D3DFORMAT);
        using EnumModesFn = HRESULT(__stdcall*)(IDirect3D9*, UINT, D3DFORMAT, UINT, D3DDISPLAYMODE*);
        using CreateDeviceFn = HRESULT(__stdcall*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
        using PresentFn = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
        ModeCountFn modeCount;
        EnumModesFn enumModes;
        CreateDeviceFn createDevice;
        PresentFn present;
        SafetyHookInline create;

        void* PatchVtable(void** vtable, int index, void* hook)
        {
            DWORD old;
            if (!VirtualProtect(&vtable[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return nullptr;
            void* original = vtable[index];
            vtable[index] = hook;
            VirtualProtect(&vtable[index], sizeof(void*), old, &old);
            return original;
        }

        bool CustomResolution() { return settings.width > 0 && settings.height > 0; }

        UINT __stdcall ModeCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format)
        {
            UINT n = modeCount(d3d, adapter, format);
            return n ? n + 1 : n;
        }

        HRESULT __stdcall EnumModes(IDirect3D9* d3d, UINT adapter, D3DFORMAT format, UINT index, D3DDISPLAYMODE* mode)
        {
            UINT n = modeCount(d3d, adapter, format);
            if (!n || index != n) return enumModes(d3d, adapter, format, index, mode);
            HRESULT hr = enumModes(d3d, adapter, format, n - 1, mode);
            if (SUCCEEDED(hr)) { mode->Width = settings.width; mode->Height = settings.height; mode->RefreshRate = GameRefreshRate; }
            return hr;
        }

        void ClearBars(IDirect3DDevice9* device)
        {
            IDirect3DSurface9* backBuffer = nullptr;
            if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer))) return;
            D3DSURFACE_DESC desc{};
            backBuffer->GetDesc(&desc);
            const LONG width = LONG(desc.Width), height = LONG(desc.Height);
            const LONG boxWidth = (std::min)(width, LONG(height * WideAspect + 0.5f));
            const LONG boxHeight = (std::min)(height, LONG(width / WideAspect + 0.5f));
            if (boxWidth + 2 < width || boxHeight + 2 < height) {
                IDirect3DSurface9* target = nullptr;
                D3DVIEWPORT9 view{};
                device->GetRenderTarget(0, &target);
                device->GetViewport(&view);
                device->SetRenderTarget(0, backBuffer);
                const LONG side = (width - boxWidth) / 2, edge = (height - boxHeight) / 2;
                const D3DRECT bars[] = { { 0, 0, side, height }, { side + boxWidth, 0, width, height }, { 0, 0, width, edge }, { 0, edge + boxHeight, width, height } };
                device->Clear(2, boxWidth < width ? bars : bars + 2, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
                if (target) { device->SetRenderTarget(0, target); target->Release(); }
                device->SetViewport(&view);
            }
            backBuffer->Release();
        }

        HRESULT __stdcall Present(IDirect3DDevice9* device, const RECT* source, const RECT* dest, HWND window, const RGNDATA* dirty)
        {
            if (Camera::scenes) View::idleFrames = 0;
            Camera::scenes = 0;
            if (Layout::menu || ++View::idleFrames > View::OverlayFrames) ClearBars(device);
            return present(device, source, dest, window, dirty);
        }

        IDirect3D9* direct3d = nullptr;
        UINT deviceAdapter = 0;
        HWND borderlessWindow = nullptr;

        std::optional<UINT> RealRefreshRate(UINT width, UINT height, D3DFORMAT format, UINT wanted)
        {
            if (!direct3d || !modeCount) return std::nullopt;
            if (format == D3DFMT_A8R8G8B8 || format == D3DFMT_UNKNOWN) format = D3DFMT_X8R8G8B8;
            if (format == D3DFMT_A1R5G5B5) format = D3DFMT_X1R5G5B5;
            std::optional<UINT> best;
            const UINT n = modeCount(direct3d, deviceAdapter, format);
            for (UINT i = 0; i < n; ++i) {
                D3DDISPLAYMODE mode{};
                if (FAILED(enumModes(direct3d, deviceAdapter, format, i, &mode)) || mode.Width != width || mode.Height != height) continue;
                if (mode.RefreshRate == wanted) return wanted;
                if (!best || mode.RefreshRate > *best) best = mode.RefreshRate;
            }
            return best;
        }

        void MakeBorderless(HWND window, UINT width, UINT height)
        {
            MONITORINFO monitor{ sizeof(monitor) };
            if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &monitor)) return;
            const RECT& m = monitor.rcMonitor;
            const float fit = (std::min)({ 1.0f, float(m.right - m.left) / width, float(m.bottom - m.top) / height });
            const int w = int(width * fit + 0.5f), h = int(height * fit + 0.5f);
            SetWindowLongW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(window, HWND_TOP, m.left + (m.right - m.left - w) / 2, m.top + (m.bottom - m.top - h) / 2, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            spdlog::info("Borderless window {}x{}", w, h);
        }

        void FitFullScreen(D3DPRESENT_PARAMETERS* pp, HWND window)
        {
            borderlessWindow = nullptr;
            if (pp->Windowed || !CustomResolution()) return;
            if (auto rate = RealRefreshRate(pp->BackBufferWidth, pp->BackBufferHeight, pp->BackBufferFormat, pp->FullScreen_RefreshRateInHz)) {
                if (*rate != pp->FullScreen_RefreshRateInHz) spdlog::info("Full screen refresh rate {} -> {}", pp->FullScreen_RefreshRateInHz, *rate);
                pp->FullScreen_RefreshRateInHz = *rate;
                return;
            }
            spdlog::info("{}x{} is not a display mode: using a borderless window", pp->BackBufferWidth, pp->BackBufferHeight);
            pp->Windowed = TRUE;
            pp->FullScreen_RefreshRateInHz = 0;
            borderlessWindow = pp->hDeviceWindow ? pp->hDeviceWindow : window;
        }

        using ResetFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
        ResetFn reset;

        HRESULT __stdcall Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pp)
        {
            FitFullScreen(pp, nullptr);
            HRESULT hr = reset(device, pp);
            if (SUCCEEDED(hr) && borderlessWindow) MakeBorderless(borderlessWindow, pp->BackBufferWidth, pp->BackBufferHeight);
            return hr;
        }

        HRESULT __stdcall CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** device)
        {
            direct3d = d3d;
            deviceAdapter = adapter;
            FitFullScreen(pp, window);
            HRESULT hr = createDevice(d3d, adapter, type, window, flags, pp, device);
            spdlog::info("Device {}x{} windowed {} refresh {}: {:x}", pp->BackBufferWidth, pp->BackBufferHeight, pp->Windowed, pp->FullScreen_RefreshRateInHz, std::uint32_t(hr));
            if (SUCCEEDED(hr) && borderlessWindow) MakeBorderless(borderlessWindow, pp->BackBufferWidth, pp->BackBufferHeight);
            if (SUCCEEDED(hr) && !present) {
                auto vtable = *reinterpret_cast<void***>(*device);
                present = reinterpret_cast<PresentFn>(PatchVtable(vtable, 17, &Present));
                reset = reinterpret_cast<ResetFn>(PatchVtable(vtable, 16, &Reset));
            }
            return hr;
        }

        IDirect3D9* __stdcall Create9(UINT version)
        {
            auto d3d = create.stdcall<IDirect3D9*>(version);
            if (d3d && !createDevice) {
                auto vtable = *reinterpret_cast<void***>(d3d);
                if (CustomResolution()) {
                    modeCount = reinterpret_cast<ModeCountFn>(PatchVtable(vtable, 6, &ModeCount));
                    enumModes = reinterpret_cast<EnumModesFn>(PatchVtable(vtable, 7, &EnumModes));
                }
                createDevice = reinterpret_cast<CreateDeviceFn>(PatchVtable(vtable, 16, &CreateDevice));
            }
            return d3d;
        }

        std::filesystem::path ConfigPath()
        {
            char documents[MAX_PATH]{};
            if (FAILED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, 0, documents))) return {};
            return std::filesystem::path(documents) / "My Games" / "Capcom" / "RE4" / "config.ini";
        }

        void WriteGameConfig()
        {
            if (!CustomResolution()) return;
            auto path = ConfigPath();
            std::ifstream in(path, std::ios::binary);
            if (!in) { spdlog::info("Game config not created yet"); return; }
            std::string text((std::istreambuf_iterator<char>(in)), {});
            in.close();
            std::smatch m;
            static const std::regex line(R"((^|\n)resolution (\d+) (\d+) (\d+))");
            if (!std::regex_search(text, m, line)) return;
            if (std::stoi(m[2]) == settings.width && std::stoi(m[3]) == settings.height) return;
            const std::string updated = m.prefix().str() + m[1].str() + "resolution " + std::to_string(settings.width) + " " + std::to_string(settings.height) + " " + m[4].str() + m.suffix().str();
            std::ofstream(path, std::ios::binary) << updated;
            spdlog::info("Game resolution {}x{} -> {}x{}", m[2].str(), m[3].str(), settings.width, settings.height);
        }

        void Install()
        {
            WriteGameConfig();
            if (auto f = GetProcAddress(LoadLibraryW(L"d3d9.dll"), "Direct3DCreate9"))
                create = safetyhook::create_inline(f, &Create9);
            if (!create) spdlog::error("Direct3DCreate9 not hooked");
        }
    }

    void EnableDpiAwareness()
    {
        using SetContext = BOOL(WINAPI*)(HANDLE);
        auto setContext = reinterpret_cast<SetContext>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
        if (!(setContext && setContext(reinterpret_cast<HANDLE>(-4))) && !SetProcessDPIAware()) spdlog::warn("DPI awareness not set");
    }

    bool InstallAspectRatio()
    {
        if (!Screen::Find()) return false;
        const double* widthScale = Layout::Find();
        if (!widthScale) return false;
        const float* cameraAspect = Camera::InstallSetter();
        if (!cameraAspect || !Camera::InstallProjections(cameraAspect) || !View::Install()) return false;
        if (!Layout::Redirect(widthScale, cameraAspect)) return false;
        if (!Interface::Install()) spdlog::warn("Interface centring not available");
        if (!Hud::Install()) spdlog::warn("HUD size compensation for FOV not available");
        return true;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        OpenLog();
        spdlog::info("Resident Evil 4 (2005) AR Fix {}", sFixVersion);
        EnableDpiAwareness();
        ReadSettings();
        Display::Install();
        if (InstallAspectRatio())
            spdlog::info("Aspect ratio fix active");
        else
            spdlog::error("Aspect ratio fix disabled: unsupported game version");
    }
    return TRUE;
}
