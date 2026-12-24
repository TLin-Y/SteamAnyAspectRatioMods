#include "stdafx.h"
#include "version.h"
#include "helper.hpp"
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <d3d11.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>

#if !defined(_M_X64)
#error Mass Effect Legendary Edition is a 64-bit game. Compile this project as x64.
#endif

namespace
{
    constexpr const char* FixName = "MassEffectLE_ARFix";
    constexpr const wchar_t* GameExes[] = { L"MassEffect1.exe", L"MassEffect2.exe", L"MassEffect3.exe" };
    constexpr float SixteenByNine = 16.0f / 9.0f;

    HMODULE exeModule = GetModuleHandleW(nullptr);
    std::filesystem::path FixFolder;
    std::wstring GameExe;

    struct Settings
    {
        std::atomic<bool> enabled = true;
        bool skipIntro = true;
        int width = 1280;
        int height = 800;
        std::atomic<float> fov = 1.0f;
        std::atomic<float> aimFov = 1.0f;
        std::atomic<float> cutsceneFov = 1.0f;
        int hudLayout = 2;
        float hudAspect = SixteenByNine;
        int autoStart = 0;
    } settings;

    std::filesystem::path IniPath() { return FixFolder / (std::string(FixName) + ".ini"); }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(exeModule, path, MAX_PATH);
        std::filesystem::path exe(path);
        FixFolder = exe.parent_path();
        GameExe = exe.filename().wstring();
        for (auto name : GameExes)
            if (_wcsicmp(GameExe.c_str(), name) == 0) return true;
        return false;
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

    float ParseAspect(const std::string& text)
    {
        float width = 0.0f, height = 1.0f;
        const auto colon = text.find(':');
        try {
            width = std::stof(text.substr(0, colon));
            if (colon != std::string::npos) height = std::stof(text.substr(colon + 1));
        } catch (...) { return SixteenByNine; }
        const float aspect = height > 0.0f ? width / height : 0.0f;
        return std::isfinite(aspect) && aspect >= 1.0f ? (std::min)(aspect, 8.0f) : SixteenByNine;
    }

    void ReadConfig(bool liveOnly)
    {
        std::ifstream file(IniPath());
        if (!file) { if (!liveOnly) spdlog::warn("INI not found, using defaults"); return; }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        float fov = settings.fov;
        float aimFov = settings.aimFov;
        float cutsceneFov = settings.cutsceneFov;
        bool enabled = settings.enabled;
        inipp::get_value(ini.sections["View"], "FOV", fov);
        inipp::get_value(ini.sections["View"], "AimFOV", aimFov);
        inipp::get_value(ini.sections["View"], "CutsceneFOV", cutsceneFov);
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", enabled);
        settings.fov = ClampedFov(fov);
        settings.aimFov = ClampedFov(aimFov);
        settings.cutsceneFov = ClampedFov(cutsceneFov);
        settings.enabled = enabled;
        if (!liveOnly) {
            inipp::get_value(ini.sections["Intro"], "Skip", settings.skipIntro);
            inipp::get_value(ini.sections["Resolution"], "Width", settings.width);
            inipp::get_value(ini.sections["Resolution"], "Height", settings.height);
            inipp::get_value(ini.sections["HUD"], "Layout", settings.hudLayout);
            settings.hudLayout = std::clamp(settings.hudLayout, 0, 2);
            std::string hudAspect;
            inipp::get_value(ini.sections["HUD"], "Aspect", hudAspect);
            if (!hudAspect.empty()) settings.hudAspect = ParseAspect(hudAspect);
            inipp::get_value(ini.sections["Launcher"], "AutoStart", settings.autoStart);
            settings.autoStart = std::clamp(settings.autoStart, 0, 3);
            if (settings.width <= 0 || settings.height <= 0) settings.width = settings.height = 0;
        }
        spdlog::info("AspectRatio {}, Skip Intro {}, Resolution {}x{}, FOV {}, Aim FOV {}, Cutscene FOV {}, HUD Layout {} Aspect {:.3f}", bool(settings.enabled), settings.skipIntro, settings.width, settings.height, float(settings.fov), float(settings.aimFov), float(settings.cutsceneFov), settings.hudLayout, settings.hudAspect);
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
            spdlog::error("{}: {} matches", name, hits.size());
            return nullptr;
        }

        std::uint8_t* Target(std::uint8_t* rel32End) { return rel32End + *reinterpret_cast<std::int32_t*>(rel32End - 4); }

        std::uint8_t* FindWideString(const wchar_t* text)
        {
            Range data = Section(".rdata");
            const size_t size = (std::wcslen(text) + 1) * sizeof(wchar_t);
            for (auto at = data.begin; at + size <= data.end; at += 2)
                if (std::memcmp(at, text, size) == 0) return at;
            return nullptr;
        }

        std::uint8_t* FunctionStart(std::uint8_t* inside)
        {
            DWORD64 base = 0;
            auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(inside), &base, nullptr);
            while (entry) {
                auto unwind = reinterpret_cast<const std::uint8_t*>(base + entry->UnwindData);
                if (!((unwind[0] >> 3) & UNW_FLAG_CHAININFO)) return reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress);
                const int codes = (unwind[2] + 1) & ~1;
                entry = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<std::uint8_t*>(unwind + 4 + codes * 2));
            }
            return nullptr;
        }

        void Write(void* at, const void* data, size_t size)
        {
            DWORD old;
            if (!VirtualProtect(at, size, PAGE_EXECUTE_READWRITE, &old)) return;
            std::memcpy(at, data, size);
            VirtualProtect(at, size, old, &old);
            FlushInstructionCache(GetCurrentProcess(), at, size);
        }
    }

    namespace Window
    {
        constexpr const char* CaptionStyle = "41 BD 00 00 CA 00";
        constexpr const char* BorderlessStyle = "74 ?? C7 05 ?? ?? ?? ?? 01 00 00 00 41 BD 00 00 00 84";

        SafetyHookInline hook;
        int* borderlessFlag = nullptr;
        int width = 0;
        int height = 0;

        RECT MonitorRect(HWND window)
        {
            MONITORINFO monitor{ sizeof(monitor) };
            HMONITOR handle = window ? MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
            if (GetMonitorInfoW(handle, &monitor)) return monitor.rcMonitor;
            return { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        }

        void ChooseSize(HWND window)
        {
            const RECT m = MonitorRect(window);
            const int monitorWidth = m.right - m.left, monitorHeight = m.bottom - m.top;
            width = settings.width > 0 ? settings.width : monitorWidth;
            height = settings.height > 0 ? settings.height : monitorHeight;
            const float fit = (std::min)({ 1.0f, float(monitorWidth) / width, float(monitorHeight) / height });
            if (fit < 1.0f) {
                width = (std::max)(1, int(std::floor(width * fit)));
                height = (std::max)(1, int(std::floor(height * fit)));
            }
        }

        HWND ThreadWindow()
        {
            HWND found = nullptr;
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
                if (GetParent(window) || !(GetWindowLongW(window, GWL_STYLE) & (WS_CAPTION | WS_POPUP)) || !GetWindowTextLengthW(window)) return TRUE;
                *reinterpret_cast<HWND*>(data) = window;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&found));
            return found;
        }

        void __fastcall ResizeHook(void* viewport, UINT requestedWidth, UINT requestedHeight, UINT fullscreen, INT x, INT y)
        {
            HWND window = ThreadWindow();
            ChooseSize(window);
            const RECT m = MonitorRect(window);
            const int left = m.left + (m.right - m.left - width) / 2, top = m.top + (m.bottom - m.top - height) / 2;
            spdlog::info("Resize request {}x{} fullscreen {} at {},{} -> borderless {}x{} at {},{}", requestedWidth, requestedHeight, fullscreen, x, y, width, height, left, top);
            *borderlessFlag = 1;
            hook.unsafe_call(viewport, UINT(width), UINT(height), 0u, left, top);
        }

        int* FindBorderlessFlag()
        {
            auto site = Code::FindOnce("Borderless style", BorderlessStyle);
            if (!site) return nullptr;
            if (site[-6] == 0x39 && (site[-5] & 0xC7) == 0x05) return reinterpret_cast<int*>(Code::Target(site));
            if (site[-7] == 0x83 && site[-6] == 0x3D && site[-1] == 0x00) return reinterpret_cast<int*>(site + *reinterpret_cast<std::int32_t*>(site - 5));
            spdlog::error("Borderless flag test not recognised");
            return nullptr;
        }

        bool Install()
        {
            borderlessFlag = FindBorderlessFlag();
            if (!borderlessFlag) { spdlog::error("Borderless mode not found: resolution unchanged"); return false; }
            spdlog::info("Borderless flag at {:#x}", reinterpret_cast<std::uintptr_t>(borderlessFlag));
            auto site = Code::FindOnce("Window style", CaptionStyle);
            auto start = site ? Code::FunctionStart(site) : nullptr;
            if (!start) { spdlog::error("Viewport resize not found: resolution unchanged"); return false; }
            hook = safetyhook::create_inline(start, ResizeHook);
            spdlog::info("Viewport resize at {:#x}, hooked {}", reinterpret_cast<std::uintptr_t>(start), bool(hook));
            return bool(hook);
        }
    }

    namespace Intro
    {
        void Install()
        {
            auto text = Code::FindWideString(L"nostartupmovies");
            if (!text) { spdlog::error("Startup movie switch not found, intro kept"); return; }
            Code::Range code = Code::Section(".text");
            std::uint8_t* branch = nullptr;
            int found = 0;
            for (auto at = code.begin; at + 32 < code.end; ++at) {
                if (at[0] != 0x48 || at[1] != 0x8D || at[2] != 0x15 || Code::Target(at + 7) != text) continue;
                for (auto p = at + 7; p < at + 32; ++p)
                    if (p[0] == 0x85 && p[1] == 0xC0 && p[2] == 0x0F && p[3] == 0x85) { branch = p + 2; ++found; break; }
            }
            if (found != 1) { spdlog::error("Startup movie branch: {} matches, intro kept", found); return; }
            std::uint8_t patch[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
            const std::int32_t rel = *reinterpret_cast<std::int32_t*>(branch + 2) + 1;
            std::memcpy(patch + 1, &rel, sizeof(rel));
            Code::Write(branch, patch, sizeof(patch));
            spdlog::info("Startup movies skipped at {:#x}", reinterpret_cast<std::uintptr_t>(branch));
        }
    }

    namespace Letterbox
    {
        constexpr int AspectBeforeFlag = 0x2C;
        constexpr std::uint8_t ConstrainBit = 0x02;
        constexpr int Sites = 3;
        constexpr const char* CameraFromController = "48 8B 83 ?? ?? 00 00 48 85 C0 0F 84 ?? ?? ?? ??";
        constexpr int CameraLoadBytes = 16;

        std::vector<std::uint8_t*> masks;
        int cameraOffset = 0;
        int flagOffset = 0;

        void Apply(bool remove)
        {
            const std::uint8_t value = remove ? 0x00 : ConstrainBit;
            for (auto mask : masks)
                if (*mask != value) Code::Write(mask, &value, 1);
        }

        bool Install()
        {
            Code::Range code = Code::Section(".text");
            for (auto at = code.begin; at + 0x80 < code.end; ++at) {
                if (at[0] != 0xF6 || (at[1] & 0xF8) != 0x80 || at[4] != 0 || at[5] != 0 || at[6] != ConstrainBit) continue;
                const int flag = *reinterpret_cast<std::uint16_t*>(at + 2);
                if (flag < 0x300 || flag > 0x700) continue;
                const bool jump = at[7] == 0x74 || (at[7] == 0x0F && at[8] == 0x84);
                if (!jump) continue;
                const std::int32_t aspect = flag - AspectBeforeFlag;
                for (auto p = at + 7; p < at + 7 + 0x60; ++p)
                    if (std::memcmp(p, &aspect, sizeof(aspect)) == 0) { masks.push_back(at + 6); break; }
                if (masks.empty() || masks.back() != at + 6) continue;
                auto load = at - CameraLoadBytes;
                if (Code::Matches(load, Memory::PatternToBytes(CameraFromController))) {
                    cameraOffset = *reinterpret_cast<std::int32_t*>(load + 3);
                    flagOffset = flag;
                }
            }
            if (masks.size() != Sites || !cameraOffset) { spdlog::error("Camera aspect constraint: {} sites, camera {:#x}, cinematic bars kept", masks.size(), cameraOffset); masks.clear(); cameraOffset = 0; return false; }
            for (auto mask : masks) spdlog::info("Camera aspect constraint at {:#x}", reinterpret_cast<std::uintptr_t>(mask - 6));
            spdlog::info("Player camera +{:#x}, constraint flag +{:#x}", cameraOffset, flagOffset);
            Apply(settings.enabled);
            return true;
        }
    }

    namespace Camera
    {
        constexpr const char* FovLoad = "F3 44 0F 10 6D ?? 41 0F 28 C5 F3 0F 59 05";
        constexpr float MaxFov = 170.0f;
        constexpr float DegToRad = std::numbers::pi_v<float> / 180.0f;

        SafetyHookMid hooks[2];
        constexpr float FullAimRatio = 0.52f;
        constexpr float BaseDropLimit = 0.8f;
        constexpr ULONGLONG BaseSettleMs = 300;
        float baseTan = 0.0f;
        float lastTan = 0.0f;
        ULONGLONG steadySince = 0;

        float AimAmount(float halfTan)
        {
            const ULONGLONG now = GetTickCount64();
            if (std::fabs(halfTan - lastTan) > lastTan * 0.002f) { lastTan = halfTan; steadySince = now; }
            const bool steady = now - steadySince > BaseSettleMs;
            if (steady && halfTan > baseTan * BaseDropLimit) baseTan = halfTan;
            if (baseTan <= 0.0f) return 0.0f;
            const float ratio = halfTan / baseTan;
            return std::clamp((1.0f - ratio) / (1.0f - FullAimRatio), 0.0f, 1.0f);
        }
        std::int8_t fovOffset = 0;

        float CinematicAspect(std::uintptr_t controller)
        {
            if (!controller || !Letterbox::cameraOffset) return 0.0f;
            const auto camera = *reinterpret_cast<const std::uintptr_t*>(controller + Letterbox::cameraOffset);
            if (!camera || !(*reinterpret_cast<const std::uint8_t*>(camera + Letterbox::flagOffset) & Letterbox::ConstrainBit)) return 0.0f;
            const float aspect = *reinterpret_cast<const float*>(camera + Letterbox::flagOffset - Letterbox::AspectBeforeFlag);
            return aspect > 0.5f && aspect < 4.0f ? aspect : SixteenByNine;
        }

        void Adjust(SafetyHookContext& ctx)
        {
            auto& fov = *reinterpret_cast<float*>(ctx.rbp + fovOffset);
            if (!(fov > 1.0f && fov < 179.0f) || Window::height <= 0) return;
            const float aspect = float(Window::width) / float(Window::height);
            const float cinematic = settings.enabled ? CinematicAspect(ctx.rbx) : 0.0f;
            static float lastCinematic = -1.0f;
            if (cinematic != lastCinematic) {
                lastCinematic = cinematic;
                if (cinematic > 0.0f) spdlog::info("Cinematic camera, aspect {:.3f}", cinematic);
                else spdlog::info("Gameplay camera");
            }
            const float wide = cinematic > 0.0f ? (std::max)(1.0f, aspect / cinematic) : 1.0f;
            const float halfTan = std::tan(fov * 0.5f * DegToRad) * wide / aspect;
            const float aim = cinematic > 0.0f ? 0.0f : AimAmount(halfTan);
            const float multiplier = cinematic > 0.0f ? float(settings.cutsceneFov) : settings.fov + (settings.aimFov - settings.fov) * aim;
            if (wide == 1.0f && multiplier == 1.0f) return;
            const float vertical = 2.0f * std::atan(halfTan) * multiplier;
            fov = (std::min)(2.0f * std::atan(std::tan(vertical * 0.5f) * aspect) / DegToRad, MaxFov);
        }

        void Install()
        {
            auto sites = Code::Scan(Code::Section(".text"), FovLoad);
            if (sites.size() != 2) { spdlog::error("FOV load: {} matches, FOV unchanged", sites.size()); return; }
            fovOffset = std::int8_t(sites[0][5]);
            for (int i = 0; i < 2; ++i) {
                hooks[i] = safetyhook::create_mid(sites[i], Adjust);
                spdlog::info("FOV load at {:#x}, hooked {}", reinterpret_cast<std::uintptr_t>(sites[i]), bool(hooks[i]));
            }
        }
    }

    namespace Hud
    {
        constexpr const char* ViewSetter = "48 8B 01 89 91 ?? ?? 00 00 48 8D 51 ?? 48 FF A0 ?? ?? 00 00";
        constexpr const char* ViewGetter = "0F 10 41";

        struct Viewport
        {
            int bufferWidth, bufferHeight;
            int left, top, width, height;
            int scissorLeft, scissorTop, scissorWidth, scissorHeight;
            float scale, aspectRatio;
            unsigned flags;
        };

        SafetyHookInline setViewport;

        Viewport Fit(Viewport view)
        {
            const bool fullScreen = view.left == 0 && view.top == 0 && view.width == view.bufferWidth && view.height == view.bufferHeight;
            if (!fullScreen || view.height <= 0 || settings.hudLayout == 0) return view;
            const float aspect = float(view.width) / float(view.height);
            const float limit = settings.hudAspect;
            if (aspect > limit + 0.01f) {
                const int width = int(std::lround(view.height * limit));
                view.left = (view.width - width) / 2;
                view.width = width;
            } else if (aspect < limit - 0.01f && settings.hudLayout == 1) {
                const int height = int(std::lround(view.width / limit));
                view.top = (view.height - height) / 2;
                view.height = height;
            }
            return view;
        }

        void __fastcall SetViewport(void* movie, const Viewport* requested)
        {
            if (!requested) { setViewport.unsafe_call(movie, requested); return; }
            const Viewport view = Fit(*requested);
            setViewport.unsafe_call(movie, &view);
        }

        std::uint8_t* FindSetViewport()
        {
            const Code::Range data = Code::Section(".rdata");
            const auto getterBytes = Memory::PatternToBytes(ViewGetter);
            std::vector<std::uint8_t*> found;
            for (auto modeSetter : Code::Scan(Code::Section(".text"), ViewSetter)) {
                const auto target = reinterpret_cast<std::uintptr_t>(modeSetter);
                for (auto at = data.begin + 16; at + 8 <= data.end; at += 8) {
                    if (*reinterpret_cast<const std::uintptr_t*>(at) != target) continue;
                    auto getter = *reinterpret_cast<std::uint8_t* const*>(at - 8);
                    if (Code::Matches(getter, getterBytes) && getter[3] == modeSetter[12]) found.push_back(*reinterpret_cast<std::uint8_t* const*>(at - 16));
                }
            }
            return found.size() == 1 ? found[0] : nullptr;
        }

        void Install()
        {
            if (settings.hudLayout == 0) return;
            auto target = FindSetViewport();
            if (!target) { spdlog::error("Movie viewport setter not found, HUD unchanged"); return; }
            setViewport = safetyhook::create_inline(target, SetViewport);
            spdlog::info("Movie viewport at {:#x}, hooked {}", reinterpret_cast<std::uintptr_t>(target), bool(setViewport));
        }
    }

    namespace Fxaa
    {
        constexpr std::uint32_t ScalarLiteral = 0x4001;
        constexpr std::uint32_t VectorLiteral = 0x4002;
        constexpr int CreateComputeShaderSlot = 18;
        constexpr std::uint32_t DxbcMagic = 0x43425844;

        struct Change
        {
            std::uint32_t operand;
            std::vector<std::uint32_t> from;
            std::vector<std::uint32_t> to;
        };

        constexpr std::uint32_t Bits(float value) { return std::bit_cast<std::uint32_t>(value); }

        const std::vector<Change> Encoder = {
            { VectorLiteral, { 20, 8, 0, 0 }, { 20, 7, 0, 0 } },
            { ScalarLiteral, { Bits(254.0f) }, { Bits(126.0f) } },
            { ScalarLiteral, { 254 }, { 126 } },
        };

        const std::vector<Change> DecoderCommon = {
            { VectorLiteral, { 8, 20, 0, 0 }, { 7, 20, 0, 0 } },
            { VectorLiteral, { 254, 1, 0, 0 }, { 126, 1, 0, 0 } },
            { ScalarLiteral, { Bits(1.0f / 508.0f) }, { Bits(1.0f / 252.0f) } },
        };

        const Change DecoderMasks[] = {
            { VectorLiteral, { 4095, 4095, 0, 0 }, { 8191, 4095, 0, 0 } },
            { VectorLiteral, { 0, 4095, 4095, 0 }, { 0, 8191, 4095, 0 } },
        };

        SafetyHookInline createCompute;

        namespace Checksum
        {
            constexpr std::uint32_t Shifts[64] = {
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
                    b += std::rotl(f, int(Shifts[i]));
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

        std::pair<size_t, size_t> ProgramWords(const std::vector<std::uint8_t>& code)
        {
            const auto word = [&](size_t offset) { std::uint32_t v; std::memcpy(&v, code.data() + offset, 4); return v; };
            const std::uint32_t chunks = word(28);
            for (std::uint32_t i = 0; i < chunks && 32 + i * 4 + 4 <= code.size(); ++i) {
                const std::uint32_t offset = word(32 + i * 4);
                if (offset + 8 > code.size()) break;
                const std::uint32_t tag = word(offset), size = word(offset + 4);
                if ((tag == 0x58454853 || tag == 0x52444853) && offset + 8 + size <= code.size()) return { (offset + 8) / 4, (offset + 8 + size) / 4 };
            }
            return { 0, 0 };
        }

        std::vector<std::uint32_t*> Find(std::uint32_t* words, std::pair<size_t, size_t> range, const Change& change)
        {
            std::vector<std::uint32_t*> hits;
            const size_t length = change.from.size() + 1;
            for (size_t i = range.first; i + length <= range.second; ++i)
                if (words[i] == change.operand && std::equal(change.from.begin(), change.from.end(), words + i + 1)) hits.push_back(words + i + 1);
            return hits;
        }

        bool Apply(std::vector<std::uint8_t>& code, const std::vector<Change>& changes)
        {
            const auto range = ProgramWords(code);
            if (range.first == range.second) return false;
            auto words = reinterpret_cast<std::uint32_t*>(code.data());
            std::vector<std::pair<std::uint32_t*, const Change*>> sites;
            for (const auto& change : changes) {
                auto hits = Find(words, range, change);
                if (hits.size() != 1) return false;
                sites.push_back({ hits[0], &change });
            }
            for (auto& [at, change] : sites) std::copy(change->to.begin(), change->to.end(), at);
            return true;
        }

        const char* Widen(std::vector<std::uint8_t>& code)
        {
            if (code.size() < 64 || code.size() % 4) return nullptr;
            std::uint32_t magic;
            std::memcpy(&magic, code.data(), 4);
            if (magic != DxbcMagic || !Checksum::Matches(code)) return nullptr;
            const char* kind = nullptr;
            if (Apply(code, Encoder)) kind = "edge search";
            for (const auto& mask : DecoderMasks) {
                if (kind) break;
                auto changes = DecoderCommon;
                changes.push_back(mask);
                if (Apply(code, changes)) kind = "edge blend";
            }
            if (kind) Checksum::Sign(code);
            return kind;
        }

        HRESULT __stdcall CreateComputeShader(ID3D11Device* device, const void* bytecode, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11ComputeShader** shader)
        {
            if (bytecode && size) {
                const auto begin = static_cast<const std::uint8_t*>(bytecode);
                std::vector<std::uint8_t> code(begin, begin + size);
                if (const char* kind = Widen(code)) {
                    spdlog::info("FXAA {} shader widened to 8192 px", kind);
                    return createCompute.unsafe_call<HRESULT>(device, code.data(), SIZE_T(code.size()), linkage, shader);
                }
            }
            return createCompute.unsafe_call<HRESULT>(device, bytecode, size, linkage, shader);
        }

        DWORD WINAPI Install(void*)
        {
            HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
            auto create = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(d3d11, "D3D11CreateDevice")) : nullptr;
            if (!create) { spdlog::error("D3D11 not found, FXAA unchanged"); return 1; }
            ID3D11Device* device = nullptr;
            const HRESULT result = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
            if (FAILED(result) || !device) { spdlog::error("D3D11 device failed ({:#x}), FXAA unchanged", unsigned(result)); return 1; }
            void** methods = *reinterpret_cast<void***>(device);
            createCompute = safetyhook::create_inline(methods[CreateComputeShaderSlot], CreateComputeShader);
            spdlog::info("Compute shader creation hooked {}", bool(createCompute));
            device->Release();
            return 0;
        }

        void Start()
        {
            if (HANDLE thread = CreateThread(nullptr, 0, Install, nullptr, 0, nullptr)) CloseHandle(thread);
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
                Letterbox::Apply(settings.enabled);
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

        bool CodeReady() { return Code::Scan(Code::Section(".text"), Window::CaptionStyle).size() == 1; }

        void InstallCode()
        {
            Window::Install();
            if (settings.skipIntro) Intro::Install();
            Letterbox::Install();
            Camera::Install();
            Hud::Install();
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

    namespace Launcher
    {
        constexpr const wchar_t* Exe = L"MassEffectLauncher.exe";
        constexpr const char* UpdatePattern = "48 8B F9 48 83 B9 ?? ?? 00 00 00 0F 86 ?? ?? ?? ?? 83 B9 ?? ?? 00 00 03";
        constexpr const char* SelectPattern = "83 B9 ?? ?? 00 00 09 0F 84 ?? ?? ?? ?? C7 81 ?? ?? 00 00 09 00 00 00";
        constexpr const char* IntroMovie = "BWLogo1";
        constexpr int CodeTimeoutMs = 60000;

        using SelectGame = void(__fastcall*)(void*, int);

        SafetyHookInline update;
        SafetyHookInline binkOpen;
        SafetyHookInline binkOpenWithOptions;
        SelectGame selectGame = nullptr;
        int stateOffset = 0;
        std::atomic<bool> selected = false;
        constexpr int GameStartTimeoutMs = 120000;
        constexpr int GamePollMs = 500;

        bool IsHost() { return _wcsicmp(GameExe.c_str(), Exe) == 0; }

        bool IsIntro(const char* name) { return name && std::strstr(name, IntroMovie); }

        void* __stdcall BinkOpen(const char* name, unsigned flags)
        {
            if (IsIntro(name)) { spdlog::info("Launcher intro skipped"); return nullptr; }
            return binkOpen.unsafe_call<void*>(name, flags);
        }

        void* __stdcall BinkOpenWithOptions(const char* name, const void* options, unsigned flags)
        {
            if (IsIntro(name)) { spdlog::info("Launcher intro skipped"); return nullptr; }
            return binkOpenWithOptions.unsafe_call<void*>(name, options, flags);
        }

        HANDLE FindGame()
        {
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot == INVALID_HANDLE_VALUE) return nullptr;
            PROCESSENTRY32W entry{ sizeof(entry) };
            HANDLE game = nullptr;
            for (BOOL more = Process32FirstW(snapshot, &entry); more && !game; more = Process32NextW(snapshot, &entry)) {
                if (entry.th32ParentProcessID != GetCurrentProcessId()) continue;
                for (auto name : GameExes)
                    if (_wcsicmp(entry.szExeFile, name) == 0) game = OpenProcess(SYNCHRONIZE, FALSE, entry.th32ProcessID);
            }
            CloseHandle(snapshot);
            return game;
        }

        DWORD WINAPI CloseWithGame(void*)
        {
            HANDLE game = nullptr;
            for (int waited = 0; !game && waited < GameStartTimeoutMs; waited += GamePollMs) {
                Sleep(GamePollMs);
                game = FindGame();
            }
            if (!game) { spdlog::error("Auto started game not found, launcher stays open"); return 1; }
            spdlog::info("Game running, the launcher closes with it");
            WaitForSingleObject(game, INFINITE);
            CloseHandle(game);
            spdlog::info("Game closed, closing the launcher");
            spdlog::shutdown();
            ExitProcess(0);
        }

        int __fastcall Update(void* launcher)
        {
            if (!selected.exchange(true)) {
                spdlog::info("Auto start Mass Effect {}, launcher state {}", settings.autoStart, *reinterpret_cast<int*>(static_cast<char*>(launcher) + stateOffset));
                selectGame(launcher, settings.autoStart);
                if (HANDLE thread = CreateThread(nullptr, 0, CloseWithGame, nullptr, 0, nullptr)) CloseHandle(thread);
            }
            return update.unsafe_call<int>(launcher);
        }

        void HookIntro()
        {
            HMODULE bink = LoadLibraryW((FixFolder / L"bink2w64.dll").c_str());
            if (!bink) { spdlog::error("Launcher movie library not found, intro kept"); return; }
            if (auto open = GetProcAddress(bink, "BinkOpen")) binkOpen = safetyhook::create_inline(reinterpret_cast<void*>(open), BinkOpen);
            if (auto open = GetProcAddress(bink, "BinkOpenWithOptions")) binkOpenWithOptions = safetyhook::create_inline(reinterpret_cast<void*>(open), BinkOpenWithOptions);
            spdlog::info("Launcher intro hooks {} {}", bool(binkOpen), bool(binkOpenWithOptions));
        }

        bool HookAutoStart()
        {
            auto updateSite = Code::FindOnce("Launcher update", UpdatePattern);
            auto selectSite = Code::FindOnce("Launcher game select", SelectPattern);
            auto updateStart = updateSite ? Code::FunctionStart(updateSite) : nullptr;
            auto selectStart = selectSite ? Code::FunctionStart(selectSite) : nullptr;
            if (!updateStart || !selectStart) { spdlog::error("Launcher functions not found, auto start off"); return false; }
            stateOffset = *reinterpret_cast<std::int32_t*>(selectSite + 2);
            selectGame = reinterpret_cast<SelectGame>(selectStart);
            update = safetyhook::create_inline(updateStart, Update);
            spdlog::info("Launcher auto start hooked {} (state +{:#x})", bool(update), stateOffset);
            return bool(update);
        }

        DWORD WINAPI Install(void*)
        {
            const DWORD start = GetTickCount();
            while (Code::Scan(Code::Section(".text"), UpdatePattern).size() != 1) {
                if (GetTickCount() - start > CodeTimeoutMs) { spdlog::error("Launcher code not found"); return 1; }
                Sleep(1);
            }
            if (settings.autoStart > 0) HookAutoStart();
            return 0;
        }

        void Run()
        {
            if (settings.skipIntro) HookIntro();
            if (settings.autoStart <= 0) return;
            if (HANDLE thread = CreateThread(nullptr, 0, Install, nullptr, 0, nullptr)) CloseHandle(thread);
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
        const bool game = IsGameProcess();
        if (!game && !Launcher::IsHost()) return TRUE;
        StartLog();
        if (!game) {
            spdlog::info("Mass Effect Legendary Edition AR Fix {} in the launcher", sFixVersion);
            ReadConfig(false);
            spdlog::info("Launcher auto start {}, intro skip {}", settings.autoStart, settings.skipIntro);
            Launcher::Run();
            return TRUE;
        }
        spdlog::info("Mass Effect Legendary Edition AR Fix {} in {}", sFixVersion, std::filesystem::path(GameExe).string());
        ReadConfig(false);
        EnableDpiAwareness();
        Window::ChooseSize(nullptr);
        Fxaa::Start();
        Startup::Run();
    }
    return TRUE;
}
