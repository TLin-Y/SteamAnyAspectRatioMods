#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr const wchar_t* gameExecutable = L"disco.exe";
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

    template <typename T>
    T& FieldAt(UnityObject object, std::size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
    }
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
}

namespace Il2Cpp
{
    namespace
    {
        using Class = void*;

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
            void (*setStaticField)(void* field, void* value);
            void* (*resolveInternalCall)(const char* name);
            void* runtimeInvoke;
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
                   LoadExport(exports.setStaticField, "il2cpp_field_static_set_value") &&
                   LoadExport(exports.resolveInternalCall, "il2cpp_resolve_icall") &&
                   LoadExport(exports.runtimeInvoke, "il2cpp_runtime_invoke");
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

        void* FindField(Class type, const char* name)
        {
            void* const field = type ? exports.getField(type, name) : nullptr;
            if (!field)
                SPDLOG_ERROR("Field {} not found.", name);
            return field;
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

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            FullScreenMode (*getFullScreenMode)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
        };
        ScreenCalls screen{};

        bool ResolveCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution");
        }
    }
}

namespace Config
{
    namespace
    {
        enum class HudLayout : int
        {
            Widescreen = 1,
            Ultrawide = 2
        };

        constexpr int maxDimension = 16384;

        std::atomic<float> zoomMultiplier = 1.0f;
        std::atomic<HudLayout> hudLayout = HudLayout::Ultrawide;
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

        float ReadScale(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key)
        {
            constexpr float minimum = 0.5f;
            constexpr float maximum = 2.0f;
            const std::string text = ReadAsciiText(ini, section, key);
            if (text.empty())
                return 1.0f;
            float value = 0.0f;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && value >= minimum && value <= maximum)
                return value;
            SPDLOG_WARN("{} must be {}-{}; using 1.0.", text, minimum, maximum);
            return 1.0f;
        }

        HudLayout ReadHudLayout(const std::filesystem::path& ini)
        {
            constexpr int fallback = static_cast<int>(HudLayout::Ultrawide);
            const int value = static_cast<int>(GetPrivateProfileIntW(L"HUD", L"Layout", fallback, ini.c_str()));
            return value == static_cast<int>(HudLayout::Widescreen) ? HudLayout::Widescreen : HudLayout::Ultrawide;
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

        float ZoomMultiplier()
        {
            return zoomMultiplier.load();
        }

        HudLayout Hud()
        {
            return hudLayout.load();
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
            zoomMultiplier = ReadScale(ini, L"View", L"Zoom");
            hudLayout = ReadHudLayout(ini);
            const Size size = ReadCustomResolution(ini).value_or(Size{});
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen), Zoom={:.3f}, HUD Layout={}.", size.width, size.height,
                        ZoomMultiplier(), static_cast<int>(Hud()));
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

        void OnSetResolution(int width, int height, Unity::FullScreenMode mode, int refreshRate)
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
            SPDLOG_INFO("Resolution request {}x{} (mode {}) -> {}x{} (mode {}).", width, height,
                        static_cast<int>(mode), wanted.width, wanted.height, static_cast<int>(wantedMode));
            setResolutionHook.call<void>(wanted.width, wanted.height, wantedMode, 0);
        }

        void Reapply()
        {
            const Size current = Current();
            OnSetResolution(current.width, current.height, Unity::screen.getFullScreenMode(), 0);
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

namespace AspectFit
{
    namespace
    {
        struct Vector2
        {
            float x;
            float y;
        };

        struct Rect
        {
            float x;
            float y;
            float width;
            float height;

            bool operator==(const Rect&) const = default;
        };

        enum class Bars : int
        {
            Horizontal = 0,
            Vertical = 1
        };

        constexpr float canvasWidth = 1920.0f;
        constexpr float canvasHeight = 1080.0f;
        constexpr float widestInterfaceAspect = 2580.0f / 1080.0f;

        struct Methods
        {
            void (*setFitter)(float ratio, Bars bars, MethodInfo);
            void (*setScaler)(Vector2 referenceResolution, float matchWidthOrHeight, MethodInfo);
            UnityObject (*interfaceCamera)(MethodInfo);
            UnityObject (*finalInterfaceCamera)(MethodInfo);
            Rect (*getRect)(UnityObject camera, MethodInfo);
            void (*setRect)(UnityObject camera, const Rect* rect, MethodInfo);
        };
        Methods methods{};

        SafetyHookInline setCameraHook;
        SafetyHookInline updateAspectHook;
        void* wantedAspectField = nullptr;
        std::size_t cameraOffset = 0;
        std::atomic<bool> gameHasFitted = false;

        float ScreenAspect()
        {
            const Size screen = Resolution::Current();
            return screen.IsValid() ? screen.Aspect() : gameAspect;
        }

        float InterfaceAspect()
        {
            const float screen = ScreenAspect();
            const float widest = Config::Hud() == Config::HudLayout::Widescreen ? gameAspect : widestInterfaceAspect;
            return (std::min)(screen, widest);
        }

        Vector2 InterfaceCanvas()
        {
            const float aspect = InterfaceAspect();
            return aspect >= gameAspect ? Vector2{ canvasHeight * aspect, canvasHeight }
                                        : Vector2{ canvasWidth, canvasWidth / aspect };
        }

        void FitInterface()
        {
            const float aspect = InterfaceAspect();
            const bool wide = aspect >= gameAspect;
            methods.setFitter(aspect, wide ? Bars::Vertical : Bars::Horizontal, nullptr);
            methods.setScaler(InterfaceCanvas(), wide ? 1.0f : 0.0f, nullptr);
        }

        void MatchFinalInterfaceCamera(UnityObject interfaceCamera)
        {
            const UnityObject finalCamera = methods.finalInterfaceCamera(nullptr);
            if (!finalCamera || finalCamera == interfaceCamera)
                return;
            const Rect rect = methods.getRect(interfaceCamera, nullptr);
            if (!(methods.getRect(finalCamera, nullptr) == rect))
                methods.setRect(finalCamera, &rect, nullptr);
        }

        void OnSetCamera(UnityObject utility, MethodInfo method)
        {
            const UnityObject camera = FieldAt<UnityObject>(utility, cameraOffset);
            const bool isInterface = camera && camera == methods.interfaceCamera(nullptr);
            float aspect = isInterface ? InterfaceAspect() : ScreenAspect();
            Il2Cpp::exports.setStaticField(wantedAspectField, &aspect);
            setCameraHook.call<void>(utility, method);
            if (isInterface)
                MatchFinalInterfaceCamera(camera);
        }

        enum class Preset : int
        {
            Wide = 0,
            Ultrawide = 1,
            Wide1610 = 2
        };

        Preset NearestPreset(float aspect)
        {
            constexpr float wide1610 = 16.0f / 10.0f;
            const float toWide = std::fabs(aspect - gameAspect);
            const float toWide1610 = std::fabs(aspect - wide1610);
            const float toUltrawide = std::fabs(aspect - widestInterfaceAspect);
            if (toWide1610 < toWide)
                return Preset::Wide1610;
            return toUltrawide < toWide ? Preset::Ultrawide : Preset::Wide;
        }

        SafetyHookInline refreshFitterHook;
        void* fitterSingletonField = nullptr;
        std::size_t fitterRectOffset = 0;
        void (*getStaticField)(void* field, void* value) = nullptr;
        void (*setSizeDelta)(UnityObject transform, Vector2 size, MethodInfo) = nullptr;

        void OnRefreshFitter(int, MethodInfo method)
        {
            refreshFitterHook.call<void>(static_cast<int>(NearestPreset(InterfaceAspect())), method);
            UnityObject fitter = nullptr;
            getStaticField(fitterSingletonField, &fitter);
            const UnityObject rect = fitter ? FieldAt<UnityObject>(fitter, fitterRectOffset) : nullptr;
            if (!rect)
                return;
            setSizeDelta(rect, InterfaceCanvas(), nullptr);
        }

        bool InstallFitterFrame()
        {
            const auto fitter = Il2Cpp::FindClass("", "GlobalUIFitter");
            fitterSingletonField = Il2Cpp::FindField(fitter, "Singleton");
            void* const rectField = Il2Cpp::FindField(fitter, "rectTransform");
            getStaticField = reinterpret_cast<void (*)(void*, void*)>(
                GetProcAddress(Il2Cpp::gameAssembly, "il2cpp_field_static_get_value"));
            if (!fitterSingletonField || !rectField || !getStaticField)
                return false;
            fitterRectOffset = Il2Cpp::exports.getFieldOffset(rectField);
            return Il2Cpp::FindMethod(setSizeDelta, Il2Cpp::FindClass("UnityEngine", "RectTransform"), "set_sizeDelta", 1) &&
                   InstallHook(refreshFitterHook, Il2Cpp::FindMethodCode(fitter, "RefreshAspect", 1), OnRefreshFitter,
                               "GlobalUIFitter.RefreshAspect");
        }

        void OnUpdateAspect(int, Bars, MethodInfo method)
        {
            const float aspect = InterfaceAspect();
            const Bars bars = ScreenAspect() >= aspect ? Bars::Vertical : Bars::Horizontal;
            updateAspectHook.call<void>(static_cast<int>(NearestPreset(aspect)), bars, method);
            gameHasFitted = true;
            FitInterface();
        }

        void Refresh()
        {
            if (!gameHasFitted)
                return;
            OnUpdateAspect(0, Bars::Horizontal, nullptr);
            OnRefreshFitter(0, nullptr);
            SPDLOG_INFO("Screen aspect {:.4f}, interface aspect {:.4f}.", ScreenAspect(), InterfaceAspect());
        }

        bool Install()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethod;
            const auto utility = FindClass("", "AspectUtility");
            const auto fitter = FindClass("", "AspectRatioFitterUtility");
            const auto camera = FindClass("UnityEngine", "Camera");
            const auto cameraField = Il2Cpp::FindField(utility, "cam");
            wantedAspectField = Il2Cpp::FindField(utility, "wantedAspectRatio");
            if (!cameraField || !wantedAspectField)
                return false;
            cameraOffset = Il2Cpp::exports.getFieldOffset(cameraField);
            return FindMethod(methods.setFitter, fitter, "SetFitter", 2) &&
                   FindMethod(methods.setScaler, fitter, "SetScaler", 2) &&
                   FindMethod(methods.interfaceCamera, FindClass("", "FeldCameraBehaviour"), "get_FeldCam", 0) &&
                   FindMethod(methods.finalInterfaceCamera, FindClass("", "FinalRenderingCameraController"),
                              "get_FinalRenderingCam", 0) &&
                   FindMethod(methods.getRect, camera, "get_rect", 0) &&
                   FindMethod(methods.setRect, camera, "set_rect", 1) &&
                   InstallHook(setCameraHook, Il2Cpp::FindMethodCode(utility, "SetCamera", 0), OnSetCamera,
                               "AspectUtility.SetCamera") &&
                   InstallFitterFrame() &&
                   InstallHook(updateAspectHook, Il2Cpp::FindMethodCode(utility, "UpdateAspectRatio", 2),
                               OnUpdateAspect, "AspectUtility.UpdateAspectRatio");
        }
    }
}

namespace WorldView
{
    namespace
    {
        struct Array
        {
            void* klass;
            void* monitor;
            void* bounds;
            std::uintptr_t length;
            UnityObject items[1];
        };

        struct ScaledCamera
        {
            UnityObject camera = nullptr;
            float gameSize = 0.0f;
        };

        constexpr std::size_t maxCameras = 16;

        SafetyHookInline getSizeHook;
        SafetyHookInline setSizeHook;
        SafetyHookInline pickingSizeHook;
        SafetyHookInline streamingHook;
        SafetyHookInline sunHook;
        SafetyHookInline pixelSnapHook;
        std::size_t pickingCameraOffset = 0;
        int renderScopeDepth = 0;
        UnityObject (*mainCamera)(MethodInfo) = nullptr;
        UnityObject (*getTransform)(UnityObject component, MethodInfo) = nullptr;
        bool (*isChildOf)(UnityObject transform, UnityObject parent, MethodInfo) = nullptr;
        Array* (*findObjects)(UnityObject type, MethodInfo) = nullptr;
        UnityObject cameraType = nullptr;
        std::array<ScaledCamera, maxCameras> cameras{};
        std::size_t cameraCount = 0;
        float scale = 1.0f;

        ScaledCamera* Find(UnityObject camera)
        {
            for (std::size_t i = 0; i < cameraCount; ++i)
                if (cameras[i].camera == camera)
                    return &cameras[i];
            return nullptr;
        }

        float OnGetSize(UnityObject camera)
        {
            const ScaledCamera* const scaled = Find(camera);
            if (scaled && renderScopeDepth == 0)
                return scaled->gameSize;
            return getSizeHook.call<float>(camera);
        }

        float OnPickingSize(UnityObject picker, MethodInfo method)
        {
            const float size = pickingSizeHook.call<float>(picker, method);
            return Find(FieldAt<UnityObject>(picker, pickingCameraOffset)) ? size * scale : size;
        }

        void OnSetSize(UnityObject camera, float size)
        {
            ScaledCamera* const scaled = Find(camera);
            if (!scaled)
            {
                setSizeHook.call<void>(camera, size);
                return;
            }
            if (renderScopeDepth > 0)
            {
                scaled->gameSize = size / scale;
                setSizeHook.call<void>(camera, size);
                return;
            }
            scaled->gameSize = size;
            setSizeHook.call<void>(camera, size * scale);
        }

        template <SafetyHookInline& hook>
        void InRenderScope(UnityObject self, MethodInfo method)
        {
            ++renderScopeDepth;
            hook.unsafe_call<void>(self, method);
            --renderScopeDepth;
        }

        void InstallRenderScopes()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethodCode;
            if (!InstallHook(streamingHook, FindMethodCode(FindClass("AmplifyTexture", "PrePass"), "UpdateCamera", 0),
                             InRenderScope<streamingHook>, "AmplifyTexture.PrePass.UpdateCamera"))
                SPDLOG_WARN("Texture streaming keeps the 16:9 view size for this game version.");
            if (!InstallHook(sunHook, FindMethodCode(FindClass("", "SunBehaviour"), "CameraParametersToShader", 0),
                             InRenderScope<sunHook>, "SunBehaviour.CameraParametersToShader"))
                SPDLOG_WARN("Sun shading keeps the 16:9 view size for this game version.");
            if (!InstallHook(pixelSnapHook, FindMethodCode(FindClass("", "CameraPositionQuantizer"), "LateUpdate", 0),
                             InRenderScope<pixelSnapHook>, "CameraPositionQuantizer.LateUpdate"))
                SPDLOG_WARN("Camera pixel snapping keeps the 16:9 view size for this game version.");
        }

        float WantedScale()
        {
            const Size screen = Resolution::Current();
            const float keepWidth = screen.IsValid() ? (std::max)(1.0f, gameAspect / screen.Aspect()) : 1.0f;
            return keepWidth * Config::ZoomMultiplier();
        }

        bool BelongsToMain(UnityObject camera, UnityObject mainTransform)
        {
            const UnityObject transform = getTransform(camera, nullptr);
            return transform && isChildOf(transform, mainTransform, nullptr);
        }

        void Track(UnityObject main)
        {
            Array* const all = findObjects(cameraType, nullptr);
            const UnityObject mainTransform = getTransform(main, nullptr);
            std::array<ScaledCamera, maxCameras> next{};
            std::size_t nextCount = 0;
            for (std::uintptr_t i = 0; all && mainTransform && i < all->length && nextCount < maxCameras; ++i)
            {
                const UnityObject camera = all->items[i];
                if (camera != main && !BelongsToMain(camera, mainTransform))
                    continue;
                const ScaledCamera* const known = Find(camera);
                if (known)
                {
                    next[nextCount++] = *known;
                    continue;
                }
                const float gameSize = getSizeHook.call<float>(camera);
                next[nextCount++] = { camera, gameSize };
                setSizeHook.call<void>(camera, gameSize * scale);
            }
            for (std::size_t i = 0; i < cameraCount; ++i)
                if (!std::any_of(next.begin(), next.begin() + nextCount,
                                 [&](const ScaledCamera& kept) { return kept.camera == cameras[i].camera; }))
                    setSizeHook.call<void>(cameras[i].camera, cameras[i].gameSize);
            cameras = next;
            cameraCount = nextCount;
        }

        void Update()
        {
            constexpr ULONGLONG trackIntervalMilliseconds = 1000;
            static ULONGLONG nextTrack = 0;
            static UnityObject trackedMain = nullptr;
            const UnityObject main = mainCamera(nullptr);
            const ULONGLONG now = GetTickCount64();
            if (main != trackedMain || now >= nextTrack)
            {
                nextTrack = now + trackIntervalMilliseconds;
                trackedMain = main;
                if (main)
                    Track(main);
                else
                    cameraCount = 0;
            }
            const float wanted = WantedScale();
            if (wanted == scale)
                return;
            scale = wanted;
            for (std::size_t i = 0; i < cameraCount; ++i)
                setSizeHook.call<void>(cameras[i].camera, cameras[i].gameSize * scale);
            SPDLOG_INFO("World view scale {:.3f} on {} cameras.", scale, cameraCount);
        }

        bool Install()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethod;
            const auto camera = FindClass("UnityEngine", "Camera");
            const auto classType = reinterpret_cast<const void* (*)(void*)>(
                GetProcAddress(Il2Cpp::gameAssembly, "il2cpp_class_get_type"));
            const auto typeObject = reinterpret_cast<UnityObject (*)(const void*)>(
                GetProcAddress(Il2Cpp::gameAssembly, "il2cpp_type_get_object"));
            if (!camera || !classType || !typeObject)
                return false;
            cameraType = typeObject(classType(camera));
            const auto picker = FindClass("", "ScreenPointToRay");
            void* const pickerCamera = Il2Cpp::FindField(picker, "cam");
            if (!pickerCamera)
                return false;
            pickingCameraOffset = Il2Cpp::exports.getFieldOffset(pickerCamera);
            const bool installed =
                   FindMethod(mainCamera, FindClass("FortressOccident", "CameraController"), "get_Camera", 0) &&
                   FindMethod(getTransform, FindClass("UnityEngine", "Component"), "get_transform", 0) &&
                   FindMethod(isChildOf, FindClass("UnityEngine", "Transform"), "IsChildOf", 1) &&
                   FindMethod(findObjects, FindClass("UnityEngine", "Object"), "FindObjectsOfType", 1) &&
                   InstallHook(getSizeHook, Il2Cpp::exports.resolveInternalCall("UnityEngine.Camera::get_orthographicSize"),
                               OnGetSize, "Camera.get_orthographicSize") &&
                   InstallHook(setSizeHook, Il2Cpp::exports.resolveInternalCall("UnityEngine.Camera::set_orthographicSize"),
                               OnSetSize, "Camera.set_orthographicSize") &&
                   InstallHook(pickingSizeHook, Il2Cpp::FindMethodCode(picker, "get_OrthographicSize", 0), OnPickingSize,
                               "ScreenPointToRay.get_OrthographicSize");
            if (installed)
                InstallRenderScopes();
            return installed;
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
            static Size fittedSize{};
            static Config::HudLayout fittedLayout = Config::Hud();
            Resolution::ReapplyIfChanged();
            const Size size = Resolution::Current();
            if (size != fittedSize || Config::Hud() != fittedLayout)
            {
                fittedSize = size;
                fittedLayout = Config::Hud();
                AspectFit::Refresh();
            }
            WorldView::Update();
            beforeCanvasesHook.call<void>(method);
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
            return Unity::ResolveCalls() && Resolution::Install() && AspectFit::Install() && WorldView::Install() &&
                   Frame::Install();
        }

        UnityObject OnRuntimeInvoke(MethodInfo method, UnityObject object, void** arguments, UnityObject* exception)
        {
            std::call_once(firstInvoke, [] {
                if (!InstallRequiredHooks())
                    ReportFailure("DiscoElysium_ARFix: unsupported game version. See DiscoElysium_ARFix.log.");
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
            ReportFailure("DiscoElysium_ARFix: GameAssembly.dll is not usable. The fix is not active.");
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
