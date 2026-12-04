#include "stdafx.h"
#include "version.h"

#include <atomic>
#include <cmath>
#include <optional>
#include <sstream>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    constexpr float kWide = 16.0f / 9.0f;
    constexpr DWORD kWindowPollMs = 500;
    constexpr DWORD kStartupSettleMs = 2000;
    constexpr DWORD kFollowMs = 250;

    std::uint8_t* exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    std::filesystem::path gameDir;
    std::atomic<float> screenAspect{kWide};
    std::atomic<float> fovPercent{100.0f};

    struct Range { std::uint8_t* begin; std::size_t size; };

    PIMAGE_NT_HEADERS Headers()
    {
        return reinterpret_cast<PIMAGE_NT_HEADERS>(exe + reinterpret_cast<PIMAGE_DOS_HEADER>(exe)->e_lfanew);
    }

    std::vector<Range> ReadableRanges(bool executable)
    {
        std::vector<Range> ranges;
        auto section = IMAGE_FIRST_SECTION(Headers());
        for (WORD i = 0; i < Headers()->FileHeader.NumberOfSections; ++i, ++section) {
            if (((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0) != executable) continue;
            auto p = exe + section->VirtualAddress;
            const auto end = p + section->Misc.VirtualSize;
            while (p < end) {
                MEMORY_BASIC_INFORMATION info{};
                if (!VirtualQuery(p, &info, sizeof(info))) break;
                const auto regionEnd = std::min(end, static_cast<std::uint8_t*>(info.BaseAddress) + info.RegionSize);
                const bool readable = info.State == MEM_COMMIT && info.Protect && !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD));
                if (readable) ranges.push_back({p, std::size_t(regionEnd - p)});
                p = regionEnd;
            }
        }
        return ranges;
    }

    std::size_t ScanRange(std::uint8_t* begin, std::size_t size, const int* pattern, std::size_t length, std::size_t step, std::uint8_t** hits, std::size_t capacity)
    {
        std::size_t count = 0;
        __try {
            for (std::size_t o = 0; o + length <= size; o += step) {
                std::size_t i = 0;
                while (i < length && (pattern[i] < 0 || begin[o + i] == pattern[i])) ++i;
                if (i == length && count < capacity) hits[count++] = begin + o;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return count;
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

    std::vector<std::uint8_t*> FindAll(bool executable, const char* text, std::size_t step = 1)
    {
        const auto pattern = ParsePattern(text);
        std::vector<std::uint8_t*> hits;
        for (const auto& range : ReadableRanges(executable)) {
            std::uint8_t* found[8];
            const auto count = ScanRange(range.begin, range.size, pattern.data(), pattern.size(), step, found, std::size(found));
            hits.insert(hits.end(), found, found + count);
        }
        return hits;
    }

    namespace Letterbox
    {
        constexpr std::size_t kRatioOffset = 8;
        float* ratio = nullptr;

        bool Init()
        {
            auto hits = FindAll(false, "10 00 00 00 09 00 00 00 39 8E E3 3F ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 10 00 00 00 0A 00 00 00 CD CC CC 3F", 4);
            if (hits.size() != 1) return false;
            ratio = reinterpret_cast<float*>(hits[0] + kRatioOffset);
            return true;
        }

        void Apply(float aspect)
        {
            DWORD old;
            VirtualProtect(ratio, sizeof(float), PAGE_READWRITE, &old);
            *ratio = aspect;
            VirtualProtect(ratio, sizeof(float), old, &old);
        }
    }

    namespace Fov
    {
        constexpr std::size_t kCameraAspect = 0x104;
        constexpr std::size_t kHookOffset = 8;
        constexpr double kMaxRadians = 3.0;
        constexpr const char* kFovReads[] = {
            "C5 FA 10 86 00 01 00 00 C5 FA 59 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? C5 FA 10 0D ?? ?? ?? ?? C5 F2 5E D0 C5 EA 59 9E 04 01 00 00",
            "C5 FA 10 86 00 01 00 00 C5 FA 59 05 ?? ?? ?? ?? 4C 89 C7 C5 F8 28 F1 E8 ?? ?? ?? ?? C5 FA 59 EE C5 52 5E 8E 04 01 00 00",
        };
        std::vector<SafetyHookMid> hooks;

        float Widen(float radians, float aspect)
        {
            double halfTan = std::tan(radians * 0.5);
            if (aspect > kWide) halfTan *= aspect / kWide;
            return float(std::clamp(2.0 * std::atan(halfTan) * fovPercent / 100.0, 0.01, kMaxRadians));
        }

        void OnFovRead(SafetyHookContext& ctx)
        {
            const float aspect = *reinterpret_cast<float*>(ctx.rsi + kCameraAspect);
            if (std::fabs(aspect - screenAspect) < 0.01f) ctx.xmm0.f32[0] = Widen(ctx.xmm0.f32[0], aspect);
        }

        bool Init()
        {
            std::vector<std::uint8_t*> sites;
            for (auto pattern : kFovReads) {
                auto hits = FindAll(true, pattern);
                if (hits.size() != 1) return false;
                sites.push_back(hits[0] + kHookOffset);
            }
            for (auto site : sites) {
                auto created = safetyhook::MidHook::create(site, OnFovRead, safetyhook::MidHook::StartDisabled);
                if (!created) return false;
                hooks.push_back(std::move(*created));
            }
            for (auto& hook : hooks)
                if (!hook.enable()) return false;
            return true;
        }
    }

    namespace GameCamera
    {
        constexpr std::size_t kHookOffset = 16;
        SafetyHookMid hook;

        void OnProjectionArgs(SafetyHookContext& ctx)
        {
            const float fovY = ctx.xmm1.f32[0];
            const float aspect = ctx.xmm2.f32[0];
            const float screen = screenAspect;
            if (std::fabs(aspect - kWide) >= 0.01f || std::fabs(screen - kWide) < 0.001f) return;
            const double horizontal = 2.0 * std::atan(std::tan(fovY * 0.5) * kWide);
            const double rendered = Fov::Widen(float(horizontal), screen);
            ctx.xmm1.f32[0] = float(2.0 * std::atan(std::tan(rendered * 0.5) / screen));
            ctx.xmm2.f32[0] = screen;
        }

        bool Init()
        {
            auto hits = FindAll(true, "C5 FA 10 8E BC 00 00 00 C5 FA 10 96 C0 00 00 00 C5 FA 11 7C 24 20 48 89 D9 C5 F8 28 DE E8");
            if (hits.size() != 1) return false;
            auto created = safetyhook::MidHook::create(hits[0] + kHookOffset, OnProjectionArgs, safetyhook::MidHook::StartDisabled);
            if (!created) return false;
            hook = std::move(*created);
            return bool(hook.enable());
        }
    }

    namespace Config
    {
        std::filesystem::file_time_type loaded{};

        void Reload()
        {
            const auto path = gameDir / "RaymanLegendsRetold_ARFix.ini";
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
            spdlog::info("FOV {}%", fovPercent.load());
        }
    }

    std::optional<RECT> GameClientRect()
    {
        struct Search { DWORD pid; RECT best; } search{GetCurrentProcessId(), {}};
        EnumWindows([](HWND window, LPARAM param) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(param);
            DWORD pid = 0;
            RECT r;
            GetWindowThreadProcessId(window, &pid);
            if (pid == s.pid && IsWindowVisible(window) && GetClientRect(window, &r) && r.right * r.bottom > s.best.right * s.best.bottom) s.best = r;
            return TRUE;
        }, reinterpret_cast<LPARAM>(&search));
        if (search.best.right <= 0 || search.best.bottom <= 0) return std::nullopt;
        return search.best;
    }

    DWORD WINAPI Worker(void*)
    {
        while (!GameClientRect()) Sleep(kWindowPollMs);
        Sleep(kStartupSettleMs);
        Config::Reload();
        if (!Letterbox::Init()) { spdlog::error("Aspect table not found; mod disabled"); return 0; }
        spdlog::info("FOV hook: {}, game camera: {}", Fov::Init(), GameCamera::Init());
        for (float applied = 0;; Sleep(kFollowMs)) {
            Config::Reload();
            const auto rect = GameClientRect();
            if (!rect) continue;
            const float aspect = float(rect->right) / float(rect->bottom);
            if (aspect == applied) continue;
            screenAspect = aspect;
            Letterbox::Apply(applied = aspect);
            spdlog::info("Screen {}x{}", rect->right, rect->bottom);
        }
    }

    void Init(HMODULE module)
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(module, path, MAX_PATH);
        gameDir = std::filesystem::path(path).parent_path();
        try {
            spdlog::set_default_logger(spdlog::basic_logger_mt("RaymanLegendsRetold", (gameDir / "RaymanLegendsRetold_ARFix.log").string(), true));
            spdlog::set_pattern("[%H:%M:%S.%e] %v");
            spdlog::flush_on(spdlog::level::info);
        } catch (...) {}
        spdlog::info("RaymanLegendsRetold_ARFix {}", VERSION_STRING);
        if (HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr)) CloseHandle(thread);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        Init(module);
    }
    return TRUE;
}
