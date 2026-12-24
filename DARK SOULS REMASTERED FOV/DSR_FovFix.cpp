#include "stdafx.h"
#include "helper.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <safetyhook.hpp>
#include <inipp/inipp.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <d3d11.h>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>

namespace
{
    constexpr const char* kFixName = "DSR_FovFix";
    constexpr const wchar_t* kGameExe = L"DarkSoulsRemastered.exe";
    constexpr int kMinSize = 200;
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
        decltype(&SetWindowPos) oSetWindowPos = nullptr;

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

        BOOL WINAPI hSetWindowPos(HWND hwnd, HWND after, int x, int y, int w, int h, UINT flags)
        {
            if (!(flags & SWP_NOSIZE))
            {
                MONITORINFO mi{ sizeof(mi) };
                GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
                const RECT& mon = mi.rcMonitor;
                w = Config::width;
                h = Config::height;
                x = mon.left + std::max(0L, (mon.right - mon.left - w) / 2);
                y = mon.top + std::max(0L, (mon.bottom - mon.top - h) / 2);
                spdlog::info("Window: {}x{} at {},{}", w, h, x, y);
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
            auto check = Memory::PatternScan(g_exe, "80 78 3F 00 75 1F 33 C9 E8 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? C6 40 0A 00 C7 43 10 3B 00 00 00");
            if (!check)
            {
                spdlog::error("Offline: play mode check pattern not found");
                return;
            }
            Memory::Write(check + 4, std::uint16_t(0x9090));
            spdlog::info("Offline: title starts in offline mode, patched at {:p}", static_cast<void*>(check + 4));
        }

        void SkipNotice()
        {
            auto notice = Memory::PatternScan(g_exe, "C7 44 24 60 00 00 00 00 48 8D 4C 24 60 E8 ?? ?? ?? ?? 48 8D 4C 24 20 E8 ?? ?? ?? ?? 45 33 C9 48 8D 4C 24 20 BA 45 C5 00 00");
            if (!notice)
            {
                spdlog::error("Offline: notice pattern not found");
                return;
            }
            static constexpr std::uint8_t kConfirmAndContinue[] = {
                0xC7, 0x83, 0xC0, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
                0xC7, 0x43, 0x10, 0x0A, 0x00, 0x00, 0x00,
                0x48, 0x83, 0xC4, 0x50, 0x5B, 0xC3,
            };
            Memory::PatchBytes(notice + 18, reinterpret_cast<const char*>(kConfirmAndContinue), sizeof(kConfirmAndContinue));
            spdlog::info("Offline: notice skipped at {:p}", static_cast<void*>(notice + 18));
        }

        void Install()
        {
            setLastError = reinterpret_cast<WSASetLastError_t>(GetProcAddress(LoadLibraryW(L"ws2_32.dll"), "WSASetLastError"));
            bool ok = Imports::Hook("ws2_32.dll", "getaddrinfo", reinterpret_cast<void*>(hGetaddrinfo), oGetaddrinfo);
            ok &= Imports::Hook("ws2_32.dll", "gethostbyname", reinterpret_cast<void*>(hGethostbyname), oGethostbyname, kOrdinalGethostbyname);
            ok &= Imports::Hook("ws2_32.dll", "connect", reinterpret_cast<void*>(hConnect), oConnect, kOrdinalConnect);
            ok &= Imports::Hook("ws2_32.dll", "sendto", reinterpret_cast<void*>(hSendto), oSendto, kOrdinalSendto);
            spdlog::info(ok ? "Offline: online play blocked" : "Offline: some network imports were not found");
        }
    }

    namespace WideHud
    {
        constexpr int kHalfRangePixels = 4096;
        constexpr float kStockSteps = 8.0f;
        constexpr float kWideSteps = 4.0f;
        constexpr int kCreateVertexShaderSlot = 12;
        constexpr std::uint32_t kDxbcMagic = 0x43425844;

        std::atomic<float> steps{ kStockSteps };
        SafetyHookMid panelWriter;
        SafetyHookMid spriteWriter;
        PFN_D3D11_CREATE_DEVICE oD3D11CreateDevice = nullptr;
        using CreateVertexShader_t = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader**);
        CreateVertexShader_t oCreateVertexShader = nullptr;

        namespace Checksum
        {
            constexpr std::uint32_t kShifts[64] = {
                7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };

            void Transform(std::uint32_t state[4], const std::uint8_t* block)
            {
                std::uint32_t words[16];
                std::memcpy(words, block, sizeof(words));
                std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
                for (int i = 0; i < 64; ++i) {
                    std::uint32_t f;
                    int g;
                    if (i < 16) { f = (b & c) | (~b & d); g = i; }
                    else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
                    else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
                    else { f = c ^ (b | ~d); g = (7 * i) % 16; }
                    const auto sine = static_cast<std::uint32_t>(std::fabs(std::sin(double(i + 1))) * 4294967296.0);
                    f += a + sine + words[g];
                    a = d; d = c; c = b;
                    b += std::rotl(f, int(kShifts[i]));
                }
                state[0] += a; state[1] += b; state[2] += c; state[3] += d;
            }

            void Compute(const std::vector<std::uint8_t>& code, std::uint32_t out[4])
            {
                std::uint32_t state[4] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476 };
                const std::uint8_t* body = code.data() + 20;
                const size_t size = code.size() - 20;
                const size_t full = size - size % 64;
                for (size_t i = 0; i < full; i += 64) Transform(state, body + i);
                const size_t rest = size - full;
                const std::uint32_t bits = std::uint32_t(size * 8);
                const std::uint32_t tail = (bits >> 2) | 1;
                std::uint8_t block[64]{};
                if (rest >= 56) {
                    std::memcpy(block, body + full, rest);
                    block[rest] = 0x80;
                    Transform(state, block);
                    std::memset(block, 0, sizeof(block));
                    std::memcpy(block, &bits, 4);
                } else {
                    std::memcpy(block, &bits, 4);
                    std::memcpy(block + 4, body + full, rest);
                    block[4 + rest] = 0x80;
                }
                std::memcpy(block + 60, &tail, 4);
                Transform(state, block);
                std::memcpy(out, state, 16);
            }

            bool Matches(const std::vector<std::uint8_t>& code)
            {
                std::uint32_t sum[4];
                Compute(code, sum);
                return std::memcmp(sum, code.data() + 4, 16) == 0;
            }

            void Sign(std::vector<std::uint8_t>& code)
            {
                std::uint32_t sum[4];
                Compute(code, sum);
                std::memcpy(code.data() + 4, sum, 16);
            }
        }

        bool WidenRange(std::vector<std::uint8_t>& code)
        {
            using Literal = std::array<float, 4>;
            constexpr Literal kPositionScale{ 1.0f / kStockSteps, 1.0f / kStockSteps, 0.0f, 0.0f };
            constexpr Literal kTextureScale{ 1.0f / 4096.0f, 1.0f / 4096.0f, 0.0f, 0.0f };
            constexpr Literal kWideScale{ 1.0f / kWideSteps, 1.0f / kWideSteps, 0.0f, 0.0f };
            std::uint32_t magic;
            if (code.size() < 64 || code.size() % 4) return false;
            std::memcpy(&magic, code.data(), sizeof(magic));
            if (magic != kDxbcMagic) return false;
            auto count = [&](const Literal& literal, std::size_t& at) {
                int hits = 0;
                for (std::size_t i = 32; i + sizeof(literal) <= code.size(); i += 4)
                    if (!std::memcmp(code.data() + i, literal.data(), sizeof(literal))) { at = i; ++hits; }
                return hits;
            };
            std::size_t position = 0;
            std::size_t texture = 0;
            if (count(kPositionScale, position) != 1 || count(kTextureScale, texture) != 1 || !Checksum::Matches(code)) return false;
            std::memcpy(code.data() + position, kWideScale.data(), sizeof(kWideScale));
            Checksum::Sign(code);
            return true;
        }

        HRESULT STDMETHODCALLTYPE hCreateVertexShader(ID3D11Device* device, const void* bytecode, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11VertexShader** shader)
        {
            if (bytecode && size)
            {
                auto begin = static_cast<const std::uint8_t*>(bytecode);
                std::vector<std::uint8_t> code(begin, begin + size);
                if (WidenRange(code))
                {
                    HRESULT result = oCreateVertexShader(device, code.data(), code.size(), linkage, shader);
                    if (SUCCEEDED(result))
                    {
                        steps = kWideSteps;
                        spdlog::info("Wide HUD: menu shader widened to {} px", kHalfRangePixels * 2);
                        return result;
                    }
                    spdlog::error("Wide HUD: widened shader rejected ({:#x})", unsigned(result));
                }
            }
            return oCreateVertexShader(device, bytecode, size, linkage, shader);
        }

        HRESULT WINAPI hD3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT levelCount, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
        {
            HRESULT result = oD3D11CreateDevice(adapter, type, software, flags, levels, levelCount, sdk, device, level, context);
            if (FAILED(result) || !device || !*device) return result;
            auto slot = &(*reinterpret_cast<void***>(*device))[kCreateVertexShaderSlot];
            if (*slot == reinterpret_cast<void*>(hCreateVertexShader)) return result;
            DWORD old;
            VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
            oCreateVertexShader = reinterpret_cast<decltype(oCreateVertexShader)>(*slot);
            *slot = reinterpret_cast<void*>(hCreateVertexShader);
            VirtualProtect(slot, sizeof(void*), old, &old);
            return result;
        }

        void Install()
        {
            if (Config::width <= kHalfRangePixels) return;
            auto panel = Memory::PatternScan(g_exe, "F3 0F 10 35 ?? ?? ?? ?? 0F 29 7C 24 30 0F 28 FC F3 0F 59 B9 80 00 00 00");
            auto sprite = Memory::PatternScan(g_exe, "F3 0F 10 3D ?? ?? ?? ?? 44 0F 29 44 24 10 45 0F 57 C0");
            if (!panel || !sprite)
            {
                spdlog::error("Wide HUD: pattern not found");
                return;
            }
            if (!Imports::Hook("d3d11.dll", "D3D11CreateDevice", reinterpret_cast<void*>(hD3D11CreateDevice), oD3D11CreateDevice)) return;
            constexpr int kLoadLength = 8;
            panelWriter = safetyhook::create_mid(panel + kLoadLength, [](SafetyHookContext& ctx) { ctx.xmm6.f32[0] = steps; });
            spriteWriter = safetyhook::create_mid(sprite + kLoadLength, [](SafetyHookContext& ctx) { ctx.xmm7.f32[0] = steps; });
            spdlog::info("Wide HUD: hooked at {:p} and {:p}", static_cast<void*>(panel + kLoadLength), static_cast<void*>(sprite + kLoadLength));
        }
    }

    namespace Display
    {
        constexpr std::uint32_t kBorderlessMode = 2;

        struct ModeDesc
        {
            std::uint32_t width, height, refreshNumerator, refreshDenominator, format, scanline, scaling;
        };

        ModeDesc wanted{};
        SafetyHookMid setMode;

        void Install()
        {
            auto site = Memory::PatternScan(g_exe, "48 8B F1 49 8B D9 48 8B CA 41 8B F8 4C 8B F2 E8 ?? ?? ?? ?? 33 D2 8B CA 84 C0 0F 94 C1 89 4E 2C");
            if (!site)
            {
                spdlog::error("Display mode: pattern not found, unsupported game version");
                return;
            }
            setMode = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                auto requested = *reinterpret_cast<const ModeDesc*>(ctx.r9);
                static std::once_flag logged;
                std::call_once(logged, [&] { spdlog::info("Display mode: {} {}x{} -> {}x{}", std::uint32_t(ctx.r8), requested.width, requested.height, Config::width, Config::height); });
                wanted = requested;
                wanted.width = Config::width;
                wanted.height = Config::height;
                ctx.r9 = reinterpret_cast<std::uintptr_t>(&wanted);
                if (Config::borderless) ctx.r8 = kBorderlessMode;
            });
            spdlog::info("Display mode: hooked at {:p}", static_cast<void*>(site));
        }
    }

    namespace Camera
    {
        SafetyHookMid view;

        float Widen(float fovY)
        {
            float scale = Config::fov;
            if (Config::aspectRatio) scale *= std::max(1.0f, kNativeAspect * Config::height / Config::width);
            return scale == 1.0f ? fovY : 2.0f * std::atan(std::tan(fovY * 0.5f) * scale);
        }

        void Install()
        {
            auto site = Memory::PatternScan(g_exe, "8B 42 50 4C 8B C2 89 41 50");
            if (!site)
            {
                spdlog::error("FOV: pattern not found");
                return;
            }
            view = safetyhook::create_mid(site + 3, [](SafetyHookContext& ctx) {
                float fovY = std::bit_cast<float>(std::uint32_t(ctx.rax));
                ctx.rax = std::bit_cast<std::uint32_t>(Widen(fovY));
            });
            spdlog::info("FOV: hooked at {:p}", static_cast<void*>(site + 3));
        }
    }

    namespace Hud
    {
        constexpr int kStretchType = 110;
        constexpr int kCoverType = 120;

        struct Rect
        {
            float x, y, width, height;
        };

        SafetyHookInline draw;
        SafetyHookMid layout;
        SafetyHookMid store;
        thread_local int depth = 0;
        thread_local std::uintptr_t currentCanvas = 0;
        thread_local float inherited = 0.0f;
        thread_local Rect box;
        thread_local float offset;

        const char* ClassName(std::uintptr_t object)
        {
            constexpr int kTypeDescriptor = 3;
            constexpr std::size_t kName = 0x10;
            auto vtable = *reinterpret_cast<const std::uint32_t* const* const*>(object);
            return reinterpret_cast<const char*>(g_exe) + vtable[-1][kTypeDescriptor] + kName;
        }

        bool TracksWorld(std::uintptr_t dialog)
        {
            static constexpr const char* kMarkers[] = { "DlgTargettingSite@", "DlgFEEnemyGauge@", "DlgFloatingPCGauge@" };
            const char* name = ClassName(dialog);
            return std::any_of(std::begin(kMarkers), std::end(kMarkers), [&](const char* marker) { return std::strstr(name, marker); });
        }

        bool IsWholeScreen(const Rect& rect)
        {
            return std::abs(rect.width - Config::width) < 1.0f && std::abs(rect.height - Config::height) < 1.0f;
        }

        std::uintptr_t DrawDialog(std::uintptr_t dialog, std::uintptr_t canvas)
        {
            ++depth;
            currentCanvas = canvas;
            auto result = draw.unsafe_call<std::uintptr_t>(dialog, canvas);
            --depth;
            return result;
        }

        float InheritedShift(float center)
        {
            constexpr std::size_t kGetTransform = 0x90 / sizeof(void*);
            constexpr int kTranslateX = 12;
            using GetTransform_t = void(*)(std::uintptr_t, float*);
            alignas(16) float matrix[16]{};
            (*reinterpret_cast<GetTransform_t**>(currentCanvas))[kGetTransform](currentCanvas, matrix);
            return std::abs(matrix[kTranslateX] - center) < 1.0f ? center : 0.0f;
        }

        void Install()
        {
            if (Config::ultrawideEdges || Config::width <= Config::height * kNativeAspect) return;
            auto drawSite = Memory::PatternScan(g_exe, "4C 8B DC 55 56 41 56 49 8D AB C8 F9 FF FF 48 81 EC 20 07 00 00");
            auto entry = Memory::PatternScan(g_exe, "40 55 53 56 57 41 55 48 8D 6C 24 ?? 48 81 EC ?? ?? ?? ?? 48 8B 01 4C 8B EA");
            auto result = Memory::PatternScan(g_exe, "48 8B 87 ?? ?? ?? ?? B2 01 0F 10 44 24 20 48 8B CE 41 0F 11 04 04");
            auto types = Memory::PatternScan(g_exe, "41 83 FF 6E 74 ?? 41 83 FF 78 74");
            if (!drawSite || !entry || !result || !types)
            {
                spdlog::error("HUD: pattern not found");
                return;
            }
            draw = safetyhook::create_inline(drawSite, DrawDialog);
            layout = safetyhook::create_mid(entry, [](SafetyHookContext& ctx) {
                const Rect& rect = *reinterpret_cast<const Rect*>(ctx.rdx);
                if (!IsWholeScreen(rect)) return;
                box = { rect.x, rect.y, rect.height * kNativeAspect, rect.height };
                offset = (rect.width - box.width) * 0.5f;
                inherited = depth > 1 ? InheritedShift(offset) : 0.0f;
                if (depth != 1) offset = depth == 2 && TracksWorld(ctx.rcx) ? -offset : 0.0f;
                ctx.rdx = reinterpret_cast<std::uintptr_t>(&box);
            });
            store = safetyhook::create_mid(result, [](SafetyHookContext& ctx) {
                if (ctx.r13 != reinterpret_cast<std::uintptr_t>(&box)) return;
                auto corners = reinterpret_cast<float*>(ctx.rsp + 0x20);
                int type = int(ctx.r15);
                float full = Config::width / box.width;
                bool fillsWidth = type == kStretchType || type == kCoverType;
                float scaleY = type == kCoverType ? full : 1.0f;
                for (int i = 0; i < 4; i += 2)
                {
                    corners[i] = fillsWidth ? corners[i] * full - inherited : corners[i] + offset;
                    corners[i + 1] *= scaleY;
                }
            });
            spdlog::info("HUD: hooked at {:p}, {:p} and {:p}", static_cast<void*>(drawSite), static_cast<void*>(entry), static_cast<void*>(result));
        }
    }

    namespace Intro
    {
        void Install()
        {
            if (!Config::skipIntro) return;
            auto logo = Memory::PatternScan(g_exe, "BA 01 00 00 00 8D 4A 3B E8 ?? ?? ?? ?? C7 43 10 04 00 00 00");
            if (!logo)
            {
                spdlog::error("Intro: pattern not found");
                return;
            }
            constexpr std::uint32_t kStepAfterLogo = 5;
            static constexpr std::uint8_t kNop5[] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };
            Memory::PatchBytes(logo + 8, reinterpret_cast<const char*>(kNop5), sizeof(kNop5));
            Memory::Write(logo + 16, kStepAfterLogo);
            spdlog::info("Intro: skipped at {:p}", static_cast<void*>(logo + 8));
        }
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

    void InstallGameHooks()
    {
        Offline::StartOffline();
        Offline::SkipNotice();
        Display::Install();
        Camera::Install();
        if (Config::aspectRatio) Hud::Install();
        WideHud::Install();
        Intro::Install();
    }

    decltype(&SetProcessDPIAware) oSetProcessDPIAware = nullptr;

    BOOL WINAPI hSetProcessDPIAware()
    {
        static std::once_flag installed;
        std::call_once(installed, InstallGameHooks);
        return oSetProcessDPIAware();
    }

    void Start()
    {
        StartLog();
        SetProcessDPIAware();
        Config::Load();
        Window::FitConfigToMonitor();
        Offline::Install();
        Imports::Hook("user32.dll", "SetWindowPos", reinterpret_cast<void*>(Window::hSetWindowPos), Window::oSetWindowPos);
        Imports::Hook("user32.dll", "SetProcessDPIAware", reinterpret_cast<void*>(hSetProcessDPIAware), oSetProcessDPIAware);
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
