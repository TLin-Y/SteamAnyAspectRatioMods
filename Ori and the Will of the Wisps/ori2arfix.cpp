#include "stdafx.h"
#include "version.h"
#include "helper.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <safetyhook.hpp>
#include <inipp/inipp.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>

namespace
{
    constexpr float originalRatio = 16.0f / 9.0f;

    using MethodInfo = void*;
    using Camera = void*;

    struct Rect
    {
        float x, y, width, height;
    };

    struct Matrix4x4
    {
        float m00, m10, m20, m30;
        float m01, m11, m21, m31;
        float m02, m12, m22, m32;
        float m03, m13, m23, m33;
    };

    struct Size
    {
        int width = 0;
        int height = 0;

        bool IsValid() const { return width > 0 && height > 0; }
        float Ratio() const { return static_cast<float>(width) / static_cast<float>(height); }
        bool operator==(const Size&) const = default;
    };
}

namespace Config
{
    namespace
    {
        Size resolution;
        bool maintainFov = true;
        float fovScale = 1.0f;

        template <typename T>
        void Read(inipp::Ini<char>& ini, const char* section, const char* key, T& value)
        {
            inipp::get_value(ini.sections[section], key, value);
            SPDLOG_INFO("[{}] {} = {}", section, key, value);
        }

        bool KeepsGameResolution()
        {
            return resolution == Size{ 1, 1 };
        }

        bool HasForcedResolution()
        {
            return resolution.IsValid() && !KeepsGameResolution();
        }

        void Load(const std::filesystem::path& path)
        {
            inipp::Ini<char> ini;
            std::ifstream file(path);
            if (!file)
                SPDLOG_WARN("OriARFix.ini not found, using the defaults.");
            ini.parse(file);
            Read(ini, "Resolution", "Width", resolution.width);
            Read(ini, "Resolution", "Height", resolution.height);
            Read(ini, "FOV", "MaintainFOV", maintainFov);
            Read(ini, "FOV", "FOVScale", fovScale);
        }
    }
}

namespace Game
{
    namespace
    {
        constexpr std::uintptr_t aspectManagerFixedUpdate = 0x841680;
        constexpr std::uintptr_t maintainAspectLateUpdate = 0x9F7780;
        constexpr std::uintptr_t originalRatioConstant = 0x3BD1C98;

        float* ratioConstant = nullptr;

        int (*getScreenWidth)(MethodInfo) = nullptr;
        int (*getScreenHeight)(MethodInfo) = nullptr;
        bool (*isFullScreen)(MethodInfo) = nullptr;
        int (*getFullScreenMode)(MethodInfo) = nullptr;
        void (*setResolution)(int width, int height, int fullScreenMode, MethodInfo) = nullptr;

        void (*setRect)(Camera, Rect*, MethodInfo) = nullptr;
        void (*getProjectionMatrix)(Matrix4x4*, Camera, MethodInfo) = nullptr;
        void (*setProjectionMatrix)(Camera, Matrix4x4*, MethodInfo) = nullptr;
        float (*getFieldOfView)(Camera, MethodInfo) = nullptr;
        float (*getOrthographicSize)(Camera, MethodInfo) = nullptr;

        template <typename T>
        void Bind(T& target, std::uintptr_t base, std::uintptr_t offset)
        {
            target = reinterpret_cast<T>(base + offset);
        }

        bool IsSupported(HMODULE module)
        {
            const auto base = reinterpret_cast<std::uintptr_t>(module);
            const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            if (headers->OptionalHeader.SizeOfImage < originalRatioConstant + sizeof(float))
                return false;
            return std::abs(*reinterpret_cast<const float*>(base + originalRatioConstant) - originalRatio) < 0.0001f;
        }

        void Resolve(HMODULE module)
        {
            const auto base = reinterpret_cast<std::uintptr_t>(module);
            Bind(ratioConstant, base, originalRatioConstant);
            Bind(getScreenWidth, base, 0x297AB50);
            Bind(getScreenHeight, base, 0x297ABA0);
            Bind(isFullScreen, base, 0x3FC3D0);
            Bind(getFullScreenMode, base, 0x3FC470);
            Bind(setResolution, base, 0x297AE30);
            Bind(setRect, base, 0x2422D20);
            Bind(getProjectionMatrix, base, 0x2423520);
            Bind(setProjectionMatrix, base, 0x24235D0);
            Bind(getFieldOfView, base, 0x24211B0);
            Bind(getOrthographicSize, base, 0x2421670);
        }

        Size ScreenSize()
        {
            return { getScreenWidth(nullptr), getScreenHeight(nullptr) };
        }
    }
}

namespace Resolution
{
    namespace
    {
        Size lastScreen;
        Size lastMonitor;
        int lastMode = -1;

        HWND FindGameWindow()
        {
            static HWND window = nullptr;
            if (IsWindow(window))
                return window;
            window = nullptr;
            EnumWindows([](HWND candidate, LPARAM) -> BOOL {
                DWORD process = 0;
                wchar_t className[32]{};
                GetWindowThreadProcessId(candidate, &process);
                GetClassNameW(candidate, className, static_cast<int>(std::size(className)));
                if (process != GetCurrentProcessId() || std::wstring_view(className) != L"UnityWndClass")
                    return TRUE;
                window = candidate;
                return FALSE;
            }, 0);
            return window;
        }

        Size MonitorSize()
        {
            MONITORINFO info{ sizeof(info) };
            const HWND window = FindGameWindow();
            if (!window || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info))
                return {};
            return { info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top };
        }

        Size WantedSize(const Size& screen, const Size& monitor)
        {
            if (Config::HasForcedResolution())
                return Config::resolution;
            if (!Game::isFullScreen(nullptr))
                return screen;
            if (Config::KeepsGameResolution())
                return { static_cast<int>(std::lround(screen.height * monitor.Ratio())), screen.height };
            return monitor;
        }

        void Apply()
        {
            const Size screen = Game::ScreenSize();
            const Size monitor = MonitorSize();
            const int mode = Game::getFullScreenMode(nullptr);
            if (!screen.IsValid() || !monitor.IsValid() || (screen == lastScreen && monitor == lastMonitor && mode == lastMode))
                return;
            lastScreen = screen;
            lastMonitor = monitor;
            lastMode = mode;

            const Size wanted = WantedSize(screen, monitor);
            if (std::abs(wanted.width - screen.width) <= 1 && wanted.height == screen.height)
                return;
            SPDLOG_INFO("Resolution {}x{} -> {}x{}.", screen.width, screen.height, wanted.width, wanted.height);
            Game::setResolution(wanted.width, wanted.height, mode, nullptr);
        }
    }
}

namespace View
{
    namespace
    {
        SafetyHookInline aspectManagerHook;
        SafetyHookInline maintainAspectHook;
        float ratio = originalRatio;

        void UpdateRatio()
        {
            const Size screen = Game::ScreenSize();
            if (!screen.IsValid() || screen.Ratio() == ratio)
                return;
            ratio = screen.Ratio();
            Memory::Write(reinterpret_cast<std::uint8_t*>(Game::ratioConstant), ratio);
            SPDLOG_INFO("Aspect ratio {:.4f}, screen {}x{}.", ratio, screen.width, screen.height);
        }

        void KeepOriginalWidth(Camera camera)
        {
            const float narrowScale = std::min(1.0f, ratio / originalRatio);
            Matrix4x4 matrix;
            Game::getProjectionMatrix(&matrix, camera, nullptr);

            const bool isPerspective = std::abs(matrix.m33) < 0.01f;
            const bool isOrthographic = std::abs(matrix.m33 - 1.0f) < 0.01f;
            if (isPerspective)
            {
                const float halfAngle = Game::getFieldOfView(camera, nullptr) * std::numbers::pi_v<float> / 360.0f;
                matrix.m11 = narrowScale * Config::fovScale / std::tan(halfAngle);
            }
            else if (const float size = Game::getOrthographicSize(camera, nullptr); isOrthographic && size > 0.001f)
            {
                matrix.m11 = narrowScale / size;
            }
            else
            {
                return;
            }
            matrix.m00 = matrix.m11 / ratio;
            Game::setProjectionMatrix(camera, &matrix, nullptr);
        }

        void OnAspectManagerFixedUpdate(void* self, MethodInfo method)
        {
            Resolution::Apply();
            UpdateRatio();
            aspectManagerHook.unsafe_call<void>(self, method);
        }

        void OnMaintainAspectLateUpdate(void* self, MethodInfo)
        {
            constexpr std::uintptr_t cameraField = 0x30;
            const Camera camera = self ? *reinterpret_cast<Camera*>(reinterpret_cast<std::uintptr_t>(self) + cameraField) : nullptr;
            if (!camera)
                return;
            UpdateRatio();
            Rect wholeScreen{ 0.0f, 0.0f, 1.0f, 1.0f };
            Game::setRect(camera, &wholeScreen, nullptr);
            if (Config::maintainFov)
                KeepOriginalWidth(camera);
        }

        template <typename T>
        bool Install(SafetyHookInline& hook, std::uintptr_t address, T replacement, const char* name)
        {
            auto created = SafetyHookInline::create(address, replacement, SafetyHookInline::StartDisabled);
            if (created)
                hook = std::move(*created);
            const bool installed = created && hook.enable();
            SPDLOG_INFO("{}: {}", name, installed ? "hooked" : "FAILED");
            return installed;
        }

        void InstallHooks(HMODULE module)
        {
            const auto base = reinterpret_cast<std::uintptr_t>(module);
            Install(aspectManagerHook, base + Game::aspectManagerFixedUpdate, OnAspectManagerFixedUpdate, "AspectRatioManager.FixedUpdate");
            Install(maintainAspectHook, base + Game::maintainAspectLateUpdate, OnMaintainAspectLateUpdate, "MaintainAspectRatio.LateUpdate");
        }
    }
}

namespace
{
    std::filesystem::path FolderOf(HMODULE module)
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(module, path, MAX_PATH);
        return std::filesystem::path(path).parent_path();
    }

    void StartLog(const std::filesystem::path& folder)
    {
        try
        {
            spdlog::set_default_logger(spdlog::basic_logger_mt("OriARFix", (folder / "OriARFix.log").string(), true));
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            SPDLOG_INFO("OriARFix {}", sFixVersion);
        }
        catch (const spdlog::spdlog_ex&)
        {
        }
    }

    HMODULE WaitForModule(const wchar_t* name)
    {
        constexpr DWORD checkIntervalMilliseconds = 5;
        HMODULE module = nullptr;
        while (!(module = GetModuleHandleW(name)))
            Sleep(checkIntervalMilliseconds);
        return module;
    }

    DWORD WINAPI Start(void* thisModule)
    {
        const auto folder = FolderOf(static_cast<HMODULE>(thisModule));
        StartLog(folder);
        Config::Load(folder / "OriARFix.ini");

        const HMODULE gameAssembly = WaitForModule(L"GameAssembly.dll");
        if (!Game::IsSupported(gameAssembly))
        {
            SPDLOG_ERROR("Unsupported game version, the mod is off.");
            return 0;
        }
        Game::Resolve(gameAssembly);
        View::InstallHooks(gameAssembly);
        return 0;
    }

    bool IsGameProcess()
    {
        return GetModuleHandleW(L"UnityPlayer.dll") != nullptr;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH && IsGameProcess())
    {
        DisableThreadLibraryCalls(module);
        if (const HANDLE thread = CreateThread(nullptr, 0, Start, module, 0, nullptr))
        {
            SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);
            CloseHandle(thread);
        }
    }
    return TRUE;
}
