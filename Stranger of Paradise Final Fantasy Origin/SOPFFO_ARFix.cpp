#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#pragma comment(lib, "mfuuid.lib")

#if !defined(_M_X64)
#error STRANGER OF PARADISE FINAL FANTASY ORIGIN is a 64-bit game. Compile this project as x64.
#endif

namespace
{
    constexpr const char* FixName = "SOPFFO_ARFix";
    constexpr const wchar_t* GameExe = L"SOPFFO.exe";
    constexpr float SixteenByNine = 16.0f / 9.0f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;

    struct Settings
    {
        bool enabled = true;
        bool skipIntro = true;
        bool stretchHud = true;
        int width = 1280;
        int height = 800;
        std::atomic<float> fov = 1.0f;
    } settings;

    std::filesystem::path IniPath() { return FixFolder / (std::string(FixName) + ".ini"); }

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

    float ClampedFov(float value) { return std::isfinite(value) ? std::clamp(value, 0.5f, 2.0f) : 1.0f; }

    void ReadConfig(bool fovOnly)
    {
        std::ifstream file(IniPath());
        if (!file) { if (!fovOnly) spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        float fov = settings.fov;
        inipp::get_value(ini.sections["View"], "FOV", fov);
        fov = ClampedFov(fov);
        if (fov != settings.fov) spdlog::info("FOV {}", fov);
        settings.fov = fov;
        if (fovOnly) return;
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", settings.enabled);
        inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
        inipp::get_value(ini.sections["HUD"], "Stretch", settings.stretchHud);
        inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
        inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
        if (settings.width <= 0 || settings.height <= 0) settings.width = settings.height = 0;
        spdlog::info("AspectRatio {}, Skip Intro {}, Stretch HUD {}, Resolution {}x{}, FOV {}", settings.enabled, settings.skipIntro, settings.stretchHud, settings.width, settings.height, float(settings.fov));
    }

    namespace Code
    {
        struct Range { std::uint8_t* begin = nullptr; std::uint8_t* end = nullptr; };

        Range Section(const char* name, bool initializedOnly = false)
        {
            auto base = reinterpret_cast<std::uint8_t*>(exeModule);
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            auto section = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
                if (std::strncmp(reinterpret_cast<const char*>(section->Name), name, 8) != 0) continue;
                DWORD size = section->Misc.VirtualSize;
                if (initializedOnly) size = (std::min)(size, section->SizeOfRawData);
                return { base + section->VirtualAddress, base + section->VirtualAddress + size };
            }
            return {};
        }

        bool Matches(const std::uint8_t* at, const std::vector<int>& bytes)
        {
            for (size_t i = 0; i < bytes.size(); ++i)
                if (bytes[i] >= 0 && at[i] != bytes[i]) return false;
            return true;
        }

        std::vector<std::uint8_t*> Scan(const Range& range, const char* pattern)
        {
            auto bytes = Memory::PatternToBytes(pattern);
            std::vector<std::uint8_t*> hits;
            for (auto at = range.begin; at + bytes.size() <= range.end; ++at)
                if (Matches(at, bytes)) hits.push_back(at);
            return hits;
        }

        std::uint8_t* FindOnce(const char* name, const char* pattern)
        {
            auto hits = Scan(Section(".text"), pattern);
            if (hits.size() == 1) {
                spdlog::info("{} at {:#x}", name, reinterpret_cast<std::uintptr_t>(hits[0]));
                return hits[0];
            }
            spdlog::error("{}: {} matches, feature disabled", name, hits.size());
            return nullptr;
        }

        std::uint8_t* Target(std::uint8_t* rel32End) { return rel32End + *reinterpret_cast<std::int32_t*>(rel32End - 4); }

        std::uint8_t* FindString(const char* text)
        {
            Range data = Section(".rdata");
            const size_t size = std::strlen(text) + 1;
            for (auto at = data.begin; at + size <= data.end; ++at)
                if (std::memcmp(at, text, size) == 0) return at;
            return nullptr;
        }

        bool ReferencesString(std::uint8_t* from, size_t bytes, const std::uint8_t* text)
        {
            for (auto at = from; at < from + bytes; ++at)
                if ((at[0] == 0x48 || at[0] == 0x4C) && at[1] == 0x8D && (at[2] & 0xC7) == 0x05 && Target(at + 7) == text) return true;
            return false;
        }

        void Write(void* at, const void* data, size_t size)
        {
            DWORD old;
            if (!VirtualProtect(at, size, PAGE_READWRITE, &old)) return;
            std::memcpy(at, data, size);
            VirtualProtect(at, size, old, &old);
        }
    }

    namespace Resolution
    {
        constexpr int Modes = 9;
        constexpr std::uint32_t ScreenTable[Modes][4] = {
            { 0, 0, 3840, 2160 }, { 0, 0, 3440, 1440 }, { 0, 0, 2560, 1440 }, { 0, 0, 2560, 1080 }, { 0, 0, 2048, 1152 },
            { 0, 0, 1920, 1080 }, { 0, 0, 1600, 900 }, { 0, 0, 1366, 768 }, { 0, 0, 1280, 720 } };
        constexpr const char* Labels[Modes] = {
            "3840x2160", "3440x1440", "2560x1440", "2560x1080", "2048x1152", "1920x1080", "1600x900", "1366x768", "1280x720" };

        int width = 0;
        int height = 0;
        char label[24]{};

        RECT PrimaryMonitor()
        {
            MONITORINFO monitor{ sizeof(monitor) };
            if (GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &monitor)) return monitor.rcMonitor;
            return { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        }

        void ChooseSize()
        {
            const RECT m = PrimaryMonitor();
            const int monitorWidth = m.right - m.left, monitorHeight = m.bottom - m.top;
            width = settings.width > 0 ? settings.width : monitorWidth;
            height = settings.height > 0 ? settings.height : monitorHeight;
            const float fit = (std::min)({ 1.0f, float(monitorWidth) / width, float(monitorHeight) / height });
            if (fit < 1.0f) {
                width = (std::max)(1, int(std::floor(width * fit)));
                height = (std::max)(1, int(std::floor(height * fit)));
                spdlog::info("Resolution fitted to the {}x{} monitor", monitorWidth, monitorHeight);
            }
        }

        bool ReplaceSizes()
        {
            Code::Range data = Code::Section(".rdata");
            std::vector<std::uint8_t*> hits;
            for (auto at = data.begin; at + sizeof(ScreenTable) <= data.end; at += 4)
                if (std::memcmp(at, ScreenTable, sizeof(ScreenTable)) == 0) hits.push_back(at);
            if (hits.size() != 1) { spdlog::error("Screen size table: {} matches", hits.size()); return false; }
            std::uint32_t table[Modes][4];
            for (auto& row : table) { row[0] = row[1] = 0; row[2] = std::uint32_t(width); row[3] = std::uint32_t(height); }
            Code::Write(hits[0], table, sizeof(table));
            spdlog::info("Screen size table at {:#x}", reinterpret_cast<std::uintptr_t>(hits[0]));
            return true;
        }

        const std::uint8_t* ReadableEnd(const std::uint8_t* at)
        {
            MEMORY_BASIC_INFORMATION info{};
            constexpr DWORD ReadableFlags = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            if (!VirtualQuery(at, &info, sizeof(info))) return nullptr;
            const auto end = static_cast<const std::uint8_t*>(info.BaseAddress) + info.RegionSize;
            if (info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD) || !(info.Protect & ReadableFlags)) return nullptr;
            return end;
        }

        bool PointsTo(std::uint8_t* slot, const char* text, const Code::Range& data)
        {
            auto target = *reinterpret_cast<const char**>(slot);
            auto at = reinterpret_cast<const std::uint8_t*>(target);
            const size_t size = std::strlen(text) + 1;
            return at >= data.begin && at + size <= data.end && std::memcmp(target, text, size) == 0;
        }

        void ReplaceLabels()
        {
            std::snprintf(label, sizeof(label), "%dx%d", width, height);
            const Code::Range names = Code::Section(".rdata");
            const std::uint8_t* first = Code::FindString(Labels[0]);
            if (!first) { spdlog::warn("Resolution names not found, the menu shows the original names"); return; }
            Code::Range data = Code::Section(".data", true);
            const std::uint8_t* readableEnd = nullptr;
            for (auto at = data.begin; at + Modes * sizeof(void*) <= data.end; at += sizeof(void*)) {
                if (at + Modes * sizeof(void*) > readableEnd) {
                    readableEnd = ReadableEnd(at);
                    if (!readableEnd || at + Modes * sizeof(void*) > readableEnd) {
                        MEMORY_BASIC_INFORMATION info{};
                        if (!VirtualQuery(at, &info, sizeof(info))) break;
                        at = static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize - sizeof(void*);
                        readableEnd = nullptr;
                        continue;
                    }
                }
                if (*reinterpret_cast<std::uint8_t**>(at) != first) continue;
                bool all = true;
                for (int i = 0; i < Modes && all; ++i) all = PointsTo(at + i * sizeof(void*), Labels[i], names);
                if (!all) continue;
                const char* labels[Modes];
                std::fill(std::begin(labels), std::end(labels), label);
                Code::Write(at, labels, sizeof(labels));
                spdlog::info("Resolution names at {:#x}", reinterpret_cast<std::uintptr_t>(at));
                return;
            }
            spdlog::warn("Resolution names not found, the menu shows the original names");
        }

        void Install()
        {
            ChooseSize();
            spdlog::info("Resolution {}x{}", width, height);
            if (ReplaceSizes()) ReplaceLabels();
            else spdlog::error("Unsupported game version: resolution unchanged");
        }
    }

    namespace Camera
    {
        constexpr const char* Perspective = "40 53 48 83 EC ?? F3 0F 59 0D ?? ?? ?? ?? 48 8B D9 0F 29 74 24 ?? 0F 28 F3";
        constexpr const char* BaseCameraConstructorEnd = "66 C7 81 60 01 00 00 01 01 ?? ?? ?? ?? 48 8D 05 ?? ?? ?? ?? 48 89 01";
        constexpr int BaseVtableEnd = 20;
        constexpr int FovField = 0x148;
        constexpr int AspectField = 0x14C;
        constexpr float MaxHorizontalFov = 170.0f * std::numbers::pi_v<float> / 180.0f;

        float aspect = SixteenByNine;
        const void* screenSpaceCamera = nullptr;
        SafetyHookMid hook;

        bool IsSceneCamera(std::uintptr_t camera, float fov, float viewAspect)
        {
            if (!camera) return false;
            auto field = [camera](int offset) { return *reinterpret_cast<const float*>(camera + offset); };
            return *reinterpret_cast<const void* const*>(camera) != screenSpaceCamera && field(FovField) == fov && field(AspectField) == viewAspect;
        }

        void Widen(SafetyHookContext& ctx)
        {
            const float viewAspect = ctx.xmm2.f32[0];
            const float fov = ctx.xmm1.f32[0];
            if (std::fabs(viewAspect - aspect) > 0.001f || !(fov > 0.0f && fov < 3.1f)) return;
            if (!IsSceneCamera(ctx.rbx, fov, viewAspect)) return;
            const float multiplier = settings.fov;
            const float narrow = settings.enabled ? (std::max)(1.0f, SixteenByNine / viewAspect) : 1.0f;
            if (narrow == 1.0f && multiplier == 1.0f) return;
            const float horizontal = (std::min)(2.0f * std::atan(std::tan(fov * 0.5f) * viewAspect * narrow) * multiplier, MaxHorizontalFov);
            ctx.xmm1.f32[0] = 2.0f * std::atan(std::tan(horizontal * 0.5f) / viewAspect);
        }

        void Install()
        {
            aspect = float(Resolution::width) / float(Resolution::height);
            auto constructor = Code::FindOnce("Screen space camera", BaseCameraConstructorEnd);
            auto site = Code::FindOnce("Perspective", Perspective);
            if (!site || !constructor) { spdlog::error("Unsupported game version: FOV unchanged"); return; }
            screenSpaceCamera = Code::Target(constructor + BaseVtableEnd);
            hook = safetyhook::create_mid(site, Widen);
            spdlog::info("FOV hook {}", bool(hook));
        }
    }

    namespace Hud
    {
        constexpr const char* SetSizeBody = "44 0F 28 CA 44 0F 28 C1 4C 8B E9 33 FF F3 41 0F 2C C0";
        constexpr const char* SetSizePrologue = "48 8B C4 48 89 48 08";
        constexpr const char* StoreSize = "F3 44 0F 11 41 ?? F3 44 0F 11 49";
        constexpr int SearchBytes = 0xC0;

        SafetyHookInline hook;
        int widthField = 0;
        int heightField = 0;
        float screenHeight = 0.0f;

        float& Field(std::uint8_t* ui, int offset) { return *reinterpret_cast<float*>(ui + offset); }

        bool __fastcall SetSizeHook(std::uint8_t* ui, float width, float height)
        {
            if (screenHeight > 0.0f) Field(ui, heightField) = screenHeight;
            const bool changed = hook.call<bool>(ui, width, height);
            const float layoutWidth = Field(ui, widthField);
            screenHeight = Field(ui, heightField);
            if (screenHeight > 0.0f && layoutWidth / screenHeight < SixteenByNine - 0.001f) Field(ui, heightField) = layoutWidth / SixteenByNine;
            else screenHeight = 0.0f;
            return changed;
        }

        std::uint8_t* FunctionStart(std::uint8_t* body)
        {
            auto prologue = Memory::PatternToBytes(SetSizePrologue);
            for (auto at = body; at > body - SearchBytes; --at)
                if (at[-1] == 0xCC) return Code::Matches(at, prologue) ? at : nullptr;
            return nullptr;
        }

        void Install()
        {
            auto body = Code::FindOnce("HUD size", SetSizeBody);
            auto start = body ? FunctionStart(body) : nullptr;
            auto stores = body ? Code::Scan({ body, body + SearchBytes }, StoreSize) : std::vector<std::uint8_t*>{};
            if (!start || stores.size() != 1) { spdlog::error("Unsupported game version: HUD stretched below 16:9"); return; }
            widthField = stores[0][5];
            heightField = stores[0][11];
            hook = safetyhook::create_inline(start, SetSizeHook);
            spdlog::info("HUD size fields {:#x}/{:#x}, hooked {}", widthField, heightField, bool(hook));
        }
    }

    namespace Intro
    {
        constexpr const char* LogoState = "48 63 87 ?? ?? 00 00 83 F8 06 0F 87";
        constexpr const char* FirstLogo = "Logo_sqex";
        constexpr int LogoSearchBytes = 0x100;
        constexpr int LastLogoState = 6;

        int stateOffset = 0;
        SafetyHookMid hook;

        void Install()
        {
            auto name = Code::FindString(FirstLogo);
            std::uint8_t* site = nullptr;
            int found = 0;
            for (auto hit : Code::Scan(Code::Section(".text"), LogoState))
                if (name && Code::ReferencesString(hit, LogoSearchBytes, name)) { site = hit; ++found; }
            if (found != 1) { spdlog::error("Logo sequence: {} matches, logos kept", found); return; }
            stateOffset = *reinterpret_cast<std::int32_t*>(site + 3);
            hook = safetyhook::create_mid(site, [](SafetyHookContext& ctx) {
                auto state = reinterpret_cast<int*>(ctx.rdi + stateOffset);
                if (*state > 0 && *state <= LastLogoState) *state = 0;
            });
            spdlog::info("Logo sequence at {:#x}, skipped {}", reinterpret_cast<std::uintptr_t>(site), bool(hook));
        }
    }

    namespace Movies
    {
        constexpr UINT32 FullScreenMovieWidth = 1920;
        constexpr DWORD ActiveMs = 300;
        constexpr int ReleaseSlot = 2;
        constexpr int ReadSampleSlot = 9;
        constexpr int CreateSwapChainSlot = 10;
        constexpr int CreateSwapChainForHwndSlot = 15;
        constexpr int PresentSlot = 8;
        constexpr int Present1Slot = 22;
        constexpr FLOAT Black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

        using CreateReader_t = HRESULT(WINAPI*)(IUnknown*, IMFAttributes*, IMFSourceReader**);
        using Release_t = ULONG(STDMETHODCALLTYPE*)(IUnknown*);
        using ReadSample_t = HRESULT(STDMETHODCALLTYPE*)(IMFSourceReader*, DWORD, DWORD, DWORD*, DWORD*, LONGLONG*, IMFSample**);
        using CreateFactory_t = HRESULT(WINAPI*)(REFIID, void**);
        using CreateSwapChain_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
        using CreateSwapChainForHwnd_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
        using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
        using Present1_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

        CreateReader_t createReader = nullptr;
        Release_t releaseReader = nullptr;
        ReadSample_t readSample = nullptr;
        CreateFactory_t createFactory = nullptr;
        PFN_D3D11_CREATE_DEVICE createDevice = nullptr;
        CreateSwapChain_t createSwapChain = nullptr;
        CreateSwapChainForHwnd_t createSwapChainForHwnd = nullptr;
        Present_t present = nullptr;
        Present1_t present1 = nullptr;

        std::mutex lock;
        std::set<void*> movieReaders;
        std::atomic<DWORD> lastFrame{ 0 };
        std::atomic<bool> started{ false };

        template <typename T>
        void SwapSlot(void* object, int slot, void* hook, T& original)
        {
            auto table = *reinterpret_cast<void***>(object);
            if (table[slot] == hook) return;
            original = reinterpret_cast<T>(table[slot]);
            Code::Write(&table[slot], &hook, sizeof(hook));
        }

        bool IsFullScreen(IMFSourceReader* reader)
        {
            IMFMediaType* type = nullptr;
            if (FAILED(reader->GetNativeMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &type))) return false;
            UINT32 width = 0, height = 0;
            const bool sized = SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height));
            type->Release();
            return sized && width >= FullScreenMovieWidth;
        }

        bool Playing() { return started && GetTickCount() - lastFrame < ActiveMs; }

        HRESULT STDMETHODCALLTYPE ReadSampleHook(IMFSourceReader* reader, DWORD stream, DWORD flags, DWORD* actual, DWORD* streamFlags, LONGLONG* time, IMFSample** sample)
        {
            bool movie;
            {
                std::lock_guard guard(lock);
                movie = movieReaders.count(reader) != 0;
            }
            if (movie) { lastFrame = GetTickCount(); started = true; }
            return readSample(reader, stream, flags, actual, streamFlags, time, sample);
        }

        ULONG STDMETHODCALLTYPE ReleaseHook(IUnknown* reader)
        {
            const ULONG count = releaseReader(reader);
            if (count == 0) {
                std::lock_guard guard(lock);
                movieReaders.erase(reader);
            }
            return count;
        }

        HRESULT WINAPI CreateReaderHook(IUnknown* stream, IMFAttributes* attributes, IMFSourceReader** reader)
        {
            const HRESULT result = createReader(stream, attributes, reader);
            if (SUCCEEDED(result) && reader && *reader) {
                SwapSlot(*reader, ReadSampleSlot, reinterpret_cast<void*>(&ReadSampleHook), readSample);
                SwapSlot(*reader, ReleaseSlot, reinterpret_cast<void*>(&ReleaseHook), releaseReader);
                if (IsFullScreen(*reader)) {
                    std::lock_guard guard(lock);
                    movieReaders.insert(*reader);
                }
            }
            return result;
        }

        void Cover(IDXGISwapChain* swapChain)
        {
            if (!Playing()) return;
            ID3D11Device* device = nullptr;
            ID3D11Texture2D* buffer = nullptr;
            if (FAILED(swapChain->GetDevice(IID_PPV_ARGS(&device)))) return;
            if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) {
                D3D11_TEXTURE2D_DESC desc{};
                buffer->GetDesc(&desc);
                const LONG w = LONG(desc.Width), h = LONG(desc.Height);
                const LONG boxW = (std::min)(w, LONG(std::lround(h * SixteenByNine)));
                const LONG boxH = (std::min)(h, LONG(std::lround(w / SixteenByNine)));
                const LONG x = (w - boxW) / 2, y = (h - boxH) / 2;
                const D3D11_RECT bars[] = { { 0, 0, x, h }, { x + boxW, 0, w, h }, { 0, 0, w, y }, { 0, y + boxH, w, h } };
                ID3D11DeviceContext* context = nullptr;
                ID3D11DeviceContext1* context1 = nullptr;
                ID3D11RenderTargetView* target = nullptr;
                device->GetImmediateContext(&context);
                if ((x > 0 || y > 0) && context && SUCCEEDED(context->QueryInterface(IID_PPV_ARGS(&context1)))
                    && SUCCEEDED(device->CreateRenderTargetView(buffer, nullptr, &target)))
                    context1->ClearView(target, Black, bars, UINT(std::size(bars)));
                if (target) target->Release();
                if (context1) context1->Release();
                if (context) context->Release();
                buffer->Release();
            }
            device->Release();
        }

        HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* swapChain, UINT sync, UINT flags)
        {
            Cover(swapChain);
            return present(swapChain, sync, flags);
        }

        HRESULT STDMETHODCALLTYPE Present1Hook(IDXGISwapChain1* swapChain, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters)
        {
            Cover(swapChain);
            return present1(swapChain, sync, flags, parameters);
        }

        void HookSwapChain(IDXGISwapChain* swapChain)
        {
            SwapSlot(swapChain, PresentSlot, reinterpret_cast<void*>(&PresentHook), present);
            IDXGISwapChain1* swapChain1 = nullptr;
            if (SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&swapChain1)))) {
                SwapSlot(swapChain1, Present1Slot, reinterpret_cast<void*>(&Present1Hook), present1);
                swapChain1->Release();
            }
            spdlog::info("Movie bars: swap chain hooked");
        }

        HRESULT STDMETHODCALLTYPE CreateSwapChainHook(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** swapChain)
        {
            const HRESULT result = createSwapChain(factory, device, desc, swapChain);
            if (SUCCEEDED(result) && swapChain && *swapChain) HookSwapChain(*swapChain);
            return result;
        }

        HRESULT STDMETHODCALLTYPE CreateSwapChainForHwndHook(IDXGIFactory2* factory, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** swapChain)
        {
            const HRESULT result = createSwapChainForHwnd(factory, device, window, desc, fullscreen, output, swapChain);
            if (SUCCEEDED(result) && swapChain && *swapChain) HookSwapChain(*swapChain);
            return result;
        }

        void HookFactory(IUnknown* unknown)
        {
            IDXGIFactory* base = nullptr;
            if (SUCCEEDED(unknown->QueryInterface(IID_PPV_ARGS(&base)))) {
                SwapSlot(base, CreateSwapChainSlot, reinterpret_cast<void*>(&CreateSwapChainHook), createSwapChain);
                base->Release();
            }
            IDXGIFactory2* factory2 = nullptr;
            if (SUCCEEDED(unknown->QueryInterface(IID_PPV_ARGS(&factory2)))) {
                SwapSlot(factory2, CreateSwapChainForHwndSlot, reinterpret_cast<void*>(&CreateSwapChainForHwndHook), createSwapChainForHwnd);
                factory2->Release();
            }
        }

        HRESULT WINAPI CreateFactoryHook(REFIID id, void** factory)
        {
            const HRESULT result = createFactory(id, factory);
            if (SUCCEEDED(result) && factory && *factory) HookFactory(static_cast<IUnknown*>(*factory));
            return result;
        }

        HRESULT WINAPI CreateDeviceHook(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context)
        {
            const HRESULT result = createDevice(adapter, type, software, flags, levels, count, sdk, device, level, context);
            if (SUCCEEDED(result) && device && *device) {
                IDXGIDevice* dxgiDevice = nullptr;
                IDXGIAdapter* deviceAdapter = nullptr;
                IDXGIFactory* factory = nullptr;
                if (SUCCEEDED((*device)->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) && SUCCEEDED(dxgiDevice->GetAdapter(&deviceAdapter))
                    && SUCCEEDED(deviceAdapter->GetParent(IID_PPV_ARGS(&factory))))
                    HookFactory(factory);
                if (factory) factory->Release();
                if (deviceAdapter) deviceAdapter->Release();
                if (dxgiDevice) dxgiDevice->Release();
            }
            return result;
        }

        template <typename T>
        bool HookImport(const char* dll, const char* name, T& original, void* hook)
        {
            HMODULE module = GetModuleHandleA(dll);
            original = module ? reinterpret_cast<T>(GetProcAddress(module, name)) : nullptr;
            return original && Memory::HookIAT(exeModule, dll, reinterpret_cast<void*>(original), hook);
        }

        void Install()
        {
            const bool movies = HookImport("MFReadWrite.dll", "MFCreateSourceReaderFromByteStream", createReader, reinterpret_cast<void*>(&CreateReaderHook));
            const bool screen = HookImport("dxgi.dll", "CreateDXGIFactory", createFactory, reinterpret_cast<void*>(&CreateFactoryHook))
                && HookImport("d3d11.dll", "D3D11CreateDevice", createDevice, reinterpret_cast<void*>(&CreateDeviceHook));
            if (movies && screen) spdlog::info("Movie bars: hooks installed");
            else spdlog::error("Movie bars: hooks failed, movies may show the scene at the sides");
        }
    }

    namespace LiveConfig
    {
        DWORD WINAPI Watch(void*)
        {
            std::error_code error;
            auto last = std::filesystem::last_write_time(IniPath(), error);
            for (;; Sleep(1000)) {
                auto now = std::filesystem::last_write_time(IniPath(), error);
                if (error || now == last) continue;
                last = now;
                ReadConfig(true);
            }
        }

        void Start()
        {
            if (HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(thread);
        }
    }

    namespace Startup
    {
        constexpr int DecryptTimeoutMs = 60000;

        bool CodeReady() { return Code::Scan(Code::Section(".text"), Camera::Perspective).size() == 1; }

        void InstallCode()
        {
            Camera::Install();
            if (settings.enabled && !settings.stretchHud) Hud::Install();
            if (settings.skipIntro) Intro::Install();
            LiveConfig::Start();
        }

        DWORD WINAPI WaitForCode(void*)
        {
            const DWORD start = GetTickCount();
            while (!CodeReady()) {
                if (GetTickCount() - start > DecryptTimeoutMs) { spdlog::error("Game code not found, unsupported game version"); return 1; }
                Sleep(1);
            }
            spdlog::info("Game code ready after {} ms", GetTickCount() - start);
            InstallCode();
            return 0;
        }

        void Run()
        {
            if (CodeReady()) { InstallCode(); return; }
            if (HANDLE thread = CreateThread(nullptr, 0, WaitForCode, nullptr, 0, nullptr)) CloseHandle(thread);
        }
    }

    void EnableDpiAwareness()
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        using SetContext = BOOL(WINAPI*)(HANDLE);
        auto setContext = user32 ? reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
        if (setContext && setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) spdlog::info("DPI awareness: per monitor");
        else if (SetProcessDPIAware()) spdlog::info("DPI awareness: system");
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        if (!IsGameProcess()) return TRUE;
        StartLog();
        spdlog::info("STRANGER OF PARADISE FINAL FANTASY ORIGIN AR Fix {}", sFixVersion);
        ReadConfig(false);
        EnableDpiAwareness();
        Resolution::Install();
        if (settings.enabled) Movies::Install();
        Startup::Run();
    }
    return TRUE;
}
