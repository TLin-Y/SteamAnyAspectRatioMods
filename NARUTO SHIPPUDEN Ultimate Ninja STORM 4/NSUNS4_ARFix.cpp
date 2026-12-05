#include "stdafx.h"
#include "version.h"

#include <atomic>
#include <cmath>
#include <optional>
#include <d3d11.h>
#include <dxgi.h>
#include <sstream>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float kWide = 16.0f / 9.0f;
    constexpr const wchar_t* kGameExe = L"NSUNS4.exe";
    constexpr const char* kIniName = "NSUNS4_ARFix.ini";
    constexpr DWORD kReloadMs = 500;

    std::uint8_t* exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    std::filesystem::path gameDir;
    std::atomic<float> fovPercent{100.0f};
    int forcedWidth = 0;
    int forcedHeight = 0;

    PIMAGE_NT_HEADERS Headers()
    {
        return reinterpret_cast<PIMAGE_NT_HEADERS>(exe + reinterpret_cast<PIMAGE_DOS_HEADER>(exe)->e_lfanew);
    }

    std::vector<int> ParsePattern(const char* text)
    {
        std::vector<int> bytes;
        for (std::istringstream in(text); !in.eof();) {
            std::string token;
            in >> token;
            if (!token.empty()) bytes.push_back(token == "??" ? -1 : std::stoi(token, nullptr, 16));
        }
        return bytes;
    }

    std::vector<std::uint8_t*> FindCode(const char* text)
    {
        const auto pattern = ParsePattern(text);
        std::vector<std::uint8_t*> hits;
        auto section = IMAGE_FIRST_SECTION(Headers());
        for (WORD s = 0; s < Headers()->FileHeader.NumberOfSections; ++s, ++section) {
            if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            auto begin = exe + section->VirtualAddress;
            const std::size_t size = section->Misc.VirtualSize;
            for (std::size_t o = 0; o + pattern.size() <= size; ++o) {
                std::size_t i = 0;
                while (i < pattern.size() && (pattern[i] < 0 || begin[o + i] == pattern[i])) ++i;
                if (i == pattern.size()) hits.push_back(begin + o);
            }
        }
        return hits;
    }

    std::uint8_t* FindOne(const char* name, const char* pattern)
    {
        const auto hits = FindCode(pattern);
        if (hits.size() != 1) { spdlog::error("{}: {} matches", name, hits.size()); return nullptr; }
        return hits[0];
    }

    float RipFloat(std::uint8_t* disp)
    {
        return *reinterpret_cast<float*>(disp + 4 + *reinterpret_cast<std::int32_t*>(disp));
    }

    void Write(std::uint8_t* at, std::initializer_list<std::uint8_t> bytes)
    {
        DWORD old;
        VirtualProtect(at, bytes.size(), PAGE_EXECUTE_READWRITE, &old);
        std::copy(bytes.begin(), bytes.end(), at);
        VirtualProtect(at, bytes.size(), old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, bytes.size());
    }

    bool HookAt(const char* name, const char* pattern, std::size_t offset, safetyhook::MidHookFn fn, SafetyHookMid& out)
    {
        auto hit = FindOne(name, pattern);
        if (!hit) return false;
        auto created = safetyhook::MidHook::create(hit + offset, fn, safetyhook::MidHook::StartDisabled);
        if (!created || !created->enable()) return false;
        out = std::move(*created);
        return true;
    }

    template <typename Fn>
    bool Detour(void* target, Fn* detour, SafetyHookInline& out)
    {
        auto created = safetyhook::InlineHook::create(target, reinterpret_cast<void*>(detour), safetyhook::InlineHook::StartDisabled);
        if (!created) return false;
        out = std::move(*created);
        return bool(out.enable());
    }

    namespace RenderFit
    {
        constexpr const char* kPattern = "66 0F 6E C0 0F 5B C9 F3 0F 59 0D ?? ?? ?? ?? F3 0F 5E 0D ?? ?? ?? ?? 0F 5B C0 0F 2F C1 72";
        constexpr std::size_t kMul = 7;
        constexpr std::size_t kSites = 2;

        bool Apply()
        {
            const auto hits = FindCode(kPattern);
            if (hits.size() != kSites) { spdlog::error("Render fit: {} matches", hits.size()); return false; }
            for (auto hit : hits)
                if (RipFloat(hit + kMul + 4) != 16.0f || RipFloat(hit + kMul + 12) != 9.0f) { spdlog::error("Render fit: unexpected constants"); return false; }
            for (auto hit : hits)
                Write(hit + kMul, {0x0F, 0x5B, 0xC8, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F, 0x1F, 0x44, 0x00, 0x00});
            return true;
        }
    }

    namespace DisplayFit
    {
        constexpr const char* kPattern = "F3 0F 5E E1 FF CB 74 ?? FF CB 75 ?? F3 0F 10 05";
        constexpr std::size_t kBranch = 4;

        bool Apply()
        {
            auto hit = FindOne("Display fit", kPattern);
            if (!hit) return false;
            auto branch = hit + kBranch;
            auto end = branch + 8 + std::int8_t(branch[7]);
            const auto rel = end - (branch + 2);
            if (rel <= 0 || rel > 0x7F) { spdlog::error("Display fit: unexpected jump"); return false; }
            Write(branch, {0xEB, std::uint8_t(rel)});
            return true;
        }
    }

    namespace ScreenSettings
    {
        struct Settings { int width, height, windowed, flags, ssaa, aspectX, aspectY; };
        SafetyHookMid hook;

        void OnStore(SafetyHookContext& ctx)
        {
            auto& s = *reinterpret_cast<Settings*>(ctx.rcx);
            spdlog::info("Game settings {}x{} windowed {} aspect {}:{}", s.width, s.height, s.windowed, s.aspectX, s.aspectY);
            if (forcedWidth <= 0 || forcedHeight <= 0) return;
            s.width = s.aspectX = forcedWidth;
            s.height = s.aspectY = forcedHeight;
            spdlog::info("Forced {}x{}", forcedWidth, forcedHeight);
        }

        bool Init()
        {
            return HookAt("Screen settings", "0F 10 01 0F 11 05 ?? ?? ?? ?? 0F 10 49 10 0F 11 0D ?? ?? ?? ?? 0F 10 41 20 0F 11 05 ?? ?? ?? ?? 8B 41 30 89 05 ?? ?? ?? ?? C3", 0, OnStore, hook);
        }
    }

    namespace Fov
    {
        constexpr std::size_t kFovDegrees = 0x248;
        constexpr std::size_t kViewWidth = 0x26C;
        constexpr std::size_t kViewHeight = 0x270;
        constexpr std::size_t kFrustumStore = 13;
        constexpr std::size_t kProjectionScale = 22;
        constexpr double kMaxHalf = 1.5;
        constexpr double kDegrees = 3.14159265358979 / 180.0;
        SafetyHookMid frustumHook;
        SafetyHookMid projectionHook;

        double ViewAspect(std::uintptr_t camera)
        {
            const float w = *reinterpret_cast<float*>(camera + kViewWidth);
            const float h = *reinterpret_cast<float*>(camera + kViewHeight);
            return w > 0.0f && h > 0.0f ? w / h : kWide;
        }

        double WidenedTangent(double tangent, double aspect)
        {
            if (aspect > kWide) tangent *= aspect / kWide;
            const double half = std::clamp(std::atan(tangent) * fovPercent / 100.0, 0.005, kMaxHalf);
            return std::tan(half);
        }

        void OnFrustumTangent(SafetyHookContext& ctx)
        {
            ctx.xmm0.f32[0] = float(WidenedTangent(ctx.xmm0.f32[0], ViewAspect(ctx.rdi)));
        }

        void OnProjectionScale(SafetyHookContext& ctx)
        {
            const double fov = *reinterpret_cast<float*>(ctx.rbx + kFovDegrees);
            const double tangent = std::tan(fov * kDegrees * 0.5);
            if (!(tangent > 0.0)) return;
            ctx.xmm0.f32[0] = float(ctx.xmm0.f32[0] * WidenedTangent(tangent, ViewAspect(ctx.rbx)) / tangent);
        }

        bool Init()
        {
            return HookAt("Camera projection", "F3 0F 11 89 48 02 00 00 F3 44 0F 5C 81 5C 02 00 00 E8 ?? ?? ?? ?? 0F 28 DE 41 0F 28 C8 0F 28 D0 F3 0F 58 9B 70 02 00 00 F3 0F 58 8B 6C 02 00 00", kProjectionScale, OnProjectionScale, projectionHook)
                && HookAt("Camera frustum", "F3 0F 59 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? F3 0F 11 43 04 F3 0F 10 8F 70 02 00 00 F3 0F 5E 8F 6C 02 00 00 F3 0F 59 C8", kFrustumStore, OnFrustumTangent, frustumHook);
        }
    }

    namespace Hud
    {
        constexpr int kDrawIndexed = 12, kDraw = 13, kDrawIndexedInstanced = 20;
        constexpr UINT kScreenToUvOffset = 96;
        SafetyHookInline uiTask, drawIndexed, draw, drawIndexedInstanced;
        thread_local bool inUi = false;
        std::atomic<std::uint64_t> screen{0};

        struct Picture
        {
            float aspect;
            bool movie = false;
        };

        struct MovieTarget
        {
            ID3D11Texture2D* texture = nullptr;
            ID3D11RenderTargetView* view = nullptr;
            ID3D11Buffer* constants = nullptr;
            ID3D11Buffer* screenToUv = nullptr;
            D3D11_TEXTURE2D_DESC desc{};
            UINT constantsSize = 0;
        } movieTarget;

        void STDMETHODCALLTYPE RunUiTask(void* task)
        {
            inUi = true;
            uiTask.call<void>(task);
            inUi = false;
        }

        std::optional<D3D11_TEXTURE2D_DESC> Describe(ID3D11View* view)
        {
            if (!view) return std::nullopt;
            ID3D11Resource* resource = nullptr;
            view->GetResource(&resource);
            ID3D11Texture2D* texture = nullptr;
            std::optional<D3D11_TEXTURE2D_DESC> result;
            if (resource && SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) {
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                texture->Release();
                result = desc;
            }
            if (resource) resource->Release();
            return result;
        }

        std::optional<Picture> FullScreenPicture(ID3D11DeviceContext* context)
        {
            ID3D11ShaderResourceView* views[4]{};
            context->PSGetShaderResources(0, 4, views);
            const auto image = Describe(views[0]), luma = Describe(views[1]), blue = Describe(views[2]), red = Describe(views[3]);
            for (auto view : views) if (view) view->Release();
            if (!image && luma && blue && red && luma->Usage == D3D11_USAGE_DYNAMIC && luma->Height
                && blue->Width * 2 == luma->Width && blue->Height * 2 == luma->Height && red->Width == blue->Width && red->Height == blue->Height)
                return Picture{float(luma->Width) / float(luma->Height), true};
            if (image && image->BindFlags == D3D11_BIND_SHADER_RESOURCE && image->Width >= 1280 && image->Height
                && std::abs(float(image->Width) / float(image->Height) - kWide) < 0.01f)
                return Picture{kWide};
            return std::nullopt;
        }

        std::optional<D3D11_VIEWPORT> Box(ID3D11DeviceContext* context, float aspect)
        {
            UINT count = 1;
            D3D11_VIEWPORT full{};
            context->RSGetViewports(&count, &full);
            const auto size = screen.load();
            const float w = float(size >> 32), h = float(size & 0xFFFFFFFF);
            if (count != 1 || full.TopLeftX != 0.0f || full.TopLeftY != 0.0f || full.Width != w || full.Height != h) return std::nullopt;
            ID3D11RenderTargetView* view = nullptr;
            context->OMGetRenderTargets(1, &view, nullptr);
            const auto target = Describe(view);
            if (view) view->Release();
            if (!target || target->Width != UINT(w) || target->Height != UINT(h)) return std::nullopt;
            D3D11_VIEWPORT box = full;
            if (w / h > aspect) box.Width = h * aspect;
            else box.Height = w / aspect;
            box.TopLeftX = (w - box.Width) * 0.5f;
            box.TopLeftY = (h - box.Height) * 0.5f;
            return box;
        }

        template <typename Call>
        void InBox(ID3D11DeviceContext* context, const D3D11_VIEWPORT& box, Call call)
        {
            const D3D11_VIEWPORT full{0, 0, box.TopLeftX * 2 + box.Width, box.TopLeftY * 2 + box.Height, box.MinDepth, box.MaxDepth};
            context->RSSetViewports(1, &box);
            call();
            context->RSSetViewports(1, &full);
        }

        template <typename T>
        void Drop(T*& object)
        {
            if (object) object->Release();
            object = nullptr;
        }

        bool PrepareMovieTarget(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& screenDesc, UINT width, UINT height, UINT constantsSize)
        {
            auto& m = movieTarget;
            if (!m.texture || m.desc.Width != width || m.desc.Height != height || m.desc.Format != screenDesc.Format) {
                Drop(m.view);
                Drop(m.texture);
                D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, screenDesc.Format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &m.texture)) || FAILED(device->CreateRenderTargetView(m.texture, nullptr, &m.view))) {
                    Drop(m.texture);
                    return false;
                }
                m.desc = desc;
            }
            if (!m.constants || m.constantsSize != constantsSize) {
                Drop(m.constants);
                D3D11_BUFFER_DESC desc{constantsSize, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
                if (FAILED(device->CreateBuffer(&desc, nullptr, &m.constants))) return false;
                m.constantsSize = constantsSize;
            }
            if (!m.screenToUv) {
                D3D11_BUFFER_DESC desc{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
                if (FAILED(device->CreateBuffer(&desc, nullptr, &m.screenToUv))) return false;
            }
            return true;
        }

        bool DrawMovieInto(ID3D11DeviceContext* context, ID3D11RenderTargetView* screenView, const D3D11_VIEWPORT& box, UINT count, UINT start)
        {
            ID3D11Resource* screenResource = nullptr;
            screenView->GetResource(&screenResource);
            ID3D11Texture2D* screenTexture = nullptr;
            D3D11_TEXTURE2D_DESC screenDesc{};
            if (screenResource && SUCCEEDED(screenResource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&screenTexture))))
                screenTexture->GetDesc(&screenDesc);
            Drop(screenResource);
            ID3D11Buffer* gameConstants = nullptr;
            context->VSGetConstantBuffers(0, 1, &gameConstants);
            D3D11_BUFFER_DESC constantsDesc{};
            if (gameConstants) gameConstants->GetDesc(&constantsDesc);
            ID3D11Device* device = nullptr;
            context->GetDevice(&device);
            const UINT width = UINT(std::lround(box.Width)), height = UINT(std::lround(box.Height));
            const bool ready = screenTexture && device && screenDesc.SampleDesc.Count == 1 && constantsDesc.ByteWidth >= kScreenToUvOffset + 8 && width && height
                && PrepareMovieTarget(device, screenDesc, width, height, constantsDesc.ByteWidth);
            Drop(device);
            if (ready) {
                auto& m = movieTarget;
                const float screenToUv[4]{1.0f / float(width), 1.0f / float(height), 0, 0};
                const D3D11_BOX uvBytes{0, 0, 0, 8, 1, 1};
                context->UpdateSubresource(m.screenToUv, 0, nullptr, screenToUv, 0, 0);
                context->CopyResource(m.constants, gameConstants);
                context->CopySubresourceRegion(m.constants, 0, kScreenToUvOffset, 0, 0, m.screenToUv, 0, &uvBytes);
                ID3D11DepthStencilView* depth = nullptr;
                ID3D11RenderTargetView* saved = nullptr;
                context->OMGetRenderTargets(1, &saved, &depth);
                const D3D11_VIEWPORT whole{0, 0, float(width), float(height), box.MinDepth, box.MaxDepth};
                const D3D11_VIEWPORT full{0, 0, float(screenDesc.Width), float(screenDesc.Height), box.MinDepth, box.MaxDepth};
                context->OMSetRenderTargets(1, &m.view, nullptr);
                context->RSSetViewports(1, &whole);
                context->VSSetConstantBuffers(0, 1, &m.constants);
                draw.call<void>(context, count, start);
                context->VSSetConstantBuffers(0, 1, &gameConstants);
                context->OMSetRenderTargets(1, &saved, depth);
                context->RSSetViewports(1, &full);
                const float black[4]{0, 0, 0, 1};
                context->ClearRenderTargetView(screenView, black);
                context->CopySubresourceRegion(screenTexture, 0, (screenDesc.Width - width) / 2, (screenDesc.Height - height) / 2, 0, m.texture, 0, nullptr);
                Drop(saved);
                Drop(depth);
            }
            Drop(gameConstants);
            Drop(screenTexture);
            return ready;
        }

        void DrawMovie(ID3D11DeviceContext* context, const D3D11_VIEWPORT& box, UINT count, UINT start)
        {
            ID3D11RenderTargetView* screenView = nullptr;
            context->OMGetRenderTargets(1, &screenView, nullptr);
            if (!screenView || !DrawMovieInto(context, screenView, box, count, start)) draw.call<void>(context, count, start);
            Drop(screenView);
        }

        template <typename... Args>
        void Fitted(SafetyHookInline& hook, ID3D11DeviceContext* context, Args... args)
        {
            const auto box = inUi ? Box(context, kWide) : std::nullopt;
            if (!box) return hook.call<void>(context, args...);
            InBox(context, *box, [&] { hook.call<void>(context, args...); });
        }

        void STDMETHODCALLTYPE Draw(ID3D11DeviceContext* c, UINT n, UINT s)
        {
            if (inUi || n > 6) return Fitted(draw, c, n, s);
            const auto picture = FullScreenPicture(c);
            const auto box = picture ? Box(c, picture->aspect) : std::nullopt;
            if (!box) return draw.call<void>(c, n, s);
            if (picture->movie) return DrawMovie(c, *box, n, s);
            InBox(c, *box, [&] { draw.call<void>(c, n, s); });
        }

        void STDMETHODCALLTYPE DrawIndexed(ID3D11DeviceContext* c, UINT n, UINT s, INT b) { Fitted(drawIndexed, c, n, s, b); }
        void STDMETHODCALLTYPE DrawIndexedInstanced(ID3D11DeviceContext* c, UINT n, UINT i, UINT s, INT b, UINT si) { Fitted(drawIndexedInstanced, c, n, i, s, b, si); }

        void* Method(void* object, int slot) { return (*reinterpret_cast<void***>(object))[slot]; }

        void SetScreen(UINT w, UINT h)
        {
            screen = (std::uint64_t(w) << 32) | h;
        }

        void WatchContext(ID3D11DeviceContext* context)
        {
            if (drawIndexed) return;
            const bool hooked = Detour(Method(context, kDrawIndexed), &DrawIndexed, drawIndexed)
                && Detour(Method(context, kDraw), &Draw, draw)
                && Detour(Method(context, kDrawIndexedInstanced), &DrawIndexedInstanced, drawIndexedInstanced);
            spdlog::info("Draw hooks: {}", hooked);
        }

        bool Init()
        {
            auto hit = FindOne("UI task", "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 48 8B 01 48 8B F1 FF 50 08 48 8B 4E 40 E8 ?? ?? ?? ?? 85 C0 0F 84 ?? ?? ?? ?? 48 8B 4E 48 E8 ?? ?? ?? ?? 4C 8D BE 80 02 00 00");
            return hit && Detour(hit, &RunUiTask, uiTask);
        }
    }

    namespace Device
    {
        constexpr int kCreateSwapChain = 10, kResizeBuffers = 13;
        SafetyHookInline createDevice, createSwapChain, resizeBuffers;

        HRESULT STDMETHODCALLTYPE ResizeBuffers(IDXGISwapChain* chain, UINT count, UINT w, UINT h, DXGI_FORMAT format, UINT flags)
        {
            const HRESULT result = resizeBuffers.call<HRESULT>(chain, count, w, h, format, flags);
            DXGI_SWAP_CHAIN_DESC desc{};
            if (SUCCEEDED(result) && SUCCEEDED(chain->GetDesc(&desc))) Hud::SetScreen(desc.BufferDesc.Width, desc.BufferDesc.Height);
            return result;
        }

        HRESULT STDMETHODCALLTYPE CreateSwapChain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain)
        {
            const HRESULT result = createSwapChain.call<HRESULT>(factory, device, desc, chain);
            if (FAILED(result) || !chain || !*chain) return result;
            DXGI_SWAP_CHAIN_DESC actual{};
            if (SUCCEEDED((*chain)->GetDesc(&actual))) Hud::SetScreen(actual.BufferDesc.Width, actual.BufferDesc.Height);
            spdlog::info("Swap chain {}x{}", actual.BufferDesc.Width, actual.BufferDesc.Height);
            if (!resizeBuffers) Detour(Hud::Method(*chain, kResizeBuffers), &ResizeBuffers, resizeBuffers);
            return result;
        }

        void WatchFactory(ID3D11Device* device)
        {
            IDXGIDevice* dxgi = nullptr;
            IDXGIAdapter* adapter = nullptr;
            IDXGIFactory* factory = nullptr;
            if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))
                && SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory))) && !createSwapChain)
                Detour(Hud::Method(factory, kCreateSwapChain), &CreateSwapChain, createSwapChain);
            if (factory) factory->Release();
            if (adapter) adapter->Release();
            if (dxgi) dxgi->Release();
        }

        HRESULT WINAPI CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
        {
            const HRESULT result = createDevice.call<HRESULT>(adapter, type, software, flags, levels, count, sdk, device, level, context);
            if (FAILED(result) || !device || !*device || !context || !*context) return result;
            WatchFactory(*device);
            Hud::WatchContext(*context);
            return result;
        }

        bool Init()
        {
            auto code = GetProcAddress(LoadLibraryW(L"d3d11.dll"), "D3D11CreateDevice");
            return code && Detour(reinterpret_cast<void*>(code), &CreateDevice, createDevice);
        }
    }

    namespace Config
    {
        std::filesystem::file_time_type loaded{};

        void Load(bool startup)
        {
            const auto path = gameDir / kIniName;
            std::error_code error;
            const auto written = std::filesystem::last_write_time(path, error);
            if (error || written == loaded) return;
            loaded = written;
            std::ifstream file(path);
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            float percent = 100.0f;
            inipp::get_value(ini.sections["FOV"], "Percent", percent);
            fovPercent = std::clamp(percent, 10.0f, 300.0f);
            if (startup) {
                inipp::get_value(ini.sections["Resolution"], "Width", forcedWidth);
                inipp::get_value(ini.sections["Resolution"], "Height", forcedHeight);
                spdlog::info("Resolution {}x{} (0 = game setting)", forcedWidth, forcedHeight);
            }
            spdlog::info("FOV {}%", fovPercent.load());
        }
    }

    DWORD WINAPI Watcher(void*)
    {
        for (;; Sleep(kReloadMs)) Config::Load(false);
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return _wcsicmp(std::filesystem::path(path).filename().c_str(), kGameExe) == 0;
    }

    void Init(HMODULE module)
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(module, path, MAX_PATH);
        gameDir = std::filesystem::path(path).parent_path();
        try {
            spdlog::set_default_logger(spdlog::basic_logger_mt("NSUNS4", (gameDir / "NSUNS4_ARFix.log").string(), true));
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
        spdlog::info("NSUNS4_ARFix {}", VERSION_STRING);
        if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
        Config::Load(true);
        spdlog::info("Render fit: {}, display fit: {}, settings: {}, FOV: {}, UI: {}, device: {}", RenderFit::Apply(), DisplayFit::Apply(), ScreenSettings::Init(), Fov::Init(), Hud::Init(), Device::Init());
        if (HANDLE thread = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr)) CloseHandle(thread);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (IsGameProcess()) Init(module);
    }
    return TRUE;
}
