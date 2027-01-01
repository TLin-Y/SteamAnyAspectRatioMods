#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#if !defined(_M_IX86)
#error Resident Evil 0 is a 32-bit game. Compile this project as x86.
#endif

namespace
{
    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixPath;

    struct Settings
    {
        int width = 0;
        int height = 0;
        bool keepsGameSize = false;
        bool borderless = true;
        bool centerUI = true;
    } settings;

    float ScreenAspect() { return float(settings.width) / float(settings.height); }

    bool ScreenBetween4By3And16By9()
    {
        return ScreenAspect() >= 4.0f / 3.0f - 0.01f && ScreenAspect() < 16.0f / 9.0f - 0.01f;
    }

    bool ScreenWiderThan16By9() { return ScreenAspect() > 16.0f / 9.0f + 0.01f; }

    void Log()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        FixPath = std::filesystem::path(path).remove_filename();
        try {
            auto logger = spdlog::basic_logger_mt("RE0", (FixPath / "ResidentEvil0_ARFix.log").string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
    }

    void Config()
    {
        std::ifstream file(FixPath / "ResidentEvil0_ARFix.ini");
        if (!file) spdlog::warn("INI not found, using defaults");
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        inipp::get_value(ini.sections["Resolution"], "Borderless", settings.borderless);
        inipp::get_value(ini.sections["Display"], "CenterUI", settings.centerUI);
        constexpr int useGameSize = 1;
        settings.keepsGameSize = settings.width == useGameSize;
        if (settings.keepsGameSize) settings.borderless = false;
        if (settings.width < 640 || settings.height < 480) {
            settings.width = GetSystemMetrics(SM_CXSCREEN);
            settings.height = GetSystemMetrics(SM_CYSCREEN);
        }
        spdlog::info("Resolution {}x{}{} borderless {}, CenterUI {}", settings.width, settings.height,
            settings.keepsGameSize ? " (until the game's own is known)" : "", settings.borderless, settings.centerUI);
    }

    void* PatchVtable(void** vt, int index, void* hook)
    {
        DWORD old;
        if (!VirtualProtect(&vt[index], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return nullptr;
        void* original = vt[index];
        vt[index] = hook;
        VirtualProtect(&vt[index], sizeof(void*), old, &old);
        return original;
    }

    void AdoptGameSize(int width, int height)
    {
        if (!settings.keepsGameSize || width <= 0 || height <= 0 || (width == settings.width && height == settings.height)) return;
        settings.width = width;
        settings.height = height;
        spdlog::info("Game resolution {}x{}", width, height);
    }

    SafetyHookInline profileHook;
    DWORD WINAPI GetProfileString(LPCSTR section, LPCSTR key, LPCSTR fallback, LPSTR out, DWORD size, LPCSTR file)
    {
        DWORD n = profileHook.stdcall<DWORD>(section, key, fallback, out, size, file);
        if (!section || !key || !out || !size || _stricmp(section, "DISPLAY") != 0) return n;
        if (settings.keepsGameSize) {
            char saved[32]{};
            int width = 0, height = 0;
            profileHook.stdcall<DWORD>(section, "Resolution", "", saved, DWORD(sizeof(saved)), file);
            if (sscanf_s(saved, "%dx%d", &width, &height) == 2) AdoptGameSize(width, height);
        }
        std::string value;
        if (_stricmp(key, "Resolution") == 0 && !settings.keepsGameSize)
            value = std::to_string(settings.width) + "x" + std::to_string(settings.height);
        else if (_stricmp(key, "Aspect") == 0 && ScreenBetween4By3And16By9())
            value = settings.centerUI ? "16:9" : "DEFAULT";
        else if (_stricmp(key, "Aspect") == 0 && ScreenWiderThan16By9() && settings.centerUI)
            value = "16:9";
        else if (_stricmp(key, "FullScreen") == 0 && settings.borderless)
            value = "OFF";
        else
            return n;
        if (value != std::string(out, n)) spdlog::info("{} {} -> {}", key, std::string(out, n), value);
        strncpy_s(out, size, value.c_str(), _TRUNCATE);
        return DWORD(strlen(out));
    }

    using ModeCountFn = UINT(__stdcall*)(IDirect3D9*, UINT, D3DFORMAT);
    using EnumModesFn = HRESULT(__stdcall*)(IDirect3D9*, UINT, D3DFORMAT, UINT, D3DDISPLAYMODE*);
    ModeCountFn origModeCount;
    EnumModesFn origEnumModes;

    UINT __stdcall ModeCount(IDirect3D9* d3d, UINT adapter, D3DFORMAT format)
    {
        UINT n = origModeCount(d3d, adapter, format);
        return n ? n + 1 : n;
    }

    HRESULT __stdcall EnumModes(IDirect3D9* d3d, UINT adapter, D3DFORMAT format, UINT index, D3DDISPLAYMODE* mode)
    {
        UINT n = origModeCount(d3d, adapter, format);
        if (!n || index != n) return origEnumModes(d3d, adapter, format, index, mode);
        HRESULT hr = origEnumModes(d3d, adapter, format, n - 1, mode);
        if (SUCCEEDED(hr)) { mode->Width = settings.width; mode->Height = settings.height; }
        return hr;
    }

    struct QuadVertex { float x, y, u, v, u2, v2; };

    IDirect3DTexture9* fullScreenTexture = nullptr;
    IDirect3DSurface9* fullScreenSurface = nullptr;
    IDirect3DSurface9* gameFrame = nullptr;

    void ReleaseFullScreen()
    {
        if (fullScreenSurface) { fullScreenSurface->Release(); fullScreenSurface = nullptr; }
        if (fullScreenTexture) { fullScreenTexture->Release(); fullScreenTexture = nullptr; }
        gameFrame = nullptr;
    }

    void DrawFullScreen(IDirect3DDevice9* device, const QuadVertex* quad)
    {
        if (!fullScreenSurface) {
            if (FAILED(device->CreateTexture(settings.width, settings.height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &fullScreenTexture, nullptr))) return;
            if (FAILED(fullScreenTexture->GetSurfaceLevel(0, &fullScreenSurface))) { ReleaseFullScreen(); return; }
        }
        IDirect3DSurface9* target = nullptr;
        IDirect3DSurface9* depth = nullptr;
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT offset = 0, stride = 0;
        D3DVIEWPORT9 view{};
        RECT scissorRect{};
        DWORD z = 0, scissor = 0;
        device->GetRenderTarget(0, &target);
        device->GetDepthStencilSurface(&depth);
        device->GetStreamSource(0, &vb, &offset, &stride);
        device->GetViewport(&view);
        device->GetScissorRect(&scissorRect);
        device->GetRenderState(D3DRS_ZENABLE, &z);
        device->GetRenderState(D3DRS_SCISSORTESTENABLE, &scissor);

        D3DVIEWPORT9 full{ 0, 0, DWORD(settings.width), DWORD(settings.height), view.MinZ, view.MaxZ };
        device->SetRenderTarget(0, fullScreenSurface);
        device->SetDepthStencilSurface(nullptr);
        device->SetViewport(&full);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(QuadVertex));

        device->SetRenderTarget(0, target);
        device->SetDepthStencilSurface(depth);
        device->SetViewport(&view);
        device->SetScissorRect(&scissorRect);
        device->SetRenderState(D3DRS_ZENABLE, z);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, scissor);
        device->SetStreamSource(0, vb, offset, stride);
        if (target) target->Release();
        if (depth) depth->Release();
        if (vb) vb->Release();
    }

    IDirect3DSurface9* RenderTarget(IDirect3DDevice9* device, D3DSURFACE_DESC* desc = nullptr)
    {
        IDirect3DSurface9* target = nullptr;
        if (FAILED(device->GetRenderTarget(0, &target)) || !target) return nullptr;
        if (desc) target->GetDesc(desc);
        target->Release();
        return target;
    }

    D3DSURFACE_DESC TextureSize(IDirect3DDevice9* device)
    {
        D3DSURFACE_DESC tex{};
        IDirect3DBaseTexture9* base = nullptr;
        if (SUCCEEDED(device->GetTexture(0, &base)) && base) {
            if (base->GetType() == D3DRTYPE_TEXTURE) static_cast<IDirect3DTexture9*>(base)->GetLevelDesc(0, &tex);
            base->Release();
        }
        return tex;
    }

    struct ViewportUse { IDirect3DSurface9* target; UINT bottom; };
    ViewportUse viewportUses[128];
    int viewportCount = 0;

    using SetViewportFn = HRESULT(__stdcall*)(IDirect3DDevice9*, const D3DVIEWPORT9*);
    SetViewportFn origSetViewport;
    HRESULT __stdcall SetViewport(IDirect3DDevice9* device, const D3DVIEWPORT9* view)
    {
        IDirect3DSurface9* target = RenderTarget(device);
        if (target && view) {
            int i = 0;
            while (i < viewportCount && viewportUses[i].target != target) ++i;
            if (i == viewportCount && viewportCount < 128) viewportUses[viewportCount++] = { target, 0 };
            if (i < viewportCount) viewportUses[i].bottom = std::max<UINT>(viewportUses[i].bottom, view->Y + view->Height);
        }
        return origSetViewport(device, view);
    }

    float RenderedRows(IDirect3DDevice9* device, float unknown)
    {
        float rows = unknown;
        IDirect3DBaseTexture9* base = nullptr;
        IDirect3DSurface9* surface = nullptr;
        if (SUCCEEDED(device->GetTexture(0, &base)) && base) {
            if (base->GetType() == D3DRTYPE_TEXTURE) static_cast<IDirect3DTexture9*>(base)->GetSurfaceLevel(0, &surface);
            base->Release();
        }
        for (int i = 0; i < viewportCount; ++i)
            if (viewportUses[i].target == surface) rows = float(viewportUses[i].bottom);
        if (surface) surface->Release();
        return rows;
    }

    template <typename F>
    bool EditQuad(IDirect3DDevice9* device, UINT start, F edit)
    {
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT offset = 0, stride = 0;
        if (FAILED(device->GetStreamSource(0, &vb, &offset, &stride)) || !vb) return false;
        bool done = false;
        D3DVERTEXBUFFER_DESC desc{};
        vb->GetDesc(&desc);
        UINT at = offset + start * stride;
        if (stride == sizeof(QuadVertex) && at + 4 * stride <= desc.Size) {
            void* data = nullptr;
            if (SUCCEEDED(vb->Lock(at, 4 * stride, &data, (desc.Usage & D3DUSAGE_DYNAMIC) ? D3DLOCK_NOOVERWRITE : 0))) {
                done = edit(static_cast<QuadVertex*>(data));
                vb->Unlock();
            }
        }
        vb->Release();
        return done;
    }

    bool IsFullScreenQuad(const QuadVertex* q)
    {
        for (int i = 0; i < 4; ++i)
            if (std::fabs(std::fabs(q[i].x) - 1.0f) > 1e-3f || std::fabs(std::fabs(q[i].y) - 1.0f) > 1e-3f) return false;
        return true;
    }

    enum class Scene { None, Fitted, LargerThanGameFrame };

    Scene ShowTallerScene(IDirect3DDevice9* device, UINT start, QuadVertex* wholeScene)
    {
        Scene scene = Scene::None;
        D3DSURFACE_DESC tex = TextureSize(device), target{};
        RenderTarget(device, &target);
        if (!tex.Height || !target.Height) return scene;
        EditQuad(device, start, [&](QuadVertex* q) {
            if (!IsFullScreenQuad(q)) return false;
            float v0 = q[0].v, v1 = q[0].v, u0 = q[0].u, u1 = q[0].u;
            for (int i = 1; i < 4; ++i) {
                u0 = std::min(u0, q[i].u); u1 = std::max(u1, q[i].u);
                v0 = std::min(v0, q[i].v); v1 = std::max(v1, q[i].v);
            }
            float bandW = (u1 - u0) * tex.Width, bandH = (v1 - v0) * tex.Height, full = bandW * 3.0f / 4.0f;
            if (bandH <= 0.0f || std::fabs(bandW / bandH - 16.0f / 9.0f) > 0.01f || full > tex.Height) return false;
            full = std::min(full, RenderedRows(device, full));
            if (full < bandH + 0.5f) return false;
            float sceneH = std::min(full, bandW / std::max(ScreenAspect(), 4.0f / 3.0f));
            float sceneTop = full > bandH ? v0 * tex.Height * (full - sceneH) / (full - bandH) : 0.0f;
            float partH = std::min(sceneH, bandW * target.Height / target.Width);
            float partTop = sceneTop + (sceneH - partH) / 2.0f;
            auto map = [&](QuadVertex* out, float top, float height) {
                for (int i = 0; i < 4; ++i) {
                    float t = (q[i].v - v0) / (v1 - v0);
                    float v = (top + t * height) / tex.Height;
                    if (out[i].v2 == out[i].v) out[i].v2 = v;
                    out[i].v = v;
                }
            };
            scene = Scene::Fitted;
            if (partH < sceneH - 0.5f) {
                std::memcpy(wholeScene, q, 4 * sizeof(QuadVertex));
                map(wholeScene, sceneTop, sceneH);
                scene = Scene::LargerThanGameFrame;
            }
            map(q, partTop, partH);
            return true;
        });
        return scene;
    }

    bool FullScreenOverlay(IDirect3DDevice9* device, UINT start, QuadVertex* quad)
    {
        float pos[4]{};
        if (FAILED(device->GetVertexShaderConstantF(4, pos, 1)) || pos[0] <= 0.0f || pos[1] <= 0.0f) return false;
        if (std::fabs(pos[0] / pos[1] - 16.0f / 9.0f) > 0.01f) return false;
        return EditQuad(device, start, [&](QuadVertex* q) {
            for (int i = 0; i < 4; ++i)
                if (std::fabs(std::fabs(q[i].x) - pos[0]) > 0.5f || std::fabs(std::fabs(q[i].y) - pos[1]) > 0.5f) return false;
            std::memcpy(quad, q, 4 * sizeof(QuadVertex));
            return true;
        });
    }

    struct ScreenVertex { float x, y, u, v; };

    bool ShowFullScreenThroughGameCopy(IDirect3DDevice9* device, UINT start)
    {
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT offset = 0, stride = 0;
        if (!fullScreenTexture || FAILED(device->GetStreamSource(0, &vb, &offset, &stride)) || !vb) return false;
        ScreenVertex quad[4];
        bool read = false;
        D3DVERTEXBUFFER_DESC desc{};
        vb->GetDesc(&desc);
        UINT at = offset + start * stride;
        void* data = nullptr;
        if (stride == sizeof(ScreenVertex) && at + 4 * stride <= desc.Size && SUCCEEDED(vb->Lock(at, 4 * stride, &data, D3DLOCK_READONLY))) {
            std::memcpy(quad, data, sizeof(quad));
            vb->Unlock();
            read = true;
        }
        if (read) {
            for (ScreenVertex& vertex : quad) {
                vertex.u = vertex.x > 0.0f ? 1.0f : 0.0f;
                vertex.v = vertex.y > 0.0f ? 0.0f : 1.0f;
                vertex.y = vertex.y > 0.0f ? 1.0f : -1.0f;
            }
            IDirect3DBaseTexture9* gameCopy = nullptr;
            device->GetTexture(0, &gameCopy);
            device->SetTexture(0, fullScreenTexture);
            device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(ScreenVertex));
            device->SetTexture(0, gameCopy);
            if (gameCopy) gameCopy->Release();
            device->SetStreamSource(0, vb, offset, stride);
        }
        vb->Release();
        return read;
    }

    using DrawFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
    DrawFn origDraw;
    HRESULT __stdcall Draw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT start, UINT count)
    {
        if (type != D3DPT_TRIANGLESTRIP || count != 2) return origDraw(device, type, start, count);
        QuadVertex quad[4];
        if (Scene scene = ShowTallerScene(device, start, quad); scene != Scene::None) {
            HRESULT hr = origDraw(device, type, start, count);
            gameFrame = nullptr;
            if (scene == Scene::LargerThanGameFrame) {
                DrawFullScreen(device, quad);
                gameFrame = RenderTarget(device);
            }
            return hr;
        }
        D3DSURFACE_DESC desc{};
        IDirect3DSurface9* target = RenderTarget(device, &desc);
        bool screen = int(desc.Width) == settings.width && int(desc.Height) == settings.height;
        if (screen) viewportCount = 0;
        if (!gameFrame) return origDraw(device, type, start, count);
        if (target == gameFrame) {
            bool overlay = FullScreenOverlay(device, start, quad);
            HRESULT hr = origDraw(device, type, start, count);
            if (overlay) DrawFullScreen(device, quad);
            return hr;
        }
        if (screen) {
            if (fullScreenSurface && !ShowFullScreenThroughGameCopy(device, start))
                device->StretchRect(fullScreenSurface, nullptr, target, nullptr, D3DTEXF_NONE);
            gameFrame = nullptr;
        }
        return origDraw(device, type, start, count);
    }

    using ResetFn = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
    ResetFn origReset;
    HRESULT __stdcall Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pp)
    {
        ReleaseFullScreen();
        viewportCount = 0;
        AdoptGameSize(int(pp->BackBufferWidth), int(pp->BackBufferHeight));
        return origReset(device, pp);
    }

    using CreateDeviceFn = HRESULT(__stdcall*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
    CreateDeviceFn origCreateDevice;
    HRESULT __stdcall CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** device)
    {
        HRESULT hr = origCreateDevice(d3d, adapter, type, window, flags, pp, device);
        AdoptGameSize(int(pp->BackBufferWidth), int(pp->BackBufferHeight));
        spdlog::info("Device {}x{} windowed {} hr {:X}", pp->BackBufferWidth, pp->BackBufferHeight, pp->Windowed, std::uint32_t(hr));
        if (SUCCEEDED(hr) && !origDraw && ScreenBetween4By3And16By9()) {
            auto vt = *reinterpret_cast<void***>(*device);
            origDraw = reinterpret_cast<DrawFn>(PatchVtable(vt, 81, &Draw));
            origReset = reinterpret_cast<ResetFn>(PatchVtable(vt, 16, &Reset));
            origSetViewport = reinterpret_cast<SetViewportFn>(PatchVtable(vt, 47, &SetViewport));        }
        return hr;
    }

    bool Write(std::uint8_t* address, const void* data, size_t size)
    {
        DWORD old;
        if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &old)) return false;
        std::memcpy(address, data, size);
        VirtualProtect(address, size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), address, size);
        return true;
    }

    void AllowAnyScreenMode()
    {
        constexpr int any = -1;
        constexpr int modeFilter[] = { 0xF6, 0xC2, 0x07, 0x0F, 0x85, any, any, any, any, 0x81, 0xFA, 0x80, 0x02, 0x00, 0x00, 0x72, any,
            0x8B, 0x44, 0x24, any, 0x3D, 0xE0, 0x01, 0x00, 0x00, 0x72, any, 0x81, 0xFA, 0x00, 0x10, 0x00, 0x00, 0x77, any, 0x3D, 0x70, 0x08, 0x00, 0x00, 0x77 };
        constexpr size_t widthMultipleOffset = 2, maxWidthOffset = 30, maxHeightOffset = 37;
        auto* base = reinterpret_cast<std::uint8_t*>(exeModule);
        auto* headers = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
        auto* text = base + IMAGE_FIRST_SECTION(headers)->VirtualAddress;
        auto* end = text + IMAGE_FIRST_SECTION(headers)->Misc.VirtualSize;
        auto* filter = std::search(text, end, std::begin(modeFilter), std::end(modeFilter), [](std::uint8_t byte, int wanted) { return wanted < 0 || byte == wanted; });
        const std::uint8_t anyWidth = 0;
        const std::uint32_t maxSize = 16384;
        if (filter == end || !Write(filter + widthMultipleOffset, &anyWidth, sizeof(anyWidth)) || !Write(filter + maxWidthOffset, &maxSize, sizeof(maxSize))
            || !Write(filter + maxHeightOffset, &maxSize, sizeof(maxSize))) spdlog::error("Screen mode limits not found, sizes above 4096x2160 fall back to 1280x720");
        else spdlog::info("Screen mode limits lifted");
    }

    SafetyHookInline createHook;
    IDirect3D9* __stdcall Create9(UINT version)
    {
        auto d3d = createHook.stdcall<IDirect3D9*>(version);
        if (d3d && !origModeCount) {
            AllowAnyScreenMode();
            auto vt = *reinterpret_cast<void***>(d3d);
            origModeCount = reinterpret_cast<ModeCountFn>(PatchVtable(vt, 6, &ModeCount));
            origEnumModes = reinterpret_cast<EnumModesFn>(PatchVtable(vt, 7, &EnumModes));
            origCreateDevice = reinterpret_cast<CreateDeviceFn>(PatchVtable(vt, 16, &CreateDevice));
        }
        return d3d;
    }

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        RECT client{};
        if (process == GetCurrentProcessId() && IsWindowVisible(window) && !GetWindow(window, GW_OWNER) && !IsIconic(window)
            && GetClientRect(window, &client) && client.right >= 320 && client.bottom >= 200) {
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }
        return TRUE;
    }

    DWORD WINAPI BorderlessWindow(void*)
    {
        for (;; Sleep(250)) {
            HWND window = nullptr;
            EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
            if (!window) continue;
            LONG style = GetWindowLongW(window, GWL_STYLE);
            if (style & WS_MAXIMIZE) continue;
            MONITORINFO monitor{ sizeof(monitor) };
            if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) continue;
            const RECT& m = monitor.rcMonitor;
            int w = settings.width, h = settings.height;
            const float fit = (std::min)({ 1.0f, float(m.right - m.left) / w, float(m.bottom - m.top) / h });
            if (fit < 1.0f) {
                w = (std::max)(1, int(std::lround(w * fit)));
                h = (std::max)(1, int(std::lround(h * fit)));
            }
            int x = m.left + (m.right - m.left - w) / 2, y = m.top + (m.bottom - m.top - h) / 2;
            LONG desired = (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP;
            RECT current{};
            GetWindowRect(window, &current);
            if (style == desired && current.left == x && current.top == y && current.right - x == w && current.bottom - y == h) continue;
            if (style != desired) SetWindowLongW(window, GWL_STYLE, desired);
            SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            spdlog::info("Borderless window {}x{}", w, h);
        }
    }

    void CreateWithoutFrame(DWORD& style, int& width, int& height, HWND parent)
    {
        if (parent || (style & WS_CAPTION) != WS_CAPTION || width < 320 || height < 200) return;
        style = (style & ~DWORD(WS_OVERLAPPEDWINDOW)) | WS_POPUP;
        width = settings.width;
        height = settings.height;
        spdlog::info("Window created without a frame, {}x{}", width, height);
    }

    SafetyHookInline createWindowAHook;
    HWND WINAPI CreateWindowA_(DWORD exStyle, LPCSTR type, LPCSTR title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
    {
        CreateWithoutFrame(style, width, height, parent);
        return createWindowAHook.stdcall<HWND>(exStyle, type, title, style, x, y, width, height, parent, menu, instance, param);
    }

    SafetyHookInline createWindowWHook;
    HWND WINAPI CreateWindowW_(DWORD exStyle, LPCWSTR type, LPCWSTR title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
    {
        CreateWithoutFrame(style, width, height, parent);
        return createWindowWHook.stdcall<HWND>(exStyle, type, title, style, x, y, width, height, parent, menu, instance, param);
    }

    void EnableDpiAwareness()
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        using SetContext = BOOL(WINAPI*)(HANDLE);
        auto setContext = user32 ? reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (!(setContext && setContext(reinterpret_cast<HANDLE>(-4))) && !SetProcessDPIAware()) spdlog::warn("DPI awareness not set");
    }

    void Install()
    {
        if (auto f = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetPrivateProfileStringA"))
            profileHook = safetyhook::create_inline(f, &GetProfileString);
        if (!profileHook) spdlog::error("GetPrivateProfileStringA not hooked");
        if (auto f = GetProcAddress(LoadLibraryW(L"d3d9.dll"), "Direct3DCreate9"))
            createHook = safetyhook::create_inline(f, &Create9);
        if (!createHook) spdlog::error("Direct3DCreate9 not hooked");
        if (settings.borderless) {
            createWindowAHook = safetyhook::create_inline(&CreateWindowExA, &CreateWindowA_);
            createWindowWHook = safetyhook::create_inline(&CreateWindowExW, &CreateWindowW_);
            if (!createWindowAHook || !createWindowWHook) spdlog::error("CreateWindowEx not hooked");
            if (HANDLE t = CreateThread(nullptr, 0, BorderlessWindow, nullptr, 0, nullptr)) CloseHandle(t);
        }
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        Log();
        spdlog::info("Resident Evil 0 AR Fix {}", sFixVersion);
        EnableDpiAwareness();
        Config();
        Install();
    }
    return TRUE;
}
