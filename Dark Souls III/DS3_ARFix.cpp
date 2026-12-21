#include "stdafx.h"
#include "helper.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <safetyhook.hpp>
#include <inipp/inipp.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <dxgi.h>
#include <atomic>
#include <cmath>

namespace
{
    constexpr const char* kFixName = "DS3_ARFix";
    constexpr const wchar_t* kGameExe = L"DarkSoulsIII.exe";
    constexpr int kMinSize = 320;

    HMODULE g_exe = GetModuleHandleW(nullptr);
    HMODULE g_self = nullptr;
    std::filesystem::path g_dir;

    namespace Config
    {
        int width = 1280;
        int height = 800;
        bool borderless = true;
        bool aspectRatio = true;
        std::atomic<float> fov{ 1.0f };
        bool skipIntro = true;
        bool hudEdges = true;
        enum class Vignette { Auto, Keep, Remove };
        std::atomic<Vignette> vignette{ Vignette::Auto };
        std::atomic<int> fpsLimit{ 60 };
        std::filesystem::file_time_type stamp{};

        std::filesystem::path Path() { return g_dir / (std::string(kFixName) + ".ini"); }

        void Read(bool initial)
        {
            std::ifstream file(Path());
            if (!file) return;
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            float fovValue = fov;
            inipp::get_value(ini.sections["View"], "FOV", fovValue);
            fov = std::clamp(fovValue, 0.2f, 3.0f);
            std::string vignetteValue = "auto";
            inipp::get_value(ini.sections["Image"], "Vignette", vignetteValue);
            vignette = vignetteValue == "true" ? Vignette::Keep : vignetteValue == "false" ? Vignette::Remove : Vignette::Auto;
            int limit = fpsLimit;
            inipp::get_value(ini.sections["Framerate"], "Limit", limit);
            fpsLimit = std::clamp(limit, 0, 1000);
            if (!initial) return;
            inipp::get_value(ini.sections["Resolution"], "Width", width);
            inipp::get_value(ini.sections["Resolution"], "Height", height);
            inipp::get_value(ini.sections["Display"], "Borderless", borderless);
            inipp::get_value(ini.sections["AspectRatio"], "Enabled", aspectRatio);
            inipp::get_value(ini.sections["Intro"], "Skip", skipIntro);
            inipp::get_value(ini.sections["HUD"], "Edges", hudEdges);
        }

        void Load()
        {
            std::error_code ec;
            stamp = std::filesystem::last_write_time(Path(), ec);
            Read(true);
            if (width <= 0 || height <= 0)
            {
                MONITORINFO mi{ sizeof(mi) };
                GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
                width = mi.rcMonitor.right - mi.rcMonitor.left;
                height = mi.rcMonitor.bottom - mi.rcMonitor.top;
            }
            width = std::max(width, kMinSize);
            height = std::max(height, kMinSize);
            spdlog::info("Config: {}x{}, Borderless={}, AspectRatio={}, FOV={}, SkipIntro={}, HUDEdges={}, Vignette={}, FPS limit={}", width, height, borderless, aspectRatio, fov.load(), skipIntro, hudEdges, int(vignette.load()), fpsLimit.load());
        }

        bool Reload()
        {
            std::error_code ec;
            auto now = std::filesystem::last_write_time(Path(), ec);
            if (ec || now == stamp) return false;
            stamp = now;
            Read(false);
            spdlog::info("Config reloaded: FOV={}, Vignette={}, FPS limit={}", fov.load(), int(vignette.load()), fpsLimit.load());
            return true;
        }
    }

    namespace Window
    {
        HWND game = nullptr;

        RECT MonitorRect(HWND hwnd)
        {
            MONITORINFO mi{ sizeof(mi) };
            HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
            GetMonitorInfoW(mon, &mi);
            return mi.rcMonitor;
        }

        RECT BorderlessRect(HWND hwnd)
        {
            RECT mon = MonitorRect(hwnd);
            int monW = mon.right - mon.left;
            int monH = mon.bottom - mon.top;
            double scale = std::min({ 1.0, double(monW) / Config::width, double(monH) / Config::height });
            int w = int(std::lround(Config::width * scale));
            int h = int(std::lround(Config::height * scale));
            int x = mon.left + (monW - w) / 2;
            int y = mon.top + (monH - h) / 2;
            return { x, y, x + w, y + h };
        }

        LONG PopupStyle(LONG style)
        {
            return (style & ~(WS_OVERLAPPEDWINDOW | WS_BORDER | WS_DLGFRAME)) | WS_POPUP;
        }

        void Apply(HWND hwnd)
        {
            if (!hwnd) return;
            game = hwnd;
            if (Config::borderless)
            {
                RECT r = BorderlessRect(hwnd);
                SetWindowLongW(hwnd, GWL_STYLE, PopupStyle(GetWindowLongW(hwnd, GWL_STYLE)) | WS_VISIBLE);
                SetWindowLongW(hwnd, GWL_EXSTYLE, GetWindowLongW(hwnd, GWL_EXSTYLE) & ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME));
                SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
                spdlog::info("Window: borderless {}x{} at {},{}", r.right - r.left, r.bottom - r.top, r.left, r.top);
                return;
            }
            RECT c{};
            GetClientRect(hwnd, &c);
            if (c.right == Config::width && c.bottom == Config::height) return;
            RECT w{ 0, 0, Config::width, Config::height };
            AdjustWindowRectEx(&w, GetWindowLongW(hwnd, GWL_STYLE), FALSE, GetWindowLongW(hwnd, GWL_EXSTYLE));
            SetWindowPos(hwnd, nullptr, 0, 0, w.right - w.left, w.bottom - w.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            spdlog::info("Window: client {}x{}", Config::width, Config::height);
        }

        decltype(&CreateWindowExW) oCreateWindowExW = nullptr;
        decltype(&SetWindowLongW) oSetWindowLongW = nullptr;

        HWND WINAPI hCreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
        {
            if (!parent && !(style & WS_CHILD))
            {
                if (Config::borderless)
                {
                    RECT r = BorderlessRect(nullptr);
                    style = PopupStyle(style);
                    x = r.left; y = r.top; w = r.right - r.left; h = r.bottom - r.top;
                }
                else
                {
                    RECT r{ 0, 0, Config::width, Config::height };
                    AdjustWindowRectEx(&r, style, FALSE, ex);
                    w = r.right - r.left; h = r.bottom - r.top;
                }
            }
            HWND hwnd = oCreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
            if (hwnd && !parent && !(style & WS_CHILD)) spdlog::info("Window: created {}x{} style {:08x}", w, h, style);
            return hwnd;
        }

        LONG WINAPI hSetWindowLongW(HWND hwnd, int index, LONG value)
        {
            if (Config::borderless && index == GWL_STYLE && !(value & WS_CHILD)) value = PopupStyle(value);
            return oSetWindowLongW(hwnd, index, value);
        }
    }

    namespace Swap
    {
        using CreateDXGIFactory_t = HRESULT(WINAPI*)(REFIID, void**);
        using CreateSwapChain_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
        using SetFullscreenState_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, BOOL, IDXGIOutput*);
        using ResizeBuffers_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
        using ResizeTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, const DXGI_MODE_DESC*);

        constexpr int kFactoryCreateSwapChain = 10;
        constexpr int kSwapSetFullscreenState = 10;
        constexpr int kSwapResizeBuffers = 13;
        constexpr int kSwapResizeTarget = 14;

        CreateDXGIFactory_t oCreateDXGIFactory = nullptr;
        CreateSwapChain_t oCreateSwapChain = nullptr;
        SetFullscreenState_t oSetFullscreenState = nullptr;
        ResizeBuffers_t oResizeBuffers = nullptr;
        ResizeTarget_t oResizeTarget = nullptr;

        template <class T>
        void SwapSlot(void* object, int slot, void* detour, T& original)
        {
            void** vtable = *static_cast<void***>(object);
            if (vtable[slot] == detour) return;
            DWORD old;
            VirtualProtect(&vtable[slot], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
            original = reinterpret_cast<T>(vtable[slot]);
            vtable[slot] = detour;
            VirtualProtect(&vtable[slot], sizeof(void*), old, &old);
        }

        DXGI_RATIONAL BestRefresh(HWND hwnd)
        {
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
            DEVMODEW dm{ .dmSize = sizeof(DEVMODEW) };
            DWORD best = 0;
            for (DWORD i = 0; EnumDisplaySettingsW(mi.szDevice, i, &dm); ++i)
                if (int(dm.dmPelsWidth) == Config::width && int(dm.dmPelsHeight) == Config::height) best = std::max(best, dm.dmDisplayFrequency);
            if (!best && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) best = dm.dmDisplayFrequency;
            return { best, best ? 1u : 0u };
        }

        void FixMode(DXGI_MODE_DESC& mode, HWND hwnd)
        {
            mode.Width = Config::width;
            mode.Height = Config::height;
            mode.RefreshRate = BestRefresh(hwnd);
            mode.Scaling = DXGI_MODE_SCALING_UNSPECIFIED;
        }

        HRESULT STDMETHODCALLTYPE hSetFullscreenState(IDXGISwapChain* swap, BOOL fullscreen, IDXGIOutput* output)
        {
            if (Config::borderless && fullscreen)
            {
                spdlog::info("Swap: exclusive fullscreen request kept borderless");
                return oSetFullscreenState(swap, FALSE, nullptr);
            }
            return oSetFullscreenState(swap, fullscreen, output);
        }

        HRESULT STDMETHODCALLTYPE hResizeBuffers(IDXGISwapChain* swap, UINT count, UINT, UINT, DXGI_FORMAT format, UINT flags)
        {
            HRESULT hr = oResizeBuffers(swap, count, Config::width, Config::height, format, flags);
            DXGI_SWAP_CHAIN_DESC desc{};
            if (SUCCEEDED(swap->GetDesc(&desc)) && desc.Windowed) Window::Apply(desc.OutputWindow);
            return hr;
        }

        HRESULT STDMETHODCALLTYPE hResizeTarget(IDXGISwapChain* swap, const DXGI_MODE_DESC* requested)
        {
            DXGI_SWAP_CHAIN_DESC desc{};
            swap->GetDesc(&desc);
            if (desc.Windowed)
            {
                Window::Apply(desc.OutputWindow);
                return S_OK;
            }
            DXGI_MODE_DESC mode = requested ? *requested : desc.BufferDesc;
            FixMode(mode, desc.OutputWindow);
            spdlog::info("Swap: ResizeTarget {}x{} @ {}/{}", mode.Width, mode.Height, mode.RefreshRate.Numerator, mode.RefreshRate.Denominator);
            return oResizeTarget(swap, &mode);
        }

        HRESULT STDMETHODCALLTYPE hCreateSwapChain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out)
        {
            spdlog::info("Swap: game requested {}x{} windowed={}", desc->BufferDesc.Width, desc->BufferDesc.Height, desc->Windowed);
            if (Config::borderless) desc->Windowed = TRUE;
            if (desc->Windowed)
            {
                desc->BufferDesc.Width = Config::width;
                desc->BufferDesc.Height = Config::height;
            }
            else FixMode(desc->BufferDesc, desc->OutputWindow);
            if (Config::borderless) Window::Apply(desc->OutputWindow);
            HRESULT hr = oCreateSwapChain(factory, device, desc, out);
            spdlog::info("Swap: created {}x{} windowed={} hr={:08x}", desc->BufferDesc.Width, desc->BufferDesc.Height, desc->Windowed, static_cast<unsigned>(hr));
            if (FAILED(hr) || !out || !*out) return hr;
            if (Config::borderless) factory->MakeWindowAssociation(desc->OutputWindow, DXGI_MWA_NO_ALT_ENTER);
            SwapSlot(*out, kSwapSetFullscreenState, reinterpret_cast<void*>(hSetFullscreenState), oSetFullscreenState);
            SwapSlot(*out, kSwapResizeBuffers, reinterpret_cast<void*>(hResizeBuffers), oResizeBuffers);
            SwapSlot(*out, kSwapResizeTarget, reinterpret_cast<void*>(hResizeTarget), oResizeTarget);
            if (desc->Windowed) Window::Apply(desc->OutputWindow);
            return hr;
        }

        HRESULT WINAPI hCreateDXGIFactory(REFIID riid, void** out)
        {
            HRESULT hr = oCreateDXGIFactory(riid, out);
            if (SUCCEEDED(hr) && out && *out) SwapSlot(*out, kFactoryCreateSwapChain, reinterpret_cast<void*>(hCreateSwapChain), oCreateSwapChain);
            return hr;
        }
    }

    namespace Imports
    {
        void** Find(const char* dll, const char* function, WORD ordinal)
        {
            auto base = reinterpret_cast<std::uint8_t*>(g_exe);
            auto nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            for (auto imp = reinterpret_cast<PIMAGE_IMPORT_DESCRIPTOR>(base + dir.VirtualAddress); imp->Name; ++imp)
            {
                if (_stricmp(reinterpret_cast<char*>(base + imp->Name), dll)) continue;
                auto names = reinterpret_cast<PIMAGE_THUNK_DATA>(base + imp->OriginalFirstThunk);
                auto thunks = reinterpret_cast<void**>(base + imp->FirstThunk);
                for (; names->u1.AddressOfData; ++names, ++thunks)
                {
                    if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                    {
                        if (ordinal && IMAGE_ORDINAL(names->u1.Ordinal) == ordinal) return thunks;
                    }
                    else if (!strcmp(reinterpret_cast<PIMAGE_IMPORT_BY_NAME>(base + names->u1.AddressOfData)->Name, function)) return thunks;
                }
            }
            return nullptr;
        }

        template <class T>
        bool Hook(const char* dll, const char* function, void* detour, T& original, WORD ordinal = 0)
        {
            void** thunk = Find(dll, function, ordinal);
            if (!thunk)
            {
                spdlog::error("Import {}!{} not found", dll, function);
                return false;
            }
            DWORD old;
            VirtualProtect(thunk, sizeof(void*), PAGE_READWRITE, &old);
            original = reinterpret_cast<T>(*thunk);
            *thunk = detour;
            VirtualProtect(thunk, sizeof(void*), old, &old);
            spdlog::info("Import {}!{} hooked", dll, function);
            return true;
        }
    }

    namespace Render
    {
        SafetyHookMid setScreenSize;
        SafetyHookMid setFrameBuffer;
        SafetyHookInline snapMode;
        SafetyHookMid configLoaded;

        constexpr std::size_t kConfigCopies[] = { 0x68, 0xB0 };
        constexpr std::size_t kConfigFullscreen = 0x08;
        constexpr std::size_t kConfigMode = 0x10;
        constexpr int kModeWindow = 0;
        SafetyHookInline modeAtIndex;

        std::uint64_t ModePair()
        {
            return std::uint64_t(std::uint32_t(Config::width)) | (std::uint64_t(std::uint32_t(Config::height)) << 32);
        }

        std::uint64_t* __fastcall SnapMode(void*, std::uint64_t* out, std::uint64_t)
        {
            *out = ModePair();
            return out;
        }

        std::uint64_t* __fastcall ModeAtIndex(void*, std::uint64_t* out, std::uint32_t)
        {
            *out = ModePair();
            return out;
        }

        void HookModeList(const char* name, const char* pattern, void* detour, SafetyHookInline& hook)
        {
            auto site = Memory::PatternScan(g_exe, pattern);
            if (!site)
            {
                spdlog::error("{}: pattern not found", name);
                return;
            }
            hook = safetyhook::create_inline(site, detour, safetyhook::InlineHook::StartDisabled);
            if (!hook)
            {
                spdlog::error("{}: hook failed", name);
                return;
            }
            if (hook.enable()) spdlog::info("{}: hooked at {:p}", name, static_cast<void*>(site));
            else spdlog::error("{}: enable failed", name);
        }

        void WriteModeEntry()
        {
            auto entry = Memory::PatternScan(g_exe, "20 03 00 00 C2 01 00 00 00 04 00 00 40 02 00 00");
            if (!entry)
            {
                spdlog::error("Resolution list: pattern not found");
                return;
            }
            DWORD old;
            VirtualProtect(entry, 8, PAGE_READWRITE, &old);
            reinterpret_cast<int*>(entry)[0] = Config::width;
            reinterpret_cast<int*>(entry)[1] = Config::height;
            VirtualProtect(entry, 8, old, &old);
            spdlog::info("Resolution list: first entry set to {}x{} at {:p}", Config::width, Config::height, static_cast<void*>(entry));
        }

        void ForceConfig(std::uintptr_t manager)
        {
            for (std::size_t copy : kConfigCopies)
            {
                auto config = reinterpret_cast<std::uint8_t*>(manager + copy);
                *reinterpret_cast<std::uint64_t*>(config) = ModePair();
                *reinterpret_cast<std::uint64_t*>(config + kConfigFullscreen) = ModePair();
                if (Config::borderless) *reinterpret_cast<int*>(config + kConfigMode) = kModeWindow;
            }
        }

        void HookConfigLoad()
        {
            auto site = Memory::PatternScan(g_exe, "48 8D 57 68 E8 ?? ?? ?? ?? 83 7F 78 01 0F 94 C3");
            if (!site)
            {
                spdlog::error("Display config: pattern not found");
                return;
            }
            configLoaded = safetyhook::create_mid(site + 9, [](SafetyHookContext& ctx) {
                auto config = reinterpret_cast<const int*>(ctx.rdi + kConfigCopies[0]);
                spdlog::info("Display config: saved window {}x{}, fullscreen {}x{}, mode {} -> {}x{}", config[0], config[1], config[2], config[3], config[4], Config::width, Config::height);
                ForceConfig(ctx.rdi);
            });
            spdlog::info("Display config: hooked at {:p}", static_cast<void*>(site + 9));
        }

        bool Install()
        {
            WriteModeEntry();
            HookConfigLoad();
            HookModeList("Mode snap", "4C 8B 09 4C 89 44 24 18 49 8B 01 48 89 02 48 8B 41 08 49 3B C1", reinterpret_cast<void*>(SnapMode), snapMode);
            HookModeList("Mode index", "4C 8B 49 08 49 8B 41 F8 48 89 02 48 8B 01 41 8B C8 4C 2B C8", reinterpret_cast<void*>(ModeAtIndex), modeAtIndex);
            auto site = Memory::PatternScan(g_exe, "0F 57 DB 8B C1 0F 57 D2 89 0D ?? ?? ?? ?? 89 15");
            if (!site)
            {
                spdlog::error("Screen size: pattern not found, unsupported game version");
                return false;
            }
            setScreenSize = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                if (int(ctx.rcx) != Config::width || int(ctx.rdx) != Config::height)
                    spdlog::info("Screen size: game {}x{} -> {}x{}", int(ctx.rcx), int(ctx.rdx), Config::width, Config::height);
                ctx.rcx = Config::width;
                ctx.rdx = Config::height;
            });
            spdlog::info("Screen size: hooked at {:p}", static_cast<void*>(site));
            auto frameBuffer = Memory::PatternScan(g_exe, "89 05 ?? ?? ?? ?? 89 1D ?? ?? ?? ?? 8B C0 0F 57 DB F3 48 0F 2A D8");
            if (!frameBuffer)
            {
                spdlog::error("Frame buffer size: pattern not found");
                return true;
            }
            setFrameBuffer = safetyhook::create_mid(frameBuffer, [](SafetyHookContext& ctx) {
                if (int(ctx.rax) != Config::width || int(ctx.rbx) != Config::height)
                    spdlog::info("Frame buffer size: game {}x{} -> {}x{}", int(ctx.rax), int(ctx.rbx), Config::width, Config::height);
                ctx.rax = Config::width;
                ctx.rbx = Config::height;
            });
            spdlog::info("Frame buffer size: hooked at {:p}", static_cast<void*>(frameBuffer));
            return true;
        }
    }

    namespace Camera
    {
        SafetyHookMid projection;

        void Install()
        {
            auto site = Memory::PatternScan(g_exe, "F3 44 0F 10 41 50 48 8B FA 48 8B D9");
            if (!site)
            {
                spdlog::error("FOV: pattern not found");
                return;
            }
            projection = safetyhook::create_mid(site + 6, [](SafetyHookContext& ctx) {
                float scale = Config::fov;
                if (scale == 1.0f) return;
                float& fovY = ctx.xmm8.f32[0];
                fovY = 2.0f * std::atan(std::tan(fovY * 0.5f) * scale);
            });
            spdlog::info("FOV: hooked at {:p}", static_cast<void*>(site + 6));
        }
    }

    namespace Intro
    {
        SafetyHookMid logo;

        void Install()
        {
            if (!Config::skipIntro) return;
            auto site = Memory::PatternScan(g_exe, "40 38 75 77 75 ?? 48 89 31");
            if (!site)
            {
                spdlog::error("Intro: pattern not found");
                return;
            }
            logo = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                *reinterpret_cast<std::uint8_t*>(ctx.rbp + 0x77) = 0;
            });
            spdlog::info("Intro: logos skipped at {:p}", static_cast<void*>(site));
        }
    }

    namespace Hud
    {
        constexpr double kStageWidth = 1920.0;
        constexpr double kStageHeight = 1080.0;
        constexpr unsigned kTypeMask = 0x1F;
        constexpr unsigned kTypeNumber = 5;
        constexpr unsigned kTypeDisplayObject = 10;
        constexpr unsigned kTypeManaged = 0x40;
        constexpr int kObjectRelease = 2;
        constexpr int kGetMember = 4;
        constexpr int kSetMember = 5;
        constexpr std::size_t kWrapperValue = 0x30;

        struct Value
        {
            void* prev = nullptr;
            void* next = nullptr;
            void** iface = nullptr;
            unsigned type = 0;
            unsigned pad = 0;
            union { double number; void* object; } data{};
            std::uintptr_t aux = 0;
        };

        using ObjectRelease_t = void(__fastcall*)(void*, Value*, void*);
        using GetMember_t = bool(__fastcall*)(void*, void*, const char*, Value*, bool);

        struct Owned
        {
            Value value;
            Owned() = default;
            Owned(const Owned&) = delete;
            Owned& operator=(const Owned&) = delete;
            ~Owned() { Release(); }

            void Release()
            {
                if (value.iface && (value.type & kTypeManaged))
                    reinterpret_cast<ObjectRelease_t>((*reinterpret_cast<void***>(value.iface))[kObjectRelease])(value.iface, &value, value.data.object);
                value = {};
            }
        };
        using SetMember_t = bool(__fastcall*)(void*, void*, const char*, const Value*, bool);

        enum class Edge { Top, Bottom };

        struct Anchor
        {
            const char* root;
            const char* child;
            Edge edge;
        };

        constexpr Anchor kAnchors[] = {
            { "PlayerHUD", "Gauge", Edge::Top },
            { "PlayerHUD", "ItemPanel", Edge::Bottom },
            { "Soul", nullptr, Edge::Bottom },
            { "BossList", nullptr, Edge::Bottom },
        };

        struct Placed
        {
            void* object = nullptr;
            double base = 0;
            double applied = 0;
        };

        SafetyHookMid pathHook;
        Placed placed[std::size(kAnchors)];

        bool IsDisplayObject(const Value& v) { return v.iface && (v.type & kTypeMask) == kTypeDisplayObject; }

        bool Get(const Value& obj, const char* name, Owned& out)
        {
            out.Release();
            auto fn = reinterpret_cast<GetMember_t>((*reinterpret_cast<void***>(obj.iface))[kGetMember]);
            return fn(obj.iface, obj.data.object, name, &out.value, true);
        }

        bool SetNumber(const Value& obj, const char* name, double number)
        {
            Value in{};
            in.type = kTypeNumber;
            in.data.number = number;
            auto fn = reinterpret_cast<SetMember_t>((*reinterpret_cast<void***>(obj.iface))[kSetMember]);
            return fn(obj.iface, obj.data.object, name, &in, true);
        }

        double EdgeOffset()
        {
            double scale = std::min(Config::width / kStageWidth, Config::height / kStageHeight);
            return std::max(0.0, (Config::height / scale - kStageHeight) * 0.5);
        }

        void Place(std::size_t index, const Value& element)
        {
            Owned yValue;
            if (!Get(element, "y", yValue) || (yValue.value.type & kTypeMask) != kTypeNumber) return;
            const Value& y = yValue.value;
            Placed& p = placed[index];
            double offset = kAnchors[index].edge == Edge::Top ? -EdgeOffset() : EdgeOffset();
            if (p.object != element.data.object || y.data.number != p.base + p.applied)
            {
                p.object = element.data.object;
                p.base = y.data.number;
                p.applied = 0;
            }
            if (p.applied == offset) return;
            if (SetNumber(element, "y", p.base + offset))
            {
                p.applied = offset;
                spdlog::info("HUD: {}{}{} y {} -> {}", kAnchors[index].root, kAnchors[index].child ? "." : "", kAnchors[index].child ? kAnchors[index].child : "", p.base, p.base + offset);
            }
        }

        void OnResolved(const char* path, const Value& resolved, const Value& parent)
        {
            if (!path) return;
            const char* slash = strchr(path, '/');
            std::size_t rootLength = slash ? std::size_t(slash - path) : strlen(path);
            Owned owned;
            const Value* root = nullptr;
            for (std::size_t i = 0; i < std::size(kAnchors); ++i)
            {
                const Anchor& a = kAnchors[i];
                if (strlen(a.root) != rootLength || strncmp(a.root, path, rootLength)) continue;
                if (!root)
                {
                    if (!slash) root = &resolved;
                    else if (IsDisplayObject(parent) && Get(parent, a.root, owned)) root = &owned.value;
                    if (!root || !IsDisplayObject(*root)) return;
                }
                if (!a.child)
                {
                    Place(i, *root);
                    continue;
                }
                Owned child;
                if (Get(*root, a.child, child) && IsDisplayObject(child.value)) Place(i, child.value);
            }
        }

        void Install()
        {
            if (!Config::hudEdges || !Config::aspectRatio) return;
            auto site = Memory::PatternScan(g_exe, "48 8D 4E 28 4C 8B C7 E8 ?? ?? ?? ?? 90 48 8B C3");
            if (!site)
            {
                spdlog::error("HUD: pattern not found");
                return;
            }
            pathHook = safetyhook::create_mid(site + 12, [](SafetyHookContext& ctx) {
                const auto& resolved = *reinterpret_cast<const Value*>(ctx.rbx + kWrapperValue);
                const auto& parent = *reinterpret_cast<const Value*>(ctx.rsi + kWrapperValue);
                if (IsDisplayObject(resolved)) OnResolved(reinterpret_cast<const char*>(ctx.rdi), resolved, parent);
            });
            spdlog::info("HUD: edge anchoring hooked at {:p}, offset {} stage units", static_cast<void*>(site + 12), EdgeOffset());
        }
    }

    namespace Image
    {
        constexpr double kNativeAspect = 16.0 / 9.0;
        constexpr std::size_t kVignetteState = 0x108;
        constexpr std::size_t kVignetteEnabled = 0x160;
        SafetyHookMid vignette;

        bool Remove()
        {
            switch (Config::vignette.load())
            {
            case Config::Vignette::Keep: return false;
            case Config::Vignette::Remove: return true;
            default: return double(Config::width) / Config::height > kNativeAspect + 0.01;
            }
        }

        void Install()
        {
            auto site = Memory::PatternScan(g_exe, "83 BE 24 07 00 00 00 48 8B 86 08 01 00 00 0F 95 C1 88 88 60 01 00 00 8B 86 24 07 00 00 85 C0");
            if (!site)
            {
                spdlog::error("Vignette: pattern not found");
                return;
            }
            vignette = safetyhook::create_mid(site + 29, [](SafetyHookContext& ctx) {
                if (!Remove()) return;
                auto state = *reinterpret_cast<std::uint8_t**>(ctx.rsi + kVignetteState);
                state[kVignetteEnabled] = 0;
                ctx.rax = 0;
            });
            spdlog::info("Vignette: hooked at {:p}", static_cast<void*>(site + 29));
        }
    }

    namespace Framerate
    {
        constexpr int kStockLimit = 60;
        constexpr std::size_t kCustomEnabled = 0x358;
        constexpr std::size_t kCustomFps = 0x354;
        constexpr float kUnlimited = 1000.0f;
        SafetyHookMid pacer;
        bool overriding = false;

        void Install()
        {
            auto site = Memory::PatternScan(g_exe, "44 38 A3 58 03 00 00 74 ?? 44 89 63 10 41 0F 28 C5 F3 0F 5E 83 54 03 00 00");
            if (!site)
            {
                spdlog::error("Framerate: pattern not found");
                return;
            }
            pacer = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                int limit = Config::fpsLimit;
                auto enabled = reinterpret_cast<std::uint8_t*>(ctx.rbx + kCustomEnabled);
                auto fps = reinterpret_cast<float*>(ctx.rbx + kCustomFps);
                if (limit == kStockLimit)
                {
                    if (overriding) *enabled = 0;
                    overriding = false;
                    return;
                }
                *enabled = 1;
                *fps = limit > 0 ? float(limit) : kUnlimited;
                overriding = true;
            });
            spdlog::info("Framerate: hooked at {:p}", static_cast<void*>(site));
        }
    }

    namespace Offline
    {
        using getaddrinfo_t = int(WSAAPI*)(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA*);
        using gethostbyname_t = hostent*(WSAAPI*)(const char*);
        using connect_t = int(WSAAPI*)(SOCKET, const sockaddr*, int);
        using sendto_t = int(WSAAPI*)(SOCKET, const char*, int, int, const sockaddr*, int);
        using WSASetLastError_t = void(WSAAPI*)(int);
        constexpr WORD kOrdinalConnect = 4;
        constexpr WORD kOrdinalGethostbyname = 52;
        constexpr WORD kOrdinalSendto = 20;

        getaddrinfo_t oGetaddrinfo = nullptr;
        gethostbyname_t oGethostbyname = nullptr;
        connect_t oConnect = nullptr;
        sendto_t oSendto = nullptr;
        WSASetLastError_t setLastError = nullptr;
        std::atomic<bool> reported{ false };
        SafetyHookMid onlineMode;
        bool modeReported = false;

        void Report(const char* what)
        {
            if (!reported.exchange(true)) spdlog::info("Offline: blocked the game's {} to its online service", what);
        }

        void Fail(int error)
        {
            if (setLastError) setLastError(error);
        }

        bool IsLocal(const sockaddr* address)
        {
            if (!address) return true;
            if (address->sa_family == AF_INET)
            {
                auto ip = reinterpret_cast<const sockaddr_in*>(address)->sin_addr.S_un.S_un_b;
                return ip.s_b1 == 127 || ip.s_b1 == 0;
            }
            if (address->sa_family == AF_INET6)
            {
                auto& bytes = reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr.u.Byte;
                static constexpr std::uint8_t loopback[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
                return !memcmp(bytes, loopback, sizeof(loopback));
            }
            return true;
        }

        int WSAAPI hGetaddrinfo(PCSTR node, PCSTR service, const ADDRINFOA* hints, PADDRINFOA* result)
        {
            if (!node || !*node || !_stricmp(node, "localhost")) return oGetaddrinfo(node, service, hints, result);
            Report("name lookup");
            if (result) *result = nullptr;
            Fail(WSAHOST_NOT_FOUND);
            return WSAHOST_NOT_FOUND;
        }

        hostent* WSAAPI hGethostbyname(const char* name)
        {
            if (!name || !*name || !_stricmp(name, "localhost")) return oGethostbyname(name);
            Report("name lookup");
            Fail(WSAHOST_NOT_FOUND);
            return nullptr;
        }

        int WSAAPI hConnect(SOCKET socket, const sockaddr* address, int length)
        {
            if (IsLocal(address)) return oConnect(socket, address, length);
            Report("connection");
            Fail(WSAENETUNREACH);
            return SOCKET_ERROR;
        }

        int WSAAPI hSendto(SOCKET socket, const char* data, int length, int flags, const sockaddr* address, int addressLength)
        {
            if (!address || IsLocal(address)) return oSendto(socket, data, length, flags, address, addressLength);
            Report("packet");
            Fail(WSAENETUNREACH);
            return SOCKET_ERROR;
        }

        void ForceOfflineMode()
        {
            auto site = Memory::PatternScan(g_exe, "48 8B 05 ?? ?? ?? ?? 88 88 1C 0B 00 00 C3");
            if (!site)
            {
                spdlog::error("Offline: online mode pattern not found");
                return;
            }
            onlineMode = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                if ((ctx.rcx & 0xFF) && !modeReported)
                {
                    modeReported = true;
                    spdlog::info("Offline: online mode request kept offline");
                }
                ctx.rcx &= ~std::uintptr_t(0xFF);
            });
            spdlog::info("Offline: online mode hooked at {:p}", static_cast<void*>(site));
        }

        void Install()
        {
            ForceOfflineMode();
            setLastError = reinterpret_cast<WSASetLastError_t>(GetProcAddress(LoadLibraryW(L"ws2_32.dll"), "WSASetLastError"));
            bool ok = Imports::Hook("ws2_32.dll", "getaddrinfo", reinterpret_cast<void*>(hGetaddrinfo), oGetaddrinfo);
            ok &= Imports::Hook("ws2_32.dll", "gethostbyname", reinterpret_cast<void*>(hGethostbyname), oGethostbyname, kOrdinalGethostbyname);
            ok &= Imports::Hook("ws2_32.dll", "connect", reinterpret_cast<void*>(hConnect), oConnect, kOrdinalConnect);
            ok &= Imports::Hook("ws2_32.dll", "sendto", reinterpret_cast<void*>(hSendto), oSendto, kOrdinalSendto);
            spdlog::info(ok ? "Offline: online play blocked" : "Offline: some network imports were not found");
        }
    }

    void SetDpiAware()
    {
        using SetContext_t = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto user32 = GetModuleHandleW(L"user32.dll");
        auto setContext = reinterpret_cast<SetContext_t>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (!setContext || !setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    }

    void StartLog()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(g_self, path, MAX_PATH);
        g_dir = std::filesystem::path(path).remove_filename();
        try
        {
            auto logger = spdlog::basic_logger_mt(kFixName, (g_dir / (std::string(kFixName) + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
        }
        catch (...) {}
        spdlog::info("{} v{}.{}.{}", kFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
    }

    DWORD WINAPI Watcher(void*)
    {
        for (;;)
        {
            Sleep(1000);
            Config::Reload();
        }
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(g_exe, path, MAX_PATH);
        return !_wcsicmp(std::filesystem::path(path).filename().c_str(), kGameExe);
    }

    void Start()
    {
        StartLog();
        Config::Load();
        SetDpiAware();
        Imports::Hook("user32.dll", "CreateWindowExW", reinterpret_cast<void*>(Window::hCreateWindowExW), Window::oCreateWindowExW);
        Imports::Hook("user32.dll", "SetWindowLongW", reinterpret_cast<void*>(Window::hSetWindowLongW), Window::oSetWindowLongW);
        Offline::Install();
        Imports::Hook("dxgi.dll", "CreateDXGIFactory", reinterpret_cast<void*>(Swap::hCreateDXGIFactory), Swap::oCreateDXGIFactory);
        if (Config::aspectRatio) Render::Install();
        Camera::Install();
        Intro::Install();
        Hud::Install();
        Image::Install();
        Framerate::Install();
        if (HANDLE thread = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr)) CloseHandle(thread);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(module);
    g_self = module;
    if (IsGameProcess()) Start();
    return TRUE;
}
