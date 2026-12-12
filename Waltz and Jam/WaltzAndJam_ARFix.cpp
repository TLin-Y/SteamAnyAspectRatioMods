#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <mutex>
#include <numbers>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr const wchar_t* gameExecutable = L"WaltzAndJam.exe";
    constexpr const wchar_t* unityWindowClass = L"UnityWndClass";
    constexpr float gameAspect = 16.0f / 9.0f;

    using UnityObject = void*;
    using MethodInfo = void*;

    struct Size
    {
        int width = 0;
        int height = 0;

        bool operator==(const Size&) const = default;

        bool IsValid() const
        {
            return width > 0 && height > 0;
        }

        float Aspect() const
        {
            return static_cast<float>(width) / static_cast<float>(height);
        }
    };

    HMODULE thisModule = nullptr;

    void ReportFailure(const char* message)
    {
        SPDLOG_ERROR("{}", message);
        MessageBoxA(nullptr, message, sFixName.c_str(), MB_OK | MB_ICONERROR);
    }

    std::optional<std::filesystem::path> ModulePath(HMODULE module)
    {
        wchar_t path[32768]{};
        const DWORD length = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
        if (length == 0 || length >= std::size(path))
            return std::nullopt;
        return std::filesystem::path(path);
    }

    bool WaitUntil(const std::function<bool()>& condition)
    {
        constexpr DWORD pollMilliseconds = 5;
        constexpr int maxPolls = 12000;
        for (int poll = 0; poll < maxPolls; ++poll)
        {
            if (condition())
                return true;
            Sleep(pollMilliseconds);
        }
        return false;
    }

    template <typename Detour>
    bool InstallHook(SafetyHookInline& hook, void* target, Detour detour, const char* name)
    {
        if (!target)
        {
            SPDLOG_ERROR("{} not found.", name);
            return false;
        }
        auto created = SafetyHookInline::create(target, reinterpret_cast<void*>(detour), SafetyHookInline::StartDisabled);
        if (!created)
        {
            SPDLOG_ERROR("Cannot hook {}: error {}.", name, static_cast<int>(created.error().type));
            return false;
        }
        hook = std::move(*created);
        if (const auto enabled = hook.enable(); !enabled)
        {
            SPDLOG_ERROR("Cannot enable {} hook: error {}.", name, static_cast<int>(enabled.error().type));
            return false;
        }
        SPDLOG_INFO("Hooked {}.", name);
        return true;
    }

    template <typename T>
    T& FieldAt(UnityObject object, std::size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
    }
}

namespace Il2Cpp
{
    namespace
    {
        using Class = void*;
        using Handle = std::uintptr_t;

        HMODULE gameAssembly = nullptr;

        struct Exports
        {
            void* (*getDomain)();
            const void** (*getAssemblies)(const void* domain, std::size_t* count);
            const void* (*getImage)(const void* assembly);
            Class (*getClass)(const void* image, const char* space, const char* name);
            MethodInfo (*getMethod)(Class type, const char* name, int parameterCount);
            void* (*getField)(Class type, const char* name);
            std::size_t (*getFieldOffset)(void* field);
            Class (*getObjectClass)(UnityObject object);
            void* (*resolveInternalCall)(const char* name);
            void* runtimeInvoke;
            const void* (*getClassType)(Class type);
            UnityObject (*getTypeObject)(const void* type);
            Handle (*newHandle)(UnityObject object, bool pinned);
            UnityObject (*getHandleTarget)(Handle handle);
            void (*freeHandle)(Handle handle);
        };
        Exports exports{};

        template <typename Function>
        bool LoadExport(Function& function, const char* name)
        {
            function = reinterpret_cast<Function>(GetProcAddress(gameAssembly, name));
            if (!function)
                SPDLOG_ERROR("{} is not exported.", name);
            return function != nullptr;
        }

        bool LoadExports()
        {
            return LoadExport(exports.getDomain, "il2cpp_domain_get") &&
                   LoadExport(exports.getAssemblies, "il2cpp_domain_get_assemblies") &&
                   LoadExport(exports.getImage, "il2cpp_assembly_get_image") &&
                   LoadExport(exports.getClass, "il2cpp_class_from_name") &&
                   LoadExport(exports.getMethod, "il2cpp_class_get_method_from_name") &&
                   LoadExport(exports.getField, "il2cpp_class_get_field_from_name") &&
                   LoadExport(exports.getFieldOffset, "il2cpp_field_get_offset") &&
                   LoadExport(exports.getObjectClass, "il2cpp_object_get_class") &&
                   LoadExport(exports.resolveInternalCall, "il2cpp_resolve_icall") &&
                   LoadExport(exports.runtimeInvoke, "il2cpp_runtime_invoke") &&
                   LoadExport(exports.getClassType, "il2cpp_class_get_type") &&
                   LoadExport(exports.getTypeObject, "il2cpp_type_get_object") &&
                   LoadExport(exports.newHandle, "il2cpp_gchandle_new") &&
                   LoadExport(exports.getHandleTarget, "il2cpp_gchandle_get_target") &&
                   LoadExport(exports.freeHandle, "il2cpp_gchandle_free");
        }

        bool WaitForGameAssembly()
        {
            return WaitUntil([] { return (gameAssembly = GetModuleHandleW(L"GameAssembly.dll")) != nullptr; });
        }

        template <typename Function>
        bool FindInternalCall(Function& function, const char* name)
        {
            function = reinterpret_cast<Function>(exports.resolveInternalCall(name));
            if (!function)
                SPDLOG_ERROR("{} not found.", name);
            return function != nullptr;
        }

        Class FindClass(const char* space, const char* name)
        {
            std::size_t count = 0;
            const void** const assemblies = exports.getAssemblies(exports.getDomain(), &count);
            for (std::size_t i = 0; assemblies && i < count; ++i)
            {
                const void* const image = exports.getImage(assemblies[i]);
                if (const Class found = image ? exports.getClass(image, space, name) : nullptr)
                    return found;
            }
            SPDLOG_ERROR("Class {}.{} not found.", space, name);
            return nullptr;
        }

        void* FindMethodCode(Class type, const char* name, int parameterCount)
        {
            const MethodInfo method = type ? exports.getMethod(type, name, parameterCount) : nullptr;
            return method ? *static_cast<void**>(method) : nullptr;
        }

        template <typename Function>
        bool FindMethod(Function& function, Class type, const char* name, int parameterCount)
        {
            function = reinterpret_cast<Function>(FindMethodCode(type, name, parameterCount));
            if (!function)
                SPDLOG_ERROR("Method {} not found.", name);
            return function != nullptr;
        }

        std::optional<std::size_t> FindFieldOffset(Class type, const char* name)
        {
            void* const field = type ? exports.getField(type, name) : nullptr;
            if (!field)
            {
                SPDLOG_ERROR("Field {} not found.", name);
                return std::nullopt;
            }
            return exports.getFieldOffset(field);
        }
    }
}

namespace Unity
{
    namespace
    {
        enum class FullScreenMode : int
        {
            FullScreenWindow = 1,
            Windowed = 3
        };

        struct RefreshRate
        {
            std::uint32_t numerator;
            std::uint32_t denominator;
        };

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            FullScreenMode (*getFullScreenMode)();
            void (*setResolution)(int width, int height, FullScreenMode mode, const RefreshRate* refreshRate);
        };
        ScreenCalls screen{};

        bool IsAlive(UnityObject object)
        {
            constexpr std::size_t nativeObjectOffset = 0x10;
            return object && FieldAt<void*>(object, nativeObjectOffset) != nullptr;
        }

        bool ResolveCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution_Injected");
        }
    }
}

namespace Config
{
    namespace
    {
        struct FloatRange
        {
            float min;
            float max;
        };

        enum class HudLayout : int
        {
            ScreenEdges = 0,
            Centered = 1,
            CenteredOnWideScreens = 2
        };

        constexpr FloatRange fovRange{ 0.5f, 2.0f };
        constexpr int maxDimension = 16384;

        std::atomic<float> fovMultiplier = 1.0f;
        std::atomic<HudLayout> hudLayout = HudLayout::CenteredOnWideScreens;
        std::atomic<bool> skipIntro = true;
        std::atomic<bool> edgeBlur = false;
        std::atomic<std::uint64_t> packedResolution = 0;
        std::filesystem::path iniPath;
        std::optional<std::filesystem::file_time_type> loadedWriteTime;

        bool RunningOnMacOS()
        {
            using GetHostVersion = void(CDECL*)(const char** systemName, const char** release);
            const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            const auto getHostVersion = ntdll
                ? reinterpret_cast<GetHostVersion>(GetProcAddress(ntdll, "wine_get_host_version"))
                : nullptr;
            if (!getHostVersion)
                return false;
            const char* systemName = nullptr;
            const char* release = nullptr;
            getHostVersion(&systemName, &release);
            return systemName && std::strcmp(systemName, "Darwin") == 0;
        }

        std::string ReadAsciiText(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key)
        {
            wchar_t wide[64]{};
            GetPrivateProfileStringW(section, key, L"", wide, static_cast<DWORD>(std::size(wide)), ini.c_str());
            std::string ascii;
            for (const wchar_t* character = wide; *character && *character < 0x80; ++character)
                ascii.push_back(static_cast<char>(*character));
            return ascii;
        }

        bool ReadBool(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key, bool fallback)
        {
            const std::string text = ReadAsciiText(ini, section, key);
            if (text.empty())
                return fallback;
            return _stricmp(text.c_str(), "true") == 0 || text == "1";
        }

        float ReadScale(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key, FloatRange range)
        {
            const std::string text = ReadAsciiText(ini, section, key);
            if (text.empty())
                return 1.0f;
            float value = 0.0f;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && value >= range.min && value <= range.max)
                return value;
            SPDLOG_WARN("{} must be {}-{}; using 1.0.", text, range.min, range.max);
            return 1.0f;
        }

        HudLayout ReadHudLayout(const std::filesystem::path& ini)
        {
            constexpr int fallback = static_cast<int>(HudLayout::CenteredOnWideScreens);
            const int value = static_cast<int>(GetPrivateProfileIntW(L"HUD", L"Layout", fallback, ini.c_str()));
            return static_cast<HudLayout>(value >= 0 && value <= fallback ? value : fallback);
        }

        std::optional<Size> ReadCustomResolution(const std::filesystem::path& ini)
        {
            const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str())),
                             static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str())) };
            if (!size.IsValid() || size.width > maxDimension || size.height > maxDimension)
                return std::nullopt;
            if (RunningOnMacOS())
            {
                SPDLOG_INFO("macOS host: using the screen size instead of {}x{}.", size.width, size.height);
                return std::nullopt;
            }
            return size;
        }

        std::optional<Size> CustomResolution()
        {
            const std::uint64_t packed = packedResolution.load();
            const Size size{ static_cast<int>(packed & 0xFFFFFFFF), static_cast<int>(packed >> 32) };
            return size.IsValid() ? std::optional<Size>(size) : std::nullopt;
        }

        float FovMultiplier()
        {
            return fovMultiplier.load();
        }

        HudLayout Hud()
        {
            return hudLayout.load();
        }

        bool EdgeBlur()
        {
            return edgeBlur.load();
        }

        bool SkipIntro()
        {
            return skipIntro.load();
        }

        std::optional<std::filesystem::file_time_type> WriteTime()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(iniPath, error);
            return error ? std::nullopt : std::optional(time);
        }

        void Load(const std::filesystem::path& ini)
        {
            iniPath = ini;
            loadedWriteTime = WriteTime();
            fovMultiplier = ReadScale(ini, L"FOV", L"Multiplier", fovRange);
            hudLayout = ReadHudLayout(ini);
            skipIntro = ReadBool(ini, L"Intro", L"Skip", true);
            edgeBlur = ReadBool(ini, L"Graphics", L"EdgeBlur", false);
            const Size size = ReadCustomResolution(ini).value_or(Size{});
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen), FOV Multiplier={:.3f}, HUD Layout={}, Skip intro={}, Edge blur={}.",
                        size.width, size.height, FovMultiplier(), static_cast<int>(Hud()), SkipIntro(), EdgeBlur());
        }

        bool ReloadIfEdited()
        {
            const auto time = WriteTime();
            if (!time || time == loadedWriteTime)
                return false;
            SPDLOG_INFO("{}.ini changed.", sFixName);
            Load(iniPath);
            return true;
        }
    }
}

namespace Window
{
    namespace
    {
        BOOL CALLBACK StoreIfGameWindow(HWND window, LPARAM result)
        {
            DWORD processId = 0;
            GetWindowThreadProcessId(window, &processId);
            const bool isTopLevel = IsWindowVisible(window) && !GetWindow(window, GW_OWNER);
            if (processId != GetCurrentProcessId() || !isTopLevel)
                return TRUE;
            wchar_t className[64]{};
            if (!GetClassNameW(window, className, static_cast<int>(std::size(className))) ||
                std::wcscmp(className, unityWindowClass) != 0)
                return TRUE;
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }

        HWND Find()
        {
            HWND window = nullptr;
            EnumWindows(StoreIfGameWindow, reinterpret_cast<LPARAM>(&window));
            return window;
        }

        RECT MonitorArea(HWND window)
        {
            const HMONITOR monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
                                            : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO info{ sizeof(info) };
            return GetMonitorInfoW(monitor, &info) ? info.rcMonitor : RECT{};
        }

        Size SizeOf(const RECT& area)
        {
            return { area.right - area.left, area.bottom - area.top };
        }

        Size ShrinkToFit(Size size, Size bounds)
        {
            const float scale = (std::min)({ 1.0f, static_cast<float>(bounds.width) / size.width,
                                             static_cast<float>(bounds.height) / size.height });
            return { (std::max)(1, static_cast<int>(std::lround(size.width * scale))),
                     (std::max)(1, static_cast<int>(std::lround(size.height * scale))) };
        }

        Size WantedSize(HWND window)
        {
            const Size monitor = SizeOf(MonitorArea(window));
            const auto custom = Config::CustomResolution();
            if (!custom || !monitor.IsValid())
                return monitor;
            return ShrinkToFit(*custom, monitor);
        }

        RECT CenteredArea(Size size, const RECT& bounds)
        {
            const Size outer = SizeOf(bounds);
            const LONG left = bounds.left + (outer.width - size.width) / 2;
            const LONG top = bounds.top + (outer.height - size.height) / 2;
            return { left, top, left + size.width, top + size.height };
        }

        void MakeBorderless(HWND window)
        {
            constexpr LONG_PTR frameStyles = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
            const Size size = WantedSize(window);
            if (!size.IsValid())
                return;
            const RECT wanted = CenteredArea(size, MonitorArea(window));
            RECT current{};
            GetWindowRect(window, &current);
            const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
            const bool hasFrame = (style & frameStyles) != 0;
            if (!hasFrame && EqualRect(&current, &wanted))
                return;
            if (hasFrame)
                SetWindowLongPtrW(window, GWL_STYLE, (style & ~frameStyles) | WS_POPUP);
            SetWindowPos(window, nullptr, wanted.left, wanted.top, size.width, size.height,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            SPDLOG_INFO("Borderless window {}x{} at {},{}.", size.width, size.height, wanted.left, wanted.top);
        }

        void KeepBorderlessForever()
        {
            for (;; Sleep(250))
            {
                const HWND window = Find();
                if (window && !IsIconic(window) && Config::CustomResolution())
                    MakeBorderless(window);
            }
        }
    }
}

namespace Resolution
{
    namespace
    {
        SafetyHookInline setResolutionHook;

        Size Current()
        {
            return { Unity::screen.getWidth(), Unity::screen.getHeight() };
        }

        void OnSetResolution(int width, int height, Unity::FullScreenMode mode, const Unity::RefreshRate* refreshRate)
        {
            const Size wanted = Window::WantedSize(Window::Find());
            if (!wanted.IsValid())
            {
                setResolutionHook.call<void>(width, height, mode, refreshRate);
                return;
            }
            const auto wantedMode = Config::CustomResolution() ? Unity::FullScreenMode::Windowed
                                                             : Unity::FullScreenMode::FullScreenWindow;
            if (Current() == wanted && Unity::screen.getFullScreenMode() == wantedMode)
                return;
            const Unity::RefreshRate defaultRefreshRate{ 0, 1 };
            SPDLOG_INFO("Resolution request {}x{} (mode {}) -> {}x{} (mode {}).", width, height,
                        static_cast<int>(mode), wanted.width, wanted.height, static_cast<int>(wantedMode));
            setResolutionHook.call<void>(wanted.width, wanted.height, wantedMode, &defaultRefreshRate);
        }

        void Reapply()
        {
            const Size current = Current();
            OnSetResolution(current.width, current.height, Unity::screen.getFullScreenMode(), nullptr);
        }

        void ReapplyIfChanged()
        {
            constexpr ULONGLONG checkIntervalMilliseconds = 1000;
            constexpr int maxFailedAttempts = 10;
            static ULONGLONG nextCheck = 0;
            static int failedAttempts = 0;

            const ULONGLONG now = GetTickCount64();
            if (now < nextCheck)
                return;
            nextCheck = now + checkIntervalMilliseconds;
            if (Config::ReloadIfEdited())
                failedAttempts = 0;
            if (failedAttempts >= maxFailedAttempts)
                return;

            const Size wanted = Window::WantedSize(Window::Find());
            if (!wanted.IsValid() || Current() == wanted)
            {
                failedAttempts = 0;
                return;
            }
            ++failedAttempts;
            Reapply();
        }

        bool Install()
        {
            return InstallHook(setResolutionHook, reinterpret_cast<void*>(Unity::screen.setResolution),
                               OnSetResolution, "Screen.SetResolution");
        }
    }
}

namespace FieldOfView
{
    namespace
    {
        struct AppliedView
        {
            float original = 0.0f;
            float applied = 0.0f;
        };

        SafetyHookInline pushStateHook;
        UnityObject (*getOutputCamera)(UnityObject brain, MethodInfo method) = nullptr;
        float (*getFieldOfView)(UnityObject camera, MethodInfo method) = nullptr;
        void (*setFieldOfView)(UnityObject camera, float degrees, MethodInfo method) = nullptr;
        std::unordered_map<UnityObject, AppliedView> appliedViews;

        float Widen(float verticalDegrees, float multiplier)
        {
            constexpr float degreesToRadians = std::numbers::pi_v<float> / 180.0f;
            const float halfTangent = std::tan(verticalDegrees * 0.5f * degreesToRadians) * multiplier;
            return 2.0f * std::atan(halfTangent) / degreesToRadians;
        }

        float VerticalMultiplier()
        {
            const Size screen = Resolution::Current();
            const float keepWidth = screen.IsValid() ? (std::max)(1.0f, gameAspect / screen.Aspect()) : 1.0f;
            return keepWidth * Config::FovMultiplier();
        }

        void OnPushState(UnityObject brain, void* state, MethodInfo method)
        {
            const UnityObject camera = getOutputCamera(brain, nullptr);
            if (!camera)
            {
                pushStateHook.call<void>(brain, state, method);
                return;
            }
            AppliedView& view = appliedViews[camera];
            if (getFieldOfView(camera, nullptr) == view.applied)
                setFieldOfView(camera, view.original, nullptr);
            pushStateHook.call<void>(brain, state, method);
            view.original = getFieldOfView(camera, nullptr);
            setFieldOfView(camera, Widen(view.original, VerticalMultiplier()), nullptr);
            view.applied = getFieldOfView(camera, nullptr);
        }

        bool Install()
        {
            const auto camera = Il2Cpp::FindClass("UnityEngine", "Camera");
            const auto brain = Il2Cpp::FindClass("Cinemachine", "CinemachineBrain");
            return Il2Cpp::FindMethod(getFieldOfView, camera, "get_fieldOfView", 0) &&
                   Il2Cpp::FindMethod(setFieldOfView, camera, "set_fieldOfView", 1) &&
                   Il2Cpp::FindMethod(getOutputCamera, brain, "get_OutputCamera", 0) &&
                   InstallHook(pushStateHook, Il2Cpp::FindMethodCode(brain, "PushStateToUnityCamera", 1), OnPushState,
                               "CinemachineBrain.PushStateToUnityCamera");
        }
    }
}

namespace InterfaceScale
{
    namespace
    {
        enum class ScreenMatchMode : int
        {
            Expand = 1
        };

        SafetyHookInline scaleHook;
        std::size_t screenMatchModeOffset = 0;

        void OnScaleWithScreenSize(UnityObject scaler, MethodInfo method)
        {
            FieldAt<ScreenMatchMode>(scaler, screenMatchModeOffset) = ScreenMatchMode::Expand;
            scaleHook.call<void>(scaler, method);
        }

        bool Install()
        {
            const auto scaler = Il2Cpp::FindClass("UnityEngine.UI", "CanvasScaler");
            const auto screenMatchMode = Il2Cpp::FindFieldOffset(scaler, "m_ScreenMatchMode");
            if (!screenMatchMode)
                return false;
            screenMatchModeOffset = *screenMatchMode;
            return InstallHook(scaleHook, Il2Cpp::FindMethodCode(scaler, "HandleScaleWithScreenSize", 0),
                               OnScaleWithScreenSize, "CanvasScaler.HandleScaleWithScreenSize");
        }
    }
}

namespace Layout
{
    namespace
    {
        struct Vector2
        {
            float x;
            float y;

            bool operator==(const Vector2&) const = default;
        };

        struct Rect
        {
            float x;
            float y;
            float width;
            float height;
        };

        struct Anchors
        {
            Vector2 min;
            Vector2 max;

            bool operator==(const Anchors&) const = default;
        };

        struct Color
        {
            float red;
            float green;
            float blue;
            float alpha;
        };

        constexpr Color black{ 0.0f, 0.0f, 0.0f, 1.0f };
        constexpr Anchors fullScreen{ { 0.0f, 0.0f }, { 1.0f, 1.0f } };

        struct Methods
        {
            UnityObject (*getTransform)(UnityObject component, MethodInfo);
            UnityObject (*getComponent)(UnityObject component, UnityObject type, MethodInfo);
            UnityObject (*getParent)(UnityObject transform, MethodInfo);
            UnityObject (*getChild)(UnityObject transform, int index, MethodInfo);
            int (*getChildCount)(UnityObject transform, MethodInfo);
            Vector2 (*getAnchorMin)(UnityObject transform, MethodInfo);
            Vector2 (*getAnchorMax)(UnityObject transform, MethodInfo);
            void (*setAnchorMin)(UnityObject transform, Vector2 value, MethodInfo);
            void (*setAnchorMax)(UnityObject transform, Vector2 value, MethodInfo);
            Vector2 (*getSizeDelta)(UnityObject transform, MethodInfo);
            void (*setSizeDelta)(UnityObject transform, Vector2 value, MethodInfo);
            UnityObject (*getSprite)(UnityObject image, MethodInfo);
            Rect (*getSpriteRect)(UnityObject sprite, MethodInfo);
            void (*setColor)(UnityObject image, const Color* color, MethodInfo);
        };
        Methods methods{};

        struct ComponentTypes
        {
            Il2Cpp::Class rectTransform;
            Il2Cpp::Class image;
            Il2Cpp::Class uiBase;
            Il2Cpp::Class popup;
            Il2Cpp::Class title;
            Il2Cpp::Class pauseMenu;
            Il2Cpp::Class inGameHud;
            Il2Cpp::Class lowHealth;
        };
        ComponentTypes types{};

        SafetyHookInline imageEnabledHook;
        SafetyHookInline hudStartedHook;
        SafetyHookInline pauseOpenedHook;
        std::unordered_map<UnityObject, Anchors> fittedLayers;
        std::vector<Il2Cpp::Handle> enabledImages;
        std::vector<Il2Cpp::Handle> startedHuds;

        UnityObject Component(UnityObject transform, Il2Cpp::Class type)
        {
            const UnityObject typeObject = Il2Cpp::exports.getTypeObject(Il2Cpp::exports.getClassType(type));
            return methods.getComponent(transform, typeObject, nullptr);
        }

        Anchors GetAnchors(UnityObject transform)
        {
            return { methods.getAnchorMin(transform, nullptr), methods.getAnchorMax(transform, nullptr) };
        }

        void SetAnchors(UnityObject transform, const Anchors& anchors)
        {
            methods.setAnchorMin(transform, anchors.min, nullptr);
            methods.setAnchorMax(transform, anchors.max, nullptr);
        }

        bool IsFullScreen(UnityObject transform)
        {
            return Component(transform, types.rectTransform) && GetAnchors(transform) == fullScreen;
        }

        Anchors Centered(float width, float height)
        {
            return { { (1.0f - width) / 2.0f, (1.0f - height) / 2.0f }, { (1.0f + width) / 2.0f, (1.0f + height) / 2.0f } };
        }

        float RelativeAspect()
        {
            const Size screen = Resolution::Current();
            return screen.IsValid() ? screen.Aspect() / gameAspect : 1.0f;
        }

        Anchors GameArea()
        {
            const float relative = RelativeAspect();
            return Centered((std::min)(1.0f, 1.0f / relative), (std::min)(1.0f, relative));
        }

        bool CentersHud()
        {
            switch (Config::Hud())
            {
            case Config::HudLayout::ScreenEdges:
                return false;
            case Config::HudLayout::Centered:
                return RelativeAspect() != 1.0f;
            default:
                return RelativeAspect() > 1.0f;
            }
        }

        Anchors ScreenAreaInsideGameArea()
        {
            const float relative = RelativeAspect();
            return Centered((std::max)(1.0f, relative), (std::max)(1.0f, 1.0f / relative));
        }

        bool ShowsWidePicture(UnityObject image)
        {
            constexpr float minimumWidth = 1000.0f;
            constexpr float aspectTolerance = 0.05f;
            const UnityObject sprite = image ? methods.getSprite(image, nullptr) : nullptr;
            if (!sprite)
                return false;
            const Rect rect = methods.getSpriteRect(sprite, nullptr);
            return rect.width >= minimumWidth && std::fabs(rect.width / rect.height - gameAspect) < aspectTolerance;
        }

        template <typename Action>
        void ForEachChild(UnityObject transform, Action action)
        {
            const int count = methods.getChildCount(transform, nullptr);
            for (int i = 0; i < count; ++i)
                action(methods.getChild(transform, i, nullptr));
        }

        UnityObject OutermostMenu(UnityObject transform)
        {
            UnityObject menu = nullptr;
            for (; transform; transform = methods.getParent(transform, nullptr))
                if (Component(transform, types.uiBase))
                    menu = transform;
            return menu;
        }

        Anchors InsideGameArea(const Anchors& anchors)
        {
            const Anchors area = GameArea();
            const auto map = [&](const Vector2& point) {
                return Vector2{ std::lerp(area.min.x, area.max.x, point.x), std::lerp(area.min.y, area.max.y, point.y) };
            };
            return { map(anchors.min), map(anchors.max) };
        }

        void FitToGameArea(UnityObject layer)
        {
            if (!Component(layer, types.rectTransform))
                return;
            const Anchors anchors = GetAnchors(layer);
            const auto fitted = fittedLayers.find(layer);
            if (fitted != fittedLayers.end() && fitted->second == anchors)
                return;
            SetAnchors(layer, InsideGameArea(anchors));
            fittedLayers[layer] = GetAnchors(layer);
        }

        void FitLayersToGameArea(UnityObject menu)
        {
            ForEachChild(menu, [](UnityObject contents) {
                ForEachChild(contents, [](UnityObject layer) {
                    const UnityObject image = Component(layer, types.image);
                    const bool isBackdrop = image && !ShowsWidePicture(image) && IsFullScreen(layer);
                    if (isBackdrop)
                        methods.setColor(image, &black, nullptr);
                    else
                        FitToGameArea(layer);
                });
            });
        }

        void ExtendPanelToScreenEdge(UnityObject layer)
        {
            constexpr float canvasWidth = 1920.0f;
            const float gap = canvasWidth * (RelativeAspect() - 1.0f) / 2.0f;
            const float layerWidth = methods.getSizeDelta(layer, nullptr).x;
            ForEachChild(layer, [&](UnityObject panel) {
                if (layerWidth > 0.0f && Component(panel, types.image) && IsFullScreen(panel))
                    SetAnchors(panel, { { -gap / layerWidth, 0.0f }, { 1.0f, 1.0f } });
            });
        }

        void CenterPopupControls(UnityObject popup)
        {
            const bool isWidePause = Component(popup, types.pauseMenu) && RelativeAspect() > 1.0f;
            ForEachChild(popup, [=](UnityObject contents) {
                ForEachChild(contents, [=](UnityObject layer) {
                    if (!Component(layer, types.rectTransform) || IsFullScreen(layer))
                        return;
                    FitToGameArea(layer);
                    if (isWidePause)
                        ExtendPanelToScreenEdge(layer);
                });
            });
        }

        void AdaptPicture(UnityObject picture, UnityObject menu)
        {
            const bool isNarrowTitle = Component(menu, types.title) && RelativeAspect() < 1.0f;
            if (!isNarrowTitle)
                FitLayersToGameArea(menu);
            else if (IsFullScreen(picture))
                SetAnchors(picture, Centered(1.0f / RelativeAspect(), 1.0f));
        }

        void AdaptMenuOf(UnityObject image)
        {
            const bool isPicture = ShowsWidePicture(image);
            if (RelativeAspect() == 1.0f || (!isPicture && !CentersHud()))
                return;
            const UnityObject transform = methods.getTransform(image, nullptr);
            const UnityObject menu = OutermostMenu(transform);
            if (!menu)
                return;
            if (isPicture)
                AdaptPicture(transform, menu);
            else if (Component(menu, types.popup) && !Component(menu, types.title))
                CenterPopupControls(menu);
        }

        void FitHudToGameArea(UnityObject hud)
        {
            const UnityObject transform = methods.getTransform(hud, nullptr);
            const UnityObject container = methods.getParent(transform, nullptr);
            if (!CentersHud() || !container || !IsFullScreen(container))
                return;
            SetAnchors(container, GameArea());
            ForEachChild(transform, [](UnityObject contents) {
                ForEachChild(contents, [](UnityObject layer) {
                    const bool isScreenEffect = Component(layer, types.image) || Component(layer, types.lowHealth);
                    if (isScreenEffect && IsFullScreen(layer))
                        SetAnchors(layer, ScreenAreaInsideGameArea());
                });
            });
        }

        void StretchToScreenHeight(UnityObject layer)
        {
            constexpr float canvasHeight = 1080.0f;
            constexpr float middle = 0.5f;
            if (!Component(layer, types.rectTransform))
                return;
            const Anchors anchors = GetAnchors(layer);
            const Vector2 size = methods.getSizeDelta(layer, nullptr);
            if (size.y != canvasHeight || anchors.min.y != middle || anchors.max.y != middle)
                return;
            SetAnchors(layer, { { anchors.min.x, 0.0f }, { anchors.max.x, 1.0f } });
            methods.setSizeDelta(layer, { size.x, 0.0f }, nullptr);
        }

        template <typename Action>
        void Process(std::vector<Il2Cpp::Handle>& handles, Action action)
        {
            for (const Il2Cpp::Handle handle : std::exchange(handles, {}))
            {
                const UnityObject object = Il2Cpp::exports.getHandleTarget(handle);
                if (Unity::IsAlive(object))
                    action(object);
                Il2Cpp::exports.freeHandle(handle);
            }
        }

        void ProcessPending()
        {
            Process(enabledImages, AdaptMenuOf);
            Process(startedHuds, FitHudToGameArea);
        }

        void OnImageEnabled(UnityObject image, MethodInfo method)
        {
            imageEnabledHook.call<void>(image, method);
            enabledImages.push_back(Il2Cpp::exports.newHandle(image, false));
        }

        void OnHudStarted(UnityObject hud, MethodInfo method)
        {
            hudStartedHook.call<void>(hud, method);
            startedHuds.push_back(Il2Cpp::exports.newHandle(hud, false));
        }

        void OnPauseOpened(UnityObject menu, MethodInfo method)
        {
            pauseOpenedHook.call<void>(menu, method);
            if (RelativeAspect() < 1.0f && !CentersHud())
                ForEachChild(methods.getTransform(menu, nullptr),
                             [](UnityObject contents) { ForEachChild(contents, StretchToScreenHeight); });
        }

        bool FindTypes()
        {
            using Il2Cpp::FindClass;
            types = { FindClass("UnityEngine", "RectTransform"),
                      FindClass("UnityEngine.UI", "Image"),
                      FindClass("", "UI_Base"),
                      FindClass("", "UI_Popup"),
                      FindClass("", "UI_Title"),
                      FindClass("", "UI_PauseMenu"),
                      FindClass("", "UI_InGame"),
                      FindClass("", "UI_LowHealth") };
            return types.rectTransform && types.image && types.uiBase && types.popup && types.title &&
                   types.pauseMenu && types.inGameHud && types.lowHealth;
        }

        bool FindMethods()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethod;
            const auto component = FindClass("UnityEngine", "Component");
            const auto transform = FindClass("UnityEngine", "Transform");
            return FindMethod(methods.getTransform, component, "get_transform", 0) &&
                   FindMethod(methods.getComponent, component, "GetComponent", 1) &&
                   FindMethod(methods.getParent, transform, "get_parent", 0) &&
                   FindMethod(methods.getChild, transform, "GetChild", 1) &&
                   FindMethod(methods.getChildCount, transform, "get_childCount", 0) &&
                   FindMethod(methods.getAnchorMin, types.rectTransform, "get_anchorMin", 0) &&
                   FindMethod(methods.getAnchorMax, types.rectTransform, "get_anchorMax", 0) &&
                   FindMethod(methods.setAnchorMin, types.rectTransform, "set_anchorMin", 1) &&
                   FindMethod(methods.setAnchorMax, types.rectTransform, "set_anchorMax", 1) &&
                   FindMethod(methods.getSizeDelta, types.rectTransform, "get_sizeDelta", 0) &&
                   FindMethod(methods.setSizeDelta, types.rectTransform, "set_sizeDelta", 1) &&
                   FindMethod(methods.setColor, types.image, "set_color", 1) &&
                   FindMethod(methods.getSprite, types.image, "get_sprite", 0) &&
                   FindMethod(methods.getSpriteRect, FindClass("UnityEngine", "Sprite"), "get_rect", 0);
        }

        bool Install()
        {
            return FindTypes() && FindMethods() &&
                   InstallHook(imageEnabledHook, Il2Cpp::FindMethodCode(types.image, "OnEnable", 0), OnImageEnabled,
                               "Image.OnEnable") &&
                   InstallHook(hudStartedHook, Il2Cpp::FindMethodCode(types.inGameHud, "Start", 0), OnHudStarted,
                               "UI_InGame.Start") &&
                   InstallHook(pauseOpenedHook, Il2Cpp::FindMethodCode(types.pauseMenu, "OnOpened", 0), OnPauseOpened,
                               "UI_PauseMenu.OnOpened");
        }
    }
}

namespace EdgeBlur
{
    namespace
    {
        SafetyHookInline executeHook;
        std::size_t componentOffset = 0;
        std::size_t blurSizeOffset = 0;

        void ClearBlurSize(UnityObject pass)
        {
            const UnityObject component = FieldAt<UnityObject>(pass, componentOffset);
            const UnityObject blurSize = component ? FieldAt<UnityObject>(component, blurSizeOffset) : nullptr;
            if (!blurSize)
                return;
            static const auto valueOffset = Il2Cpp::FindFieldOffset(Il2Cpp::exports.getObjectClass(blurSize), "m_Value");
            if (valueOffset)
                FieldAt<float>(blurSize, *valueOffset) = 0.0f;
        }

        void OnExecute(UnityObject pass, void* context, void* renderingData, MethodInfo method)
        {
            if (!Config::EdgeBlur())
                ClearBlurSize(pass);
            executeHook.call<void>(pass, context, renderingData, method);
        }

        bool Install()
        {
            const auto pass = Il2Cpp::FindClass("", "GBlurRoundRenderPass");
            const auto component = Il2Cpp::FindFieldOffset(pass, "Component");
            const auto blurSize = Il2Cpp::FindFieldOffset(Il2Cpp::FindClass("", "GBlurRoundVolumeComponent"), "blurSize");
            if (!component || !blurSize)
                return false;
            componentOffset = *component;
            blurSizeOffset = *blurSize;
            return InstallHook(executeHook, Il2Cpp::FindMethodCode(pass, "Execute", 2), OnExecute,
                               "GBlurRoundRenderPass.Execute");
        }
    }
}

namespace Intro
{
    namespace
    {
        SafetyHookInline startHook;
        std::size_t splashSceneOffset = 0;
        UnityObject splashSceneToFinish = nullptr;
        void (*finishSplash)(UnityObject splashScene, MethodInfo method) = nullptr;

        void OnStart(UnityObject splashUi, MethodInfo method)
        {
            const UnityObject splashScene = FieldAt<UnityObject>(splashUi, splashSceneOffset);
            if (!Config::SkipIntro() || !splashScene)
            {
                startHook.call<void>(splashUi, method);
                return;
            }
            splashSceneToFinish = splashScene;
        }

        void FinishPending()
        {
            if (const UnityObject splashScene = std::exchange(splashSceneToFinish, nullptr))
            {
                finishSplash(splashScene, nullptr);
                SPDLOG_INFO("Startup logos skipped.");
            }
        }

        bool Install()
        {
            const auto splashUi = Il2Cpp::FindClass("", "UI_SplashScene");
            const auto splashScene = Il2Cpp::FindFieldOffset(splashUi, "_splashScene");
            if (!splashScene)
                return false;
            splashSceneOffset = *splashScene;
            return Il2Cpp::FindMethod(finishSplash, Il2Cpp::FindClass("", "SplashScene"), "FinishSplash", 0) &&
                   InstallHook(startHook, Il2Cpp::FindMethodCode(splashUi, "Start", 0), OnStart, "UI_SplashScene.Start");
        }
    }
}

namespace Frame
{
    namespace
    {
        SafetyHookInline beforeCanvasesHook;

        void OnBeforeCanvases(MethodInfo method)
        {
            Resolution::ReapplyIfChanged();
            Layout::ProcessPending();
            beforeCanvasesHook.call<void>(method);
            Intro::FinishPending();
        }

        bool Install()
        {
            return InstallHook(beforeCanvasesHook,
                               Il2Cpp::FindMethodCode(Il2Cpp::FindClass("UnityEngine", "Canvas"),
                                                      "SendPreWillRenderCanvases", 0),
                               OnBeforeCanvases, "Canvas.SendPreWillRenderCanvases");
        }
    }
}

namespace Startup
{
    namespace
    {
        SafetyHookInline runtimeInvokeHook;
        std::once_flag firstInvoke;

        bool InstallRequiredHooks()
        {
            return Unity::ResolveCalls() && Resolution::Install() && FieldOfView::Install() && InterfaceScale::Install() &&
                   Frame::Install();
        }

        void InstallOptionalHooks()
        {
            if (!Layout::Install())
                SPDLOG_WARN("Menu and HUD layout is off for this game version.");
            if (!EdgeBlur::Install())
                SPDLOG_WARN("Edge blur option is off for this game version.");
            if (!Intro::Install())
                SPDLOG_WARN("Intro skip is off for this game version.");
        }

        UnityObject OnRuntimeInvoke(MethodInfo method, UnityObject object, void** arguments, UnityObject* exception)
        {
            std::call_once(firstInvoke, [] {
                if (InstallRequiredHooks())
                    InstallOptionalHooks();
                else
                    ReportFailure("WaltzAndJam_ARFix: unsupported game version. See WaltzAndJam_ARFix.log.");
            });
            return runtimeInvokeHook.unsafe_call<UnityObject>(method, object, arguments, exception);
        }

        bool Install()
        {
            return InstallHook(runtimeInvokeHook, Il2Cpp::exports.runtimeInvoke, OnRuntimeInvoke, "il2cpp_runtime_invoke");
        }
    }
}

namespace
{
    DWORD WINAPI Setup(void*)
    {
        if (!Il2Cpp::WaitForGameAssembly() || !Il2Cpp::LoadExports() || !Startup::Install())
        {
            ReportFailure("WaltzAndJam_ARFix: GameAssembly.dll is not usable. The fix is not active.");
            return 1;
        }
        if (WaitUntil([] { return Window::Find() != nullptr; }))
            Window::KeepBorderlessForever();
        return 0;
    }

    bool IsGameProcess()
    {
        const auto executable = ModulePath(nullptr);
        return executable && _wcsicmp(executable->filename().c_str(), gameExecutable) == 0;
    }

    bool OpenLog(const std::filesystem::path& file)
    {
        try
        {
            spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, file.string(), true));
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            return true;
        }
        catch (const std::exception& error)
        {
            OutputDebugStringA(error.what());
            return false;
        }
    }

    bool Configure()
    {
        const auto module = ModulePath(thisModule);
        if (!module)
            return false;
        const auto folder = module->parent_path();
        if (!OpenLog(folder / (sFixName + ".log")))
            return false;
        SPDLOG_INFO("{} v{}.", sFixName, sFixVersion);
        Config::Load(folder / (sFixName + ".ini"));
        return true;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    thisModule = module;
    DisableThreadLibraryCalls(module);
    if (!IsGameProcess() || !Configure())
        return TRUE;
    if (const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
