#include "stdafx.h"
#include "helper.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d11.h>
#include <dxgi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

namespace fs = std::filesystem;

namespace
{
    HMODULE thisModule = nullptr;
    HMODULE exeModule = GetModuleHandleW(nullptr);
    constexpr char kName[] = "DMCHD_ARFix";
    constexpr float kWide = 16.0f / 9.0f;
    constexpr float kStandard = 4.0f / 3.0f;

    enum class Game { Launcher, Dmc1, Dmc2, Dmc3, Other };

    Game DetectGame()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        const std::wstring exe = fs::path(path).filename().wstring();
        if (_wcsicmp(exe.c_str(), L"dmcLauncher.exe") == 0) return Game::Launcher;
        if (_wcsicmp(exe.c_str(), L"dmc1.exe") == 0) return Game::Dmc1;
        if (_wcsicmp(exe.c_str(), L"dmc2.exe") == 0) return Game::Dmc2;
        if (_wcsicmp(exe.c_str(), L"dmc3.exe") == 0) return Game::Dmc3;
        return Game::Other;
    }

    template <typename T = uint8_t>
    T* RipTarget(uint8_t* instruction, int displacementOffset, int length)
    {
        return reinterpret_cast<T*>(instruction + length + *reinterpret_cast<const int32_t*>(instruction + displacementOffset));
    }

    uint8_t* FindUnique(const char* pattern)
    {
        const auto sites = Memory::PatternScanAll(exeModule, pattern);
        return sites.size() == 1 ? sites.front() : nullptr;
    }

    void** FindImport(const char* dll, const char* function)
    {
        auto* base = reinterpret_cast<uint8_t*>(exeModule);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp)
        {
            if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dll) != 0 || !imp->OriginalFirstThunk)
                continue;
            auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
            auto* slots = reinterpret_cast<void**>(base + imp->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++slots)
            {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                    continue;
                const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                if (std::strcmp(byName->Name, function) == 0)
                    return slots;
            }
        }
        return nullptr;
    }

    template <typename T>
    bool HookImport(const char* dll, const char* function, T detour, void** original)
    {
        void** slot = FindImport(dll, function);
        if (!slot)
            return false;
        DWORD protect = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protect))
            return false;
        *original = *slot;
        *slot = reinterpret_cast<void*>(detour);
        VirtualProtect(slot, sizeof(void*), protect, &protect);
        return true;
    }

    std::vector<uint8_t*> DataSections()
    {
        std::vector<uint8_t*> ranges;
        auto* base = reinterpret_cast<uint8_t*>(exeModule);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
        const auto* section = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
            if (std::memcmp(section->Name, ".data", 6) == 0)
            {
                ranges.push_back(base + section->VirtualAddress);
                ranges.push_back(base + section->VirtualAddress + section->Misc.VirtualSize);
            }
        return ranges;
    }

    namespace Config
    {
        int width = 0;
        int height = 0;
        bool widenView = true;
        bool fitMovies = true;
        bool removeLetterbox = true;
        bool fillMenus = true;
        bool fixScreenEffects = true;
        bool centerLauncher = true;
        bool dmc2HudCenter = true;

        void ReadFlag(inipp::Ini<char>::Section& section, const char* key, bool& flag)
        {
            std::string value;
            if (!inipp::get_value(section, key, value))
                return;
            std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            flag = !(value == "0" || value == "false" || value == "off" || value == "no");
        }

        void Load()
        {
            wchar_t path[MAX_PATH]{};
            GetModuleFileNameW(thisModule, path, MAX_PATH);
            std::ifstream file(fs::path(path).replace_extension(".ini"));
            if (!file)
                return;
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            inipp::get_value(ini.sections["Resolution"], "Width", width);
            inipp::get_value(ini.sections["Resolution"], "Height", height);
            auto& features = ini.sections["Features"];
            ReadFlag(features, "WidenView", widenView);
            ReadFlag(features, "FitMovies", fitMovies);
            ReadFlag(features, "RemoveLetterbox", removeLetterbox);
            ReadFlag(features, "FillMenus", fillMenus);
            ReadFlag(features, "FixScreenEffects", fixScreenEffects);
            ReadFlag(features, "CenterLauncher", centerLauncher);
            ReadFlag(features, "Dmc2HudCenter", dmc2HudCenter);
        }
    }

    namespace Screen
    {
        int width = 1280;
        int height = 800;
        RECT monitor{};

        float Aspect()
        {
            return float(width) / float(height);
        }

        bool Narrow()
        {
            return Aspect() < kWide;
        }

        void Resolve()
        {
            POINT origin{};
            MONITORINFO info{ sizeof(info) };
            GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &info);
            monitor = info.rcMonitor;
            const int monitorWidth = monitor.right - monitor.left;
            const int monitorHeight = monitor.bottom - monitor.top;
            width = Config::width > 0 ? Config::width : monitorWidth;
            height = Config::height > 0 ? Config::height : monitorHeight;
            const double fit = std::min({ 1.0, double(monitorWidth) / width, double(monitorHeight) / height });
            if (fit < 1.0)
            {
                width = std::max(1, int(std::lround(width * fit)));
                height = std::max(1, int(std::lround(height * fit)));
            }
            spdlog::info("Screen {}x{} on a {}x{} monitor", width, height, monitorWidth, monitorHeight);
        }
    }

    namespace Options
    {
        struct Display { int32_t width, height; uint8_t fullscreen, borderless, antiAliasing; };

        Display* Find(int width, int height)
        {
            const auto ranges = DataSections();
            std::vector<Display*> found;
            for (size_t r = 0; r + 1 < ranges.size(); r += 2)
                for (uint8_t* p = ranges[r]; p + sizeof(Display) <= ranges[r + 1]; p += 4)
                {
                    auto* d = reinterpret_cast<Display*>(p);
                    if (d->width == width && d->height == height && d->fullscreen <= 1 && d->borderless <= 1 && d->antiAliasing <= 1)
                        found.push_back(d);
                }
            return found.size() == 1 ? found.front() : nullptr;
        }

        int32_t* RenderCopy(const void* field)
        {
            std::vector<int32_t*> found;
            for (uint8_t* site : Memory::PatternScanAll(exeModule, "48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 05"))
            {
                uint8_t* object = RipTarget(site, 3, 7);
                uint8_t* getter = RipTarget(site + 7, 1, 5);
                if (getter[0] != 0x8B || getter[1] != 0x81 || getter[6] != 0xC3)
                    continue;
                if (object + *reinterpret_cast<int32_t*>(getter + 2) == field)
                    found.push_back(RipTarget<int32_t>(site + 12, 2, 6));
            }
            return found.size() == 1 ? found.front() : nullptr;
        }

        void Override(int requestedWidth, int requestedHeight)
        {
            Display* display = Find(requestedWidth, requestedHeight);
            if (!display)
            {
                spdlog::error("Display options {}x{} not found; render size left to the game", requestedWidth, requestedHeight);
                return;
            }
            int32_t* renderWidth = RenderCopy(&display->width);
            int32_t* renderHeight = RenderCopy(&display->height);
            if (renderWidth && renderHeight)
            {
                *renderWidth = Screen::width;
                *renderHeight = Screen::height;
            }
            display->width = Screen::width;
            display->height = Screen::height;
            display->fullscreen = 0;
            display->borderless = 1;
            spdlog::info("Display options set to {}x{} borderless", Screen::width, Screen::height);
        }
    }

    namespace Window
    {
        HWND game = nullptr;
        constexpr DWORD kStyle = WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        decltype(&CreateWindowExW) createWindow = &CreateWindowExW;
        decltype(&SetWindowLongW) setWindowLong = &SetWindowLongW;
        decltype(&SetWindowPos) setWindowPos = &SetWindowPos;

        void Place(HWND hwnd)
        {
            SetWindowLongPtrW(hwnd, GWL_STYLE, (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) | kStyle);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, 0);
            SetWindowPos(hwnd, HWND_TOP, Screen::monitor.left, Screen::monitor.top, Screen::width, Screen::height,
                SWP_FRAMECHANGED | SWP_NOACTIVATE);
        }

        HWND WINAPI CreateWindowExHook(DWORD exStyle, LPCWSTR className, LPCWSTR title, DWORD style, int x, int y,
            int w, int h, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
        {
            const bool topLevel = !parent && !(style & WS_CHILD) && !game;
            if (topLevel)
            {
                spdlog::info("Game window {}x{} -> borderless {}x{}", w, h, Screen::width, Screen::height);
                Options::Override(w, h);
                exStyle = 0;
                style = (style & WS_VISIBLE) | kStyle;
                x = Screen::monitor.left;
                y = Screen::monitor.top;
                w = Screen::width;
                h = Screen::height;
            }
            HWND hwnd = createWindow(exStyle, className, title, style, x, y, w, h, parent, menu, instance, param);
            if (topLevel)
                game = hwnd;
            return hwnd;
        }

        LONG WINAPI SetWindowLongHook(HWND hwnd, int index, LONG value)
        {
            if (hwnd == game && index == GWL_STYLE)
                value = (value & WS_VISIBLE) | kStyle;
            else if (hwnd == game && index == GWL_EXSTYLE)
                value = 0;
            return setWindowLong(hwnd, index, value);
        }

        BOOL WINAPI SetWindowPosHook(HWND hwnd, HWND after, int x, int y, int w, int h, UINT flags)
        {
            if (hwnd == game)
            {
                x = Screen::monitor.left;
                y = Screen::monitor.top;
                w = Screen::width;
                h = Screen::height;
                flags &= ~(SWP_NOSIZE | SWP_NOMOVE);
            }
            return setWindowPos(hwnd, after, x, y, w, h, flags);
        }

        void Install()
        {
            const bool ok = HookImport("USER32.dll", "CreateWindowExW", &CreateWindowExHook, reinterpret_cast<void**>(&createWindow))
                && HookImport("USER32.dll", "SetWindowLongW", &SetWindowLongHook, reinterpret_cast<void**>(&setWindowLong))
                && HookImport("USER32.dll", "SetWindowPos", &SetWindowPosHook, reinterpret_cast<void**>(&setWindowPos));
            if (!ok)
                spdlog::error("Window imports not found; window size left to the game");
        }
    }

    namespace Scene
    {
        constexpr int kGraceFrames = 15;
        std::atomic<int> signals{ 0 };
        bool active = false;
        int quietFrames = 0;

        void Signal()
        {
            ++signals;
        }

        void Update()
        {
            const bool rendered = signals.exchange(0) > 0;
            quietFrames = rendered ? 0 : quietFrames + 1;
            if (rendered)
                active = true;
            else if (quietFrames > kGraceFrames)
                active = false;
        }

        bool MenuLayout()
        {
            return Config::fillMenus && !active;
        }
    }

    namespace Gs
    {
        constexpr float kCenter = 2048.0f;
        constexpr float kHalfWidthWide = 1024.0f / 3.0f;
        constexpr float kHalfHeight = 112.0f;

        void HalfExtents(bool fillStandard, float& halfWidth, float& halfHeight)
        {
            const float aspect = Screen::Aspect();
            const float widthPerHeight = aspect * (kHalfWidthWide / kHalfHeight) / kWide;
            const float standardHalfWidth = kHalfHeight * std::max(1.0f, kStandard / aspect) * widthPerHeight;
            halfWidth = fillStandard ? standardHalfWidth : std::max(standardHalfWidth, kHalfWidthWide);
            halfHeight = halfWidth / widthPerHeight;
        }
    }

    namespace Dmc3Screen
    {
        struct Vec4 { float x, y, z, w; };
        Vec4* scale = nullptr;
        Vec4* offset = nullptr;

        bool Matches(const Vec4& v, const Vec4& expected)
        {
            return std::fabs(v.x - expected.x) < 1e-6f && std::fabs(v.y - expected.y) < 1e-6f && v.z == expected.z && v.w == expected.w;
        }

        bool Find()
        {
            const Vec4 stockScale{ 0.75f / 256.0f, 1.0f / Gs::kHalfHeight, 1.0f, 1.0f };
            const Vec4 stockOffset{ -Gs::kCenter * stockScale.x, -Gs::kCenter * stockScale.y, 0.0f, 0.0f };
            const auto ranges = DataSections();
            std::vector<Vec4*> found;
            for (size_t r = 0; r + 1 < ranges.size(); r += 2)
            {
                auto* p = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(ranges[r]) + 15) & ~uintptr_t(15));
                for (; p + 3 * sizeof(Vec4) <= ranges[r + 1]; p += sizeof(Vec4))
                {
                    auto* v = reinterpret_cast<Vec4*>(p);
                    if (Matches(v[0], stockScale) && Matches(v[2], stockOffset))
                        found.push_back(v);
                }
            }
            if (found.size() != 1)
                return false;
            scale = found.front();
            offset = scale + 2;
            return true;
        }

        void Update()
        {
            if (!scale)
                return;
            float halfWidth = 0, halfHeight = 0;
            Gs::HalfExtents(Scene::MenuLayout(), halfWidth, halfHeight);
            scale->x = 1.0f / halfWidth;
            scale->y = 1.0f / halfHeight;
            offset->x = -Gs::kCenter * scale->x;
            offset->y = -Gs::kCenter * scale->y;
        }

        SafetyHookMid camera;

        void CameraBuilt(SafetyHookContext&)
        {
            Scene::Signal();
        }

        bool WatchCamera()
        {
            uint8_t* site = FindUnique("0F B6 B9 48 02 00 00 48 8B D9 0F 29 74 24 20 F3 0F 10 35 ?? ?? ?? ?? F3 0F 11 89 C0 01 00 00");
            if (!site)
                return false;
            camera = safetyhook::create_mid(site + 23, CameraBuilt);
            return bool(camera);
        }
    }

    namespace Dmc1Screen
    {
        constexpr float kStockScaleX = 0.75f / 256.0f;
        std::vector<uint8_t*> scaleX, scaleY;
        std::atomic<float> halfWidth{ Gs::kHalfWidthWide }, halfHeight{ Gs::kHalfHeight };
        std::atomic<bool> ready{ false };
        bool menuLayout = false;

        void SetLayout(bool menus)
        {
            float width = 0, height = 0;
            Gs::HalfExtents(menus, width, height);
            const float x = 1.0f / width, y = -1.0f / height;
            for (uint8_t* site : scaleX)
                Memory::PatchBytes(site + 4, reinterpret_cast<const char*>(&x), sizeof(x));
            for (uint8_t* site : scaleY)
                Memory::PatchBytes(site + 6, reinterpret_cast<const char*>(&y), sizeof(y));
            halfWidth = width;
            halfHeight = height;
            menuLayout = menus;
        }

        bool Patch()
        {
            scaleX = Memory::PatternScanAll(exeModule, "C7 44 24 20 00 00 40 3B");
            scaleY = Memory::PatternScanAll(exeModule, "C7 05 ?? ?? ?? ?? 25 49 12 BC");
            if (scaleX.empty() || scaleY.empty())
                return false;
            SetLayout(Scene::MenuLayout());
            ready = true;
            return true;
        }

        void Update()
        {
            if (ready && Scene::MenuLayout() != menuLayout)
                SetLayout(Scene::MenuLayout());
        }

        SafetyHookMid projection;

        void FitProjection(SafetyHookContext& ctx)
        {
            Scene::Signal();
            if (!Config::widenView)
                return;
            ctx.xmm0.f32[0] *= std::min(1.0f, kWide / Screen::Aspect());
            ctx.xmm10.f32[0] *= std::min(1.0f, Screen::Aspect() / kWide);
        }

        bool HookProjection()
        {
            uint8_t* site = FindUnique(
                "F3 0F 59 05 ?? ?? ?? ?? 0F 11 8B E0 00 00 00 66 0F 6F 0D ?? ?? ?? ?? 0F 11 8B 00 01 00 00 0F 28 CA F3 0F 11 83 D0 00 00 00");
            if (!site)
                return false;
            projection = safetyhook::create_mid(site + 33, FitProjection);
            return bool(projection);
        }

        constexpr uint64_t kTexturedFlag = 0x100;
        constexpr int kQuadCorners = 4;
        SafetyHookMid fullScreenQuads;

        void WidenFullScreenQuad(SafetyHookContext& ctx)
        {
            if (ctx.r9 != kQuadCorners)
                return;
            auto* vertices = reinterpret_cast<float*>(ctx.r8);
            const size_t stride = (ctx.rdx & kTexturedFlag) ? 6 : 4;
            float left = vertices[0], right = vertices[0], top = vertices[1], bottom = vertices[1];
            for (size_t i = 1; i < kQuadCorners; ++i)
            {
                left = std::min(left, vertices[i * stride]);
                right = std::max(right, vertices[i * stride]);
                bottom = std::min(bottom, vertices[i * stride + 1]);
                top = std::max(top, vertices[i * stride + 1]);
            }
            const float edge = Gs::kHalfWidthWide - 1.0f;
            if (left > -edge || right < edge || bottom > -Gs::kHalfHeight || top < Gs::kHalfHeight)
                return;
            const float growX = std::max(1.0f, halfWidth / Gs::kHalfWidthWide);
            const float growY = std::max(1.0f, halfHeight / Gs::kHalfHeight);
            for (size_t i = 0; i < kQuadCorners; ++i)
            {
                vertices[i * stride] *= growX;
                vertices[i * stride + 1] *= growY;
            }
        }

        bool WidenFullScreenEffects()
        {
            uint8_t* site = FindUnique("45 85 C9 0F 84 ?? ?? ?? ?? 55 57 41 56 48 83 EC 40");
            if (!site)
                return false;
            fullScreenQuads = safetyhook::create_mid(site, WidenFullScreenQuad);
            return bool(fullScreenQuads);
        }
    }

    namespace Dmc2Ui
    {
        std::atomic<float*> scale{ nullptr };
        float* matrix = nullptr;
        float stockScale = 1.0f;
        float stockMatrix[2]{ 1.0f, 1.0f };
        float written = -1.0f;

        bool Find()
        {
            uint8_t* read = FindUnique("F3 0F 10 1D ?? ?? ?? ?? 66 0F 6E C0 F3 0F 5E DA");
            uint8_t* store = FindUnique("0F 29 1D ?? ?? ?? ?? 66 0F 6F 1D ?? ?? ?? ?? 0F 14 D5");
            if (!read || !store)
                return false;
            matrix = RipTarget<float>(store, 3, 7);
            scale.store(RipTarget<float>(read, 4, 8));
            return true;
        }

        void Update()
        {
            float* uiScale = scale.load();
            if (!uiScale || matrix[0] == 0.0f || !Screen::Narrow())
                return;
            if (*uiScale != written)
            {
                stockScale = *uiScale;
                stockMatrix[0] = matrix[0];
                stockMatrix[1] = matrix[5];
            }
            const float wanted = Scene::MenuLayout() ? 1.0f : stockScale;
            if (*uiScale == wanted)
                return;
            Memory::PatchBytes(reinterpret_cast<uint8_t*>(uiScale), reinterpret_cast<const char*>(&wanted), sizeof(wanted));
            written = wanted;
            matrix[0] = stockMatrix[0] * wanted / stockScale;
            matrix[5] = stockMatrix[1] * wanted / stockScale;
        }
    }

    namespace Dmc2Hud
    {
        constexpr int kSpriteVertices = 6;
        constexpr size_t kVertexFloats = 8;
        SafetyHookMid flush;
        float** matrixTable = nullptr;
        int* matrixIndex = nullptr;
        int* vertexCount = nullptr;
        float** batchStart = nullptr;

        void CenterSprite(SafetyHookContext&)
        {
            if (*vertexCount != kSpriteVertices || !*batchStart || matrixTable[*matrixIndex] != Dmc2Ui::matrix)
                return;
            const float screenEdge = Screen::Aspect() / kStandard;
            const float wideEdge = kWide / kStandard;
            if (screenEdge <= wideEdge)
                return;
            float* vertices = *batchStart;
            float left = vertices[0], right = vertices[0];
            for (int i = 1; i < kSpriteVertices; ++i)
            {
                left = std::min(left, vertices[i * kVertexFloats]);
                right = std::max(right, vertices[i * kVertexFloats]);
            }
            const float shift = right < -wideEdge ? screenEdge - wideEdge : left > wideEdge ? wideEdge - screenEdge : 0.0f;
            for (int i = 0; shift != 0.0f && i < kSpriteVertices; ++i)
                vertices[i * kVertexFloats] += shift;
        }

        bool Install()
        {
            if (!Dmc2Ui::matrix)
                return false;
            const auto tables = Memory::PatternScanAll(exeModule, "48 8D 05 ?? ?? ?? ?? 83 E1 01 48 89 0D ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 48 8B 0C C8");
            uint8_t* site = FindUnique(
                "44 8B 05 ?? ?? ?? ?? 89 1D ?? ?? ?? ?? 48 C7 05 ?? ?? ?? ?? 00 00 00 00 8B 15 ?? ?? ?? ?? 8B CB 83 E2 07 E8 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 48 8B 5C 24 20 48 89 05");
            if (tables.empty() || !site)
                return false;
            matrixTable = RipTarget<float*>(tables.front(), 3, 7);
            matrixIndex = RipTarget<int>(tables.front() + 17, 2, 6);
            for (uint8_t* table : tables)
                if (RipTarget<float*>(table, 3, 7) != matrixTable || RipTarget<int>(table + 17, 2, 6) != matrixIndex)
                    return false;
            vertexCount = RipTarget<int>(site, 3, 7);
            batchStart = RipTarget<float*>(site + 52, 3, 7);
            flush = safetyhook::create_mid(site + 24, CenterSprite);
            return bool(flush);
        }
    }

    namespace Swap
    {
        constexpr int kPresent = 8, kSetFullscreenState = 10, kResizeBuffers = 13, kDrawIndexed = 12, kSetViewports = 44;
        struct Hook
        {
            SafetyHookInline code;
            void* original = nullptr;
            explicit operator bool() const { return original != nullptr; }

            template <typename R, typename... Args>
            R Call(Args... args) const { return reinterpret_cast<R(STDMETHODCALLTYPE*)(Args...)>(original)(args...); }
        };

        Hook present, setFullscreen, resizeBuffers, setViewports, drawIndexed;
        std::atomic<int> bufferWidth{ 0 }, bufferHeight{ 0 };
        bool launcher = false;
        bool indexedDrawsAreScene = false;
        decltype(&D3D11CreateDeviceAndSwapChain) createDevice = &D3D11CreateDeviceAndSwapChain;

        bool IsArmHost()
        {
            using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
            auto isWow64Process2 = reinterpret_cast<IsWow64Process2Fn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
            USHORT processMachine = 0, nativeMachine = 0;
            return isWow64Process2 && isWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine) && nativeMachine == IMAGE_FILE_MACHINE_ARM64;
        }

        const bool armHost = IsArmHost();

        void Detour(void* object, int slot, void* detour, Hook& hook)
        {
            void** entry = &(*reinterpret_cast<void***>(object))[slot];
            if (!armHost)
            {
                hook.code = safetyhook::create_inline(*entry, detour);
                hook.original = hook.code ? hook.code.original<void*>() : nullptr;
                return;
            }
            DWORD protect = 0;
            if (!VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &protect))
                return;
            hook.original = *entry;
            *entry = detour;
            VirtualProtect(entry, sizeof(void*), protect, &protect);
        }

        void Remember(IDXGISwapChain* chain)
        {
            DXGI_SWAP_CHAIN_DESC desc{};
            if (SUCCEEDED(chain->GetDesc(&desc)))
            {
                bufferWidth = int(desc.BufferDesc.Width);
                bufferHeight = int(desc.BufferDesc.Height);
                spdlog::info("Back buffer {}x{}", desc.BufferDesc.Width, desc.BufferDesc.Height);
            }
        }

        HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain* chain, UINT sync, UINT flags)
        {
            Scene::Update();
            Dmc3Screen::Update();
            Dmc1Screen::Update();
            Dmc2Ui::Update();
            return present.Call<HRESULT>(chain, sync, flags);
        }

        void STDMETHODCALLTYPE DrawIndexed(ID3D11DeviceContext* context, UINT count, UINT start, INT base)
        {
            Scene::Signal();
            drawIndexed.Call<void>(context, count, start, base);
        }

        HRESULT STDMETHODCALLTYPE SetFullscreenState(IDXGISwapChain* chain, BOOL, IDXGIOutput*)
        {
            return setFullscreen.Call<HRESULT>(chain, BOOL(FALSE), static_cast<IDXGIOutput*>(nullptr));
        }

        HRESULT STDMETHODCALLTYPE ResizeBuffers(IDXGISwapChain* chain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags)
        {
            if (!launcher)
            {
                width = UINT(Screen::width);
                height = UINT(Screen::height);
            }
            const HRESULT result = resizeBuffers.Call<HRESULT>(chain, count, width, height, format, flags);
            Remember(chain);
            return result;
        }

        void STDMETHODCALLTYPE CenterLauncherViewport(ID3D11DeviceContext* context, UINT count, const D3D11_VIEWPORT* viewports)
        {
            const float width = float(bufferWidth), height = float(bufferHeight);
            if (count == 1 && viewports && width > 0 && height > 0 && viewports->TopLeftX == 0 && viewports->TopLeftY == 0
                && viewports->Width == width && viewports->Height == height)
            {
                D3D11_VIEWPORT fitted = *viewports;
                fitted.Width = std::min(width, height * kWide);
                fitted.Height = std::min(height, width / kWide);
                fitted.TopLeftX = std::floor((width - fitted.Width) * 0.5f);
                fitted.TopLeftY = std::floor((height - fitted.Height) * 0.5f);
                return setViewports.Call<void>(context, 1u, static_cast<const D3D11_VIEWPORT*>(&fitted));
            }
            setViewports.Call<void>(context, count, viewports);
        }

        HRESULT WINAPI CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
            const D3D_FEATURE_LEVEL* levels, UINT levelCount, UINT sdk, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain,
            ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
        {
            if (!launcher && desc)
            {
                spdlog::info("Swap chain requested {}x{}", desc->BufferDesc.Width, desc->BufferDesc.Height);
                desc->BufferDesc.Width = UINT(Screen::width);
                desc->BufferDesc.Height = UINT(Screen::height);
                desc->Windowed = TRUE;
                if (Window::game)
                    Window::Place(Window::game);
            }
            const HRESULT result = createDevice(adapter, type, software, flags, levels, levelCount, sdk, desc, chain, device, level, context);
            if (FAILED(result) || !chain || !*chain || !context || !*context || resizeBuffers)
                return result;
            Remember(*chain);
            Detour(*chain, kResizeBuffers, &ResizeBuffers, resizeBuffers);
            if (launcher)
            {
                Detour(*context, kSetViewports, &CenterLauncherViewport, setViewports);
                return result;
            }
            Detour(*chain, kPresent, &Present, present);
            Detour(*chain, kSetFullscreenState, &SetFullscreenState, setFullscreen);
            if (indexedDrawsAreScene)
                Detour(*context, kDrawIndexed, &DrawIndexed, drawIndexed);
            spdlog::info("Swap chain hooks {}{}", present && setFullscreen && resizeBuffers ? "installed" : "failed", armHost ? " (vtable)" : "");
            return result;
        }

        void Install()
        {
            if (!HookImport("d3d11.dll", "D3D11CreateDeviceAndSwapChain", &CreateDeviceAndSwapChain, reinterpret_cast<void**>(&createDevice)))
                spdlog::error("D3D11CreateDeviceAndSwapChain import not found; back buffer left to the game");
        }
    }

    namespace Movie
    {
        bool HasStandardPicture(std::string name)
        {
            static const char* const names[] = { "title", "titlep", "demo0", "s15_2", "s15_2s", "cg_00", "cg_00e", "cg_00u", "cg_08",
                "cg_09d", "cg_09l", "omake0", "omake2", "omake3", "new_loop" };
            static const char* const prefixes[] = { "gameover", "guro" };
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (name.size() > 1 && name.back() == 'j')
                return true;
            for (const char* prefix : prefixes)
                if (name.rfind(prefix, 0) == 0)
                    return true;
            return std::find_if(std::begin(names), std::end(names), [&](const char* n) { return name == n; }) != std::end(names);
        }

        bool PlayingStandardPicture(uintptr_t player)
        {
            constexpr size_t kSearch = 0x400;
            const auto* bytes = reinterpret_cast<const char*>(player);
            for (size_t i = 0; i + 5 <= kSearch; ++i)
            {
                if (_strnicmp(bytes + i, ".webm", 5) != 0)
                    continue;
                size_t start = i;
                while (start > 0 && bytes[start - 1] != '\\' && bytes[start - 1] != '/' && bytes[start - 1] >= ' ')
                    --start;
                return HasStandardPicture(std::string(bytes + start, i - start));
            }
            return false;
        }

        void FrameShare(float aspect, uintptr_t player, float& shareX, float& shareY)
        {
            if (aspect < kWide && PlayingStandardPicture(player))
            {
                shareY = std::min(1.0f, aspect / kStandard);
                shareX = shareY * kWide / aspect;
                return;
            }
            shareX = std::min(1.0f, kWide / aspect);
            shareY = std::min(1.0f, aspect / kWide);
        }

        float BufferAspect()
        {
            const int width = Swap::bufferWidth, height = Swap::bufferHeight;
            return width > 0 && height > 0 ? float(width) / float(height) : 0.0f;
        }

        struct Vertex { float x, y, z, u, v; };
        constexpr int kCorners = 4;
        constexpr uintptr_t kTriangleStrip = 4;
        SafetyHookMid fit;
        Vertex fitted[2][kCorners]{};
        int next = 0;

        void FitDmc3(SafetyHookContext& ctx)
        {
            const float aspect = BufferAspect();
            if (aspect <= 0.0f)
                return;
            float shareX = 1, shareY = 1;
            FrameShare(aspect, ctx.rbp, shareX, shareY);
            auto** argument = reinterpret_cast<const Vertex**>(ctx.rsp + 0x20);
            const Vertex* triangle = *argument;
            Vertex* quad = fitted[next];
            next ^= 1;
            const float corners[kCorners][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
            for (int i = 0; i < kCorners; ++i)
            {
                const float alongX = (corners[i][0] - triangle[0].x) / (triangle[1].x - triangle[0].x);
                const float alongY = (corners[i][1] - triangle[0].y) / (triangle[2].y - triangle[0].y);
                quad[i].x = corners[i][0] * shareX;
                quad[i].y = corners[i][1] * shareY;
                quad[i].z = triangle[0].z;
                quad[i].u = triangle[0].u + alongX * (triangle[1].u - triangle[0].u) + alongY * (triangle[2].u - triangle[0].u);
                quad[i].v = triangle[0].v + alongX * (triangle[1].v - triangle[0].v) + alongY * (triangle[2].v - triangle[0].v);
            }
            *argument = quad;
            ctx.r8 = kTriangleStrip;
            ctx.r9 = sizeof(Vertex) * kCorners;
        }

        void FitDmc2(SafetyHookContext& ctx)
        {
            const float aspect = BufferAspect();
            if (aspect <= 0.0f)
                return;
            float shareX = 1, shareY = 1;
            FrameShare(aspect, ctx.rdi, shareX, shareY);
            ctx.xmm0.f32[0] = -shareX;
            ctx.xmm1.f32[0] = -shareY;
            ctx.xmm2.f32[0] = 2.0f * shareX;
            ctx.xmm3.f32[0] = 2.0f * shareY;
        }

        void FitDmc1(SafetyHookContext& ctx)
        {
            auto* viewport = reinterpret_cast<D3D11_VIEWPORT*>(ctx.r8);
            const float width = viewport->Width, height = viewport->Height;
            if (width <= 0 || height <= 0)
                return;
            float shareX = 1, shareY = 1;
            FrameShare(width / height, ctx.rbx, shareX, shareY);
            viewport->Width = width * shareX;
            viewport->Height = height * shareY;
            viewport->TopLeftX += std::floor((width - viewport->Width) * 0.5f);
            viewport->TopLeftY += std::floor((height - viewport->Height) * 0.5f);
        }

        bool Hook(const char* pattern, int offset, void (*fitFrame)(SafetyHookContext&))
        {
            uint8_t* site = FindUnique(pattern);
            if (!site)
                return false;
            fit = safetyhook::create_mid(site + offset, fitFrame);
            return bool(fit);
        }

        bool InstallDmc3()
        {
            return Hook("41 B9 3C 00 00 00 49 0F 44 D0 48 8D 0D ?? ?? ?? ?? 48 89 54 24 20 41 B8 03 00 00 00 BA ?? ?? ?? ?? E8", 33, FitDmc3);
        }

        bool InstallDmc2()
        {
            return Hook("0F 28 C8 C6 44 24 28 01 C7 44 24 20 03 00 00 00 E8", 16, FitDmc2);
        }

        bool InstallDmc1()
        {
            return Hook("48 8B 0D ?? ?? ?? ?? 4C 8D 44 24 28 BA 01 00 00 00 48 8B 01 FF 90 60 01 00 00 48 8B 0D ?? ?? ?? ?? 4C 8D 44 24 70", 20, FitDmc1);
        }
    }

    namespace Cull
    {
        SafetyHookMid vertical, horizontal;
        constexpr float kStockWidthRatio = 1.4f;

        void WidenVertical(SafetyHookContext& ctx)
        {
            ctx.xmm0.f32[0] *= std::max(1.0f, kWide / Screen::Aspect());
        }

        void WidenHorizontal(SafetyHookContext& ctx)
        {
            ctx.xmm2.f32[0] *= std::max(1.0f, Screen::Aspect() / kWide);
        }

        bool InstallDmc3()
        {
            uint8_t* site = FindUnique("F3 0F 10 40 20 E8 ?? ?? ?? ?? 0F 28 D0 F3 0F 11 45 ?? F3 0F 59 15 ?? ?? ?? ??");
            if (!site || std::fabs(*RipTarget<float>(site + 18, 4, 8) - kStockWidthRatio) > 1e-5f)
                return false;
            vertical = safetyhook::create_mid(site + 10, WidenVertical);
            horizontal = safetyhook::create_mid(site + 26, WidenHorizontal);
            return bool(vertical) && bool(horizontal);
        }
    }

    namespace Dmc2Camera
    {
        SafetyHookMid fov;

        void WidenBelowWide(SafetyHookContext& ctx)
        {
            const float zoomOut = kWide / Screen::Aspect();
            if (zoomOut > 1.0f)
                ctx.xmm0.f32[0] = 2.0f * std::atan(std::tan(ctx.xmm0.f32[0] * 0.5f) * zoomOut);
        }

        bool Install()
        {
            uint8_t* site = FindUnique("0F 29 7C 24 20 F3 0F 11 80 CC 01 00 00 48 8B 0D ?? ?? ?? ?? F3 0F 59 05");
            if (!site)
                return false;
            fov = safetyhook::create_mid(site + 5, WidenBelowWide);
            return bool(fov);
        }
    }

    namespace Letterbox
    {
        bool RemoveDmc3()
        {
            uint8_t* site = FindUnique("80 79 05 00 48 8B D9 0F 84 ?? ?? ?? ?? 0F BE 41 04");
            if (!site)
                return false;
            Memory::PatchBytes(site + 7, "\x90\xE9", 2);
            return true;
        }

        bool RemoveDmc2()
        {
            uint8_t* site = FindUnique("C7 45 37 00 02 39 00 E8 ?? ?? ?? ?? B8 3E 00 00 00 C7 45 1B 87 01 00 00 48 8D 4D 87 66 89 45 39 E8");
            if (!site)
                return false;
            Memory::PatchBytes(site + 7, "\x90\x90\x90\x90\x90", 5);
            Memory::PatchBytes(site + 32, "\x90\x90\x90\x90\x90", 5);
            return true;
        }

        SafetyHookInline rect;
        constexpr int kGsOrigin = 2048, kHalfHeight = 112, kHalfWidth = 256, kMaxBarHeight = 40;

        int DrawRectUnlessBar(const uint8_t* command, int flags)
        {
            const auto at = [command](int offset) { return int(*reinterpret_cast<const uint16_t*>(command + offset) >> 4); };
            const int left = at(0xc) - kGsOrigin, top = kGsOrigin - at(0xe), right = at(0x14) - kGsOrigin, bottom = kGsOrigin - at(0x16);
            const bool black = (*reinterpret_cast<const uint32_t*>(command + 8) & 0xffffff) == 0;
            const bool fullWidth = left <= -kHalfWidth && right >= kHalfWidth;
            const bool atEdge = top == kHalfHeight || bottom == -kHalfHeight;
            if (black && fullWidth && atEdge && top - bottom <= kMaxBarHeight)
                return 0;
            return rect.call<int>(command, flags);
        }

        bool RemoveDmc1()
        {
            uint8_t* site = FindUnique("48 83 EC 38 0F B6 41 09 4C 8B C9 0F B6 51 08 41 B8 00 08 00 00");
            if (!site)
                return false;
            rect = safetyhook::create_inline(site, &DrawRectUnlessBar);
            return bool(rect);
        }
    }

    void StartLog()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(thisModule, path, MAX_PATH);
        auto log = std::make_shared<spdlog::logger>(kName,
            std::make_shared<spdlog::sinks::basic_file_sink_mt>(fs::path(path).replace_extension(".log").string(), true));
        spdlog::set_default_logger(log);
        spdlog::flush_on(spdlog::level::info);
    }

    void Install(bool enabled, const char* feature, bool (*install)(), const char* missing)
    {
        if (!enabled)
            spdlog::info("{} off in INI", feature);
        else if (install())
            spdlog::info("{} on", feature);
        else
            spdlog::error("{}: {}", feature, missing);
    }

    bool WaitFor(bool (*found)())
    {
        const ULONGLONG start = GetTickCount64();
        while (!found())
        {
            if (GetTickCount64() - start > 30000)
                return false;
            Sleep(100);
        }
        return true;
    }

    DWORD WINAPI Dmc1Thread(void*)
    {
        if (!WaitFor(Dmc1Screen::Patch))
        {
            spdlog::error("2D screen scale not found; aspect fix disabled");
            return 0;
        }
        Install(true, "Scene detection", Dmc1Screen::HookProjection, "3D projection not found; 3D stays 16:9");
        Install(Config::fixScreenEffects, "FixScreenEffects", Dmc1Screen::WidenFullScreenEffects, "effect draw not found");
        Install(Config::fitMovies, "FitMovies", Movie::InstallDmc1, "movie viewport not found");
        Install(Config::removeLetterbox, "RemoveLetterbox", Letterbox::RemoveDmc1, "letterbox draw not found");
        return 0;
    }

    DWORD WINAPI Dmc2Thread(void*)
    {
        if (!WaitFor(Dmc2Ui::Find))
            spdlog::error("UI scale not found; menus keep the safe-area box");
        Install(Config::widenView, "WidenView", Dmc2Camera::Install, "camera FOV not found");
        Install(Config::fitMovies, "FitMovies", Movie::InstallDmc2, "movie draw not found");
        Install(Config::dmc2HudCenter, "Dmc2HudCenter", Dmc2Hud::Install, "sprite flush not found");
        Install(Config::removeLetterbox, "RemoveLetterbox", Letterbox::RemoveDmc2, "letterbox draw not found");
        return 0;
    }

    DWORD WINAPI Dmc3Thread(void*)
    {
        if (!WaitFor(Dmc3Screen::Find))
        {
            spdlog::error("GS screen transform not found; aspect fix disabled");
            return 0;
        }
        Install(true, "Scene detection", Dmc3Screen::WatchCamera, "camera builder not found");
        Install(Config::widenView, "WidenView", Cull::InstallDmc3, "view culling not found");
        Install(Config::fitMovies, "FitMovies", Movie::InstallDmc3, "movie draw not found");
        Install(Config::removeLetterbox, "RemoveLetterbox", Letterbox::RemoveDmc3, "letterbox draw not found");
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    thisModule = module;
    const Game game = DetectGame();
    if (game == Game::Other)
        return TRUE;
    if (game == Game::Launcher)
    {
        Config::Load();
        if (Config::centerLauncher)
        {
            Swap::launcher = true;
            Swap::Install();
        }
        return TRUE;
    }
    StartLog();
    Config::Load();
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
    Screen::Resolve();
    Window::Install();
    Swap::indexedDrawsAreScene = game == Game::Dmc2;
    Swap::Install();
    const LPTHREAD_START_ROUTINE patch = game == Game::Dmc1 ? Dmc1Thread : game == Game::Dmc2 ? Dmc2Thread : Dmc3Thread;
    if (HANDLE thread = CreateThread(nullptr, 0, patch, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
