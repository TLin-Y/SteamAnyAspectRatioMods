#include "stdafx.h"
#include "helper.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <safetyhook.hpp>
#include <inipp/inipp.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <array>
#include <atomic>
#include <bit>
#include <cfloat>
#include <cmath>
#include <mutex>

namespace
{
    constexpr const char* kFixName = "DS2_ARFix";
    constexpr const wchar_t* kGameExe = L"DarkSoulsII.exe";
    constexpr int kMinSize = 320;
    constexpr float kNativeAspect = 16.0f / 9.0f;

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
        bool ultrawideEdges = false;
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
            if (!initial) return;
            inipp::get_value(ini.sections["Resolution"], "Width", width);
            inipp::get_value(ini.sections["Resolution"], "Height", height);
            inipp::get_value(ini.sections["Display"], "Borderless", borderless);
            inipp::get_value(ini.sections["AspectRatio"], "Enabled", aspectRatio);
            inipp::get_value(ini.sections["Intro"], "Skip", skipIntro);
            inipp::get_value(ini.sections["HUD"], "UltrawideEdges", ultrawideEdges);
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
            spdlog::info("Config: {}x{}, Borderless={}, AspectRatio={}, FOV={}, SkipIntro={}, UltrawideEdges={}", width, height, borderless, aspectRatio, fov.load(), skipIntro, ultrawideEdges);
        }

        bool Reload()
        {
            std::error_code ec;
            auto now = std::filesystem::last_write_time(Path(), ec);
            if (ec || now == stamp) return false;
            stamp = now;
            Read(false);
            spdlog::info("Config reloaded: FOV={}", fov.load());
            return true;
        }
    }

    namespace Window
    {
        constexpr int kStartWidth = 1280;
        constexpr int kStartHeight = 720;
        HWND game = nullptr;
        decltype(&CreateWindowExW) oCreateWindowExW = nullptr;
        decltype(&SetWindowLongW) oSetWindowLongW = nullptr;
        decltype(&SetWindowPos) oSetWindowPos = nullptr;

        RECT BorderlessRect(HWND hwnd)
        {
            MONITORINFO mi{ sizeof(mi) };
            GetMonitorInfoW(hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
            const RECT& mon = mi.rcMonitor;
            int x = mon.left + std::max(0L, (mon.right - mon.left - Config::width) / 2);
            int y = mon.top + std::max(0L, (mon.bottom - mon.top - Config::height) / 2);
            return { x, y, x + Config::width, y + Config::height };
        }

        void FitConfigToMonitor()
        {
            MONITORINFO mi{ sizeof(mi) };
            GetMonitorInfoW(MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY), &mi);
            double monW = mi.rcMonitor.right - mi.rcMonitor.left;
            double monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
            double scale = std::min(monW / Config::width, monH / Config::height);
            if (scale >= 1.0) return;
            Config::width = int(std::lround(Config::width * scale));
            Config::height = int(std::lround(Config::height * scale));
            spdlog::info("Window: larger than the screen, using {}x{}", Config::width, Config::height);
        }

        LONG PopupStyle(LONG style)
        {
            return (style & ~(WS_OVERLAPPEDWINDOW | WS_BORDER | WS_DLGFRAME)) | WS_POPUP;
        }

        HWND WINAPI hCreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
        {
            bool main = !game && !parent && !(style & WS_CHILD);
            if (main && Config::borderless)
            {
                style = PopupStyle(style);
                w = kStartWidth;
                h = kStartHeight;
            }
            HWND hwnd = oCreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
            if (hwnd && main)
            {
                game = hwnd;
                spdlog::info("Window: created {}x{} at {},{} style {:08x}", w, h, x, y, style);
            }
            return hwnd;
        }

        LONG WINAPI hSetWindowLongW(HWND hwnd, int index, LONG value)
        {
            if (Config::borderless && hwnd == game && index == GWL_STYLE) value = PopupStyle(value);
            return oSetWindowLongW(hwnd, index, value);
        }

        BOOL WINAPI hSetWindowPos(HWND hwnd, HWND after, int x, int y, int w, int h, UINT flags)
        {
            if (Config::borderless && hwnd == game && !(flags & SWP_NOSIZE))
            {
                RECT r = BorderlessRect(hwnd);
                x = r.left; y = r.top; w = r.right - r.left; h = r.bottom - r.top;
                flags &= ~SWP_NOMOVE;
                static std::once_flag logged;
                std::call_once(logged, [&] { spdlog::info("Window: {}x{} at {},{}", w, h, x, y); });
                if (after == HWND_TOPMOST) after = HWND_TOP;
            }
            return oSetWindowPos(hwnd, after, x, y, w, h, flags);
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

        void StartOffline()
        {
            auto check = Memory::PatternScan(g_exe, "84 C0 75 12 C7 43 10 02 00 00 00 48 8B 5C 24 30 48 83 C4 20 5F C3 48 8B CF E8");
            auto notice = Memory::PatternScan(g_exe, "C7 40 08 24 00 00 00 C6 40 0C 01 C7 40 10 FF FF FF FF 48 89 28 C7 40 20 02 00 00 00");
            if (!check || !notice)
            {
                spdlog::error("Offline: title check pattern not found");
                return;
            }
            constexpr std::uint32_t kTitleMenuState = 0x47;
            Memory::Write(check + 2, std::uint16_t(0x9090));
            Memory::Write(notice + 3, kTitleMenuState);
            spdlog::info("Offline: title starts in offline mode, patched at {:p} and {:p}", static_cast<void*>(check + 2), static_cast<void*>(notice + 3));
        }

        void Install()
        {
            StartOffline();
            setLastError = reinterpret_cast<WSASetLastError_t>(GetProcAddress(LoadLibraryW(L"ws2_32.dll"), "WSASetLastError"));
            bool ok = Imports::Hook("ws2_32.dll", "getaddrinfo", reinterpret_cast<void*>(hGetaddrinfo), oGetaddrinfo);
            ok &= Imports::Hook("ws2_32.dll", "gethostbyname", reinterpret_cast<void*>(hGethostbyname), oGethostbyname, kOrdinalGethostbyname);
            ok &= Imports::Hook("ws2_32.dll", "connect", reinterpret_cast<void*>(hConnect), oConnect, kOrdinalConnect);
            ok &= Imports::Hook("ws2_32.dll", "sendto", reinterpret_cast<void*>(hSendto), oSendto, kOrdinalSendto);
            spdlog::info(ok ? "Offline: online play blocked" : "Offline: some network imports were not found");
        }
    }

    namespace Render
    {
        constexpr std::size_t kFullscreen = 0x10;
        constexpr std::size_t kRenderSize = 0x08;
        SafetyHookMid fitOnCreate;
        SafetyHookMid fitOnResize;
        SafetyHookMid requested;
        SafetyHookMid validated;

        void WriteConfig(std::uintptr_t config)
        {
            auto size = reinterpret_cast<int*>(config);
            if (size[0] != Config::width || size[1] != Config::height)
                spdlog::info("Display config: {}x{} fullscreen {} -> {}x{}", size[0], size[1], reinterpret_cast<std::uint8_t*>(config)[kFullscreen], Config::width, Config::height);
            size[0] = size[2] = Config::width;
            size[1] = size[3] = Config::height;
            if (Config::borderless) reinterpret_cast<std::uint8_t*>(config)[kFullscreen] = 0;
        }

        void InstallConfig()
        {
            auto compare = Memory::PatternScan(g_exe, "49 8D BE ?? ?? 00 00 49 8D 8E ?? ?? 00 00 48 8B D7 E8 ?? ?? ?? ?? 85 C0 0F 84 ?? ?? ?? ?? 8B C8 83 E1 01");
            auto apply = compare ? Memory::PatternScan(g_exe, "49 8D 8E ?? ?? 00 00 48 8B D7 E8 ?? ?? ?? ?? 8B F0 85 C0 0F 84") : nullptr;
            if (!apply)
            {
                spdlog::error("Display config: pattern not found");
                return;
            }
            requested = safetyhook::create_mid(compare + 14, [](SafetyHookContext& ctx) { WriteConfig(ctx.rdi); });
            validated = safetyhook::create_mid(apply + 7, [](SafetyHookContext& ctx) { WriteConfig(ctx.rdi); });
            spdlog::info("Display config: hooked at {:p} and {:p}", static_cast<void*>(compare + 14), static_cast<void*>(apply + 7));
        }

        bool FillFullscreen()
        {
            auto create = Memory::PatternScan(g_exe, "89 93 0C 0D 00 00 44 89 8B 10 0D 00 00 89 8B 14 0D 00 00 44 89 83 18 0D 00 00");
            auto resize = Memory::PatternScan(g_exe, "89 93 0C 0D 00 00 44 89 83 10 0D 00 00 89 8B 14 0D 00 00 89 83 18 0D 00 00");
            if (!create || !resize)
            {
                spdlog::error("16:9 fit: pattern not found, unsupported game version");
                return false;
            }
            fitOnCreate = safetyhook::create_mid(create, [](SafetyHookContext& ctx) {
                auto size = reinterpret_cast<const std::uint32_t*>(ctx.rbx + kRenderSize);
                ctx.rdx = size[0];
                ctx.r9 = size[1];
                ctx.rcx = ctx.r8 = 0;
            });
            fitOnResize = safetyhook::create_mid(resize, [](SafetyHookContext& ctx) {
                ctx.rdx = std::uint32_t(ctx.rdi);
                ctx.r8 = std::uint32_t(ctx.rsi);
                ctx.rcx = ctx.rax = 0;
            });
            spdlog::info("16:9 fit: hooked at {:p} and {:p}", static_cast<void*>(create), static_cast<void*>(resize));
            return true;
        }

        bool Install()
        {
            if (!FillFullscreen()) return false;
            InstallConfig();
            return true;
        }
    }

    namespace Camera
    {
        SafetyHookMid mainView;
        SafetyHookMid spareView;
        SafetyHookMid visibility;

        float Widen(float fovY, float aspect)
        {
            float scale = Config::fov;
            if (Config::aspectRatio && aspect > 0.0f) scale *= std::max(1.0f, kNativeAspect / aspect);
            return scale == 1.0f ? fovY : 2.0f * std::atan(std::tan(fovY * 0.5f) * scale);
        }

        void WidenRax(SafetyHookContext& ctx)
        {
            constexpr std::size_t kAspect = 0x94;
            float fovY = std::bit_cast<float>(std::uint32_t(ctx.rax));
            ctx.rax = std::bit_cast<std::uint32_t>(Widen(fovY, *reinterpret_cast<const float*>(ctx.rbx + kAspect)));
        }

        void Install()
        {
            auto main = Memory::PatternScan(g_exe, "8B 83 90 00 00 00 48 03 C9 89 84 CF A0 00 00 00");
            auto spare = Memory::PatternScan(g_exe, "8B 83 90 00 00 00 89 47 50 8B 83 98 00 00 00 89 47 54");
            auto test = Memory::PatternScan(g_exe, "F3 0F 10 91 90 00 00 00 F3 0F 11 44 24 28 F3 0F 11 4C 24 20 48 8B CF E8");
            if (!main || !spare || !test)
            {
                spdlog::error("FOV: pattern not found");
                return;
            }
            mainView = safetyhook::create_mid(main + 6, WidenRax);
            spareView = safetyhook::create_mid(spare + 6, WidenRax);
            visibility = safetyhook::create_mid(test + 8, [](SafetyHookContext& ctx) { ctx.xmm2.f32[0] = Widen(ctx.xmm2.f32[0], ctx.xmm3.f32[0]); });
            spdlog::info("FOV: hooked at {:p}, {:p} and {:p}", static_cast<void*>(main + 6), static_cast<void*>(spare + 6), static_cast<void*>(test + 8));
        }
    }

    namespace Hud
    {
        constexpr float kCanvasWidth = 1280.0f;
        constexpr float kCanvasHeight = 720.0f;
        constexpr std::uint8_t kHorizontalMask = 0x0F;
        constexpr std::uint8_t kVerticalMask = 0xF0;
        constexpr std::uint8_t kRight = 0x02;
        constexpr std::uint8_t kCenterX = 0x04;
        constexpr std::uint8_t kBottom = 0x20;
        constexpr std::uint8_t kCenterY = 0x40;
        constexpr std::uint8_t kPixelMask = 0x88;
        constexpr float kSoulsLeft = 960.0f;
        constexpr float kSoulsTop = 630.0f;

        struct Vertex
        {
            float x, y, z;
            std::uint32_t color;
            float u, v;
        };

        struct Sprite
        {
            float rows[3][4];
            float x, y, z, w;
            std::uint8_t flags;
            std::uint8_t textureMatrices;
            std::uint8_t pad[14];
            float data[1];
        };
        static_assert(offsetof(Sprite, flags) == 0x40 && offsetof(Sprite, data) == 0x50);

        SafetyHookMid sprite;
        SafetyHookMid quad;
        SafetyHookMid clip;
        SafetyHookMid picture;
        SafetyHookMid hitTest;
        SafetyHookMid cursor;
        SafetyHookMid movie;
        SafetyHookMid markerBars;
        SafetyHookMid markerNames;
        SafetyHookMid markerPrompts;

        struct Box
        {
            float left, top, right, bottom;
        };

        std::uint8_t Anchor(std::uint8_t flags, const Box& box)
        {
            if (flags & kPixelMask) return flags;
            bool fillsWidth = box.left <= 1.0f && box.right >= kCanvasWidth - 1.0f;
            bool fillsHeight = box.top <= 1.0f && box.bottom >= kCanvasHeight - 1.0f;
            if (fillsWidth && fillsHeight) return 0;
            bool soulsCounter = !flags && (box.left + box.right) * 0.5f >= kSoulsLeft && (box.top + box.bottom) * 0.5f >= kSoulsTop;
            if (soulsCounter) flags = kRight | kBottom;
            if (!(flags & kHorizontalMask) || !Config::ultrawideEdges) flags = (flags & ~kHorizontalMask) | kCenterX;
            if (!(flags & kVerticalMask)) flags |= kCenterY;
            return flags;
        }

        bool IsUsable(const Box& box)
        {
            constexpr float kLimit = 8192.0f;
            bool inRange = box.left > -kLimit && box.top > -kLimit && box.right < kLimit && box.bottom < kLimit;
            return inRange && box.right - box.left > 0.5f && box.bottom - box.top > 0.5f;
        }

        Box Bounds(const Sprite& sprite)
        {
            constexpr int kMatrixFloats = 12;
            auto quad = reinterpret_cast<const Vertex*>(sprite.data + sprite.textureMatrices * kMatrixFloats);
            Box box{ FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX };
            for (int i = 0; i < 4; ++i)
            {
                float x = quad[i].x * sprite.rows[0][0] + quad[i].y * sprite.rows[1][0] + sprite.x;
                float y = quad[i].x * sprite.rows[0][1] + quad[i].y * sprite.rows[1][1] + sprite.y;
                box = { std::min(box.left, x), std::min(box.top, y), std::max(box.right, x), std::max(box.bottom, y) };
            }
            return box;
        }

        Box PictureBounds(std::uintptr_t widget, std::size_t index, const float* matrix)
        {
            constexpr std::size_t kRects = 0x50;
            auto r = *reinterpret_cast<const float* const*>(widget + kRects) + index * 4;
            float x0 = r[0] * matrix[0] + r[1] * matrix[1] + matrix[3];
            float y0 = r[0] * matrix[4] + r[1] * matrix[5] + matrix[7];
            float x1 = r[2] * matrix[0] + r[3] * matrix[1] + matrix[3];
            float y1 = r[2] * matrix[4] + r[3] * matrix[5] + matrix[7];
            return { std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1) };
        }

        bool IsCutsceneBar(std::uintptr_t widget, std::uintptr_t texture, const Box& box)
        {
            constexpr std::size_t kImageSource = 0x68;
            constexpr std::size_t kTextureSize = 0x40;
            constexpr int kSolidTexture = 32;
            constexpr float kBarHeight = 88.0f;
            if (!texture || *reinterpret_cast<const std::uintptr_t*>(widget + kImageSource)) return false;
            if (*reinterpret_cast<const int*>(texture + kTextureSize) != kSolidTexture) return false;
            bool fullWidth = box.left <= 1.0f && box.right >= kCanvasWidth - 1.0f;
            bool atEdge = box.top <= 1.0f || box.bottom >= kCanvasHeight - 1.0f;
            return fullWidth && atEdge && std::abs(box.bottom - box.top - kBarHeight) < 2.0f;
        }

        void ShapeMovie(SafetyHookContext& ctx)
        {
            constexpr std::size_t kStride = 0x28;
            float aspect = float(Config::width) / Config::height;
            float scaleX = std::min(1.0f, kNativeAspect / aspect);
            float scaleY = std::min(1.0f, aspect / kNativeAspect);
            for (int i = 0; i < 4; ++i)
            {
                auto corner = reinterpret_cast<float*>(ctx.r9 + i * kStride);
                corner[0] *= scaleX;
                corner[1] *= scaleY;
            }
        }

        std::uint64_t CenteredPosition(std::uint64_t stretched)
        {
            auto [x, y] = std::bit_cast<std::array<float, 2>>(stretched);
            float scaleX = Config::width / kCanvasWidth;
            float scaleY = Config::height / kCanvasHeight;
            float scale = std::min(scaleX, scaleY);
            x = (x - kCanvasWidth * 0.5f) * scaleX / scale + kCanvasWidth * 0.5f;
            y = (y - kCanvasHeight * 0.5f) * scaleY / scale + kCanvasHeight * 0.5f;
            return std::bit_cast<std::uint64_t>(std::array<float, 2>{ x, y });
        }

        void AnchorIntRect(SafetyHookContext& ctx, std::uintptr_t rectAddress)
        {
            auto rect = reinterpret_cast<const int*>(rectAddress);
            auto flags = Anchor(std::uint8_t(ctx.r8), { float(rect[0]), float(rect[1]), float(rect[2]), float(rect[3]) });
            ctx.r8 = (ctx.r8 & ~std::uintptr_t(0xFF)) | flags;
        }

        float MarkerScale()
        {
            return std::min(Config::width / kCanvasWidth, Config::height / kCanvasHeight);
        }

        void InstallMarkers()
        {
            auto bars = Memory::PatternScan(g_exe, "F3 44 0F 5E 25 ?? ?? ?? ?? 66 90 48 C7 40 08 00 00 00 00 C6 00 00");
            auto names = Memory::PatternScan(g_exe, "F3 44 0F 5E 0D ?? ?? ?? ?? 48 85 D2 74 ?? 48 8D 8A E4 00 00 00");
            auto prompts = Memory::PatternScan(g_exe, "F3 0F 5E 2D ?? ?? ?? ?? 0F C6 D2 00 0F 59 55 40");
            if (!bars || !names || !prompts)
            {
                spdlog::error("Markers: pattern not found");
                return;
            }
            markerBars = safetyhook::create_mid(bars + 11, [](SafetyHookContext& ctx) { ctx.xmm12.f32[0] = MarkerScale(); });
            markerNames = safetyhook::create_mid(names + 9, [](SafetyHookContext& ctx) { ctx.xmm9.f32[0] = MarkerScale(); });
            markerPrompts = safetyhook::create_mid(prompts + 8, [](SafetyHookContext& ctx) { ctx.xmm5.f32[0] = MarkerScale(); });
            spdlog::info("Markers: hooked at {:p}, {:p} and {:p}", static_cast<void*>(bars + 11), static_cast<void*>(names + 9), static_cast<void*>(prompts + 8));
        }

        void SetFlags(SafetyHookContext& ctx, std::uint8_t flags)
        {
            ctx.r8 = (ctx.r8 & ~std::uintptr_t(0xFF)) | flags;
        }

        void Install()
        {
            auto spriteSite = Memory::PatternScan(g_exe, "0F B6 4B 40 0F B6 73 41 F3 0F 10 25 ?? ?? ?? ?? 41 0F 28 D0 41 0F 28 C8 0F 28 EB 48 8D 55 BC");
            auto quadSite = Memory::PatternScan(g_exe, "45 0F B6 45 31 48 8D 55 B0 49 8B CF E8");
            auto clipSite = Memory::PatternScan(g_exe, "48 8D 54 24 40 89 44 24 4C E8 ?? ?? ?? ?? 49 8D 4F 20 B2 01 E8");
            auto pictureSite = Memory::PatternScan(g_exe, "44 0F B6 43 31 48 8D 14 76 48 C1 E2 04 49 8B CF 48 03 53 48 E8");
            auto hitSite = Memory::PatternScan(g_exe, "89 44 24 2C E8 ?? ?? ?? ?? 66 0F 6E 44 24 24 F3 0F 10 4E 04");
            auto cursorSite = Memory::PatternScan(g_exe, "F3 0F 11 54 24 24 48 8B 44 24 20 48 8B 4C 24 30 48 33 CC E8");
            auto movieSite = Memory::PatternScan(g_exe, "48 89 45 18 48 8B 06 FF 50 40 48 8B 9C 24 A0 01 00 00");
            if (!movieSite || !spriteSite || !quadSite || !clipSite || !pictureSite || !hitSite || !cursorSite)
            {
                spdlog::error("HUD: pattern not found");
                return;
            }
            sprite = safetyhook::create_mid(spriteSite + 27, [](SafetyHookContext& ctx) {
                auto flags = std::uint8_t(ctx.rcx);
                Box box = flags ? Box{} : Bounds(*reinterpret_cast<const Sprite*>(ctx.rbx));
                if (flags || IsUsable(box)) flags = Anchor(flags, box);
                ctx.rcx = (ctx.rcx & ~std::uintptr_t(0xFF)) | flags;
            });
            quad = safetyhook::create_mid(quadSite + 5, [](SafetyHookContext& ctx) {
                auto rect = reinterpret_cast<const float*>(ctx.rbx);
                SetFlags(ctx, Anchor(std::uint8_t(ctx.r8), { rect[0], rect[1], rect[2], rect[3] }));
            });
            clip = safetyhook::create_mid(clipSite + 9, [](SafetyHookContext& ctx) { AnchorIntRect(ctx, ctx.rdx); });
            hitTest = safetyhook::create_mid(hitSite + 4, [](SafetyHookContext& ctx) { AnchorIntRect(ctx, ctx.rcx); });
            picture = safetyhook::create_mid(pictureSite + 20, [](SafetyHookContext& ctx) {
                alignas(16) static const float kHidden[12]{};
                Box box = PictureBounds(ctx.rbx, ctx.rsi, reinterpret_cast<const float*>(ctx.rdx));
                if (IsCutsceneBar(ctx.rbx, ctx.rbp, box)) ctx.rdx = reinterpret_cast<std::uintptr_t>(kHidden);
                SetFlags(ctx, Anchor(std::uint8_t(ctx.r8), box));
            });
            movie = safetyhook::create_mid(movieSite + 4, ShapeMovie);
            cursor = safetyhook::create_mid(cursorSite + 6, [](SafetyHookContext& ctx) {
                auto position = reinterpret_cast<std::uint64_t*>(ctx.rsp + 0x20);
                *position = CenteredPosition(*position);
            });
            spdlog::info("HUD: hooked at {:p}, {:p}, {:p}, {:p}, {:p}, {:p} and {:p}", static_cast<void*>(movieSite + 4), static_cast<void*>(spriteSite + 27), static_cast<void*>(pictureSite + 20), static_cast<void*>(quadSite + 5), static_cast<void*>(clipSite + 9), static_cast<void*>(hitSite + 4), static_cast<void*>(cursorSite + 6));
        }
    }

    namespace Intro
    {
        void Install()
        {
            if (!Config::skipIntro) return;
            auto logos = Memory::PatternScan(g_exe, "48 8B 49 18 48 85 C9 74 ?? E8 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 80 B8 68 05 00 00 00");
            auto notice = Memory::PatternScan(g_exe, "FF 50 40 85 C0 74 ?? C7 43 10 04 00 00 00 48 83 C4 20 5B C3");
            if (!logos || !notice)
            {
                spdlog::error("Intro: pattern not found");
                return;
            }
            Memory::Write(logos + 7, std::uint8_t(0xEB));
            Memory::Write(notice + 5, std::uint16_t(0x9090));
            spdlog::info("Intro: skipped at {:p} and {:p}", static_cast<void*>(logos + 7), static_cast<void*>(notice + 5));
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
        SetDpiAware();
        Config::Load();
        if (Config::borderless) Window::FitConfigToMonitor();
        Imports::Hook("user32.dll", "CreateWindowExW", reinterpret_cast<void*>(Window::hCreateWindowExW), Window::oCreateWindowExW);
        Imports::Hook("user32.dll", "SetWindowLongW", reinterpret_cast<void*>(Window::hSetWindowLongW), Window::oSetWindowLongW);
        Imports::Hook("user32.dll", "SetWindowPos", reinterpret_cast<void*>(Window::hSetWindowPos), Window::oSetWindowPos);
        Offline::Install();
        if (Config::aspectRatio && !Render::Install()) Config::aspectRatio = false;
        if (Config::aspectRatio)
        {
            Hud::Install();
            Hud::InstallMarkers();
        }
        Camera::Install();
        Intro::Install();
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
