#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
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
    constexpr const wchar_t* gameExecutable = L"SHINOBI_AOV.exe";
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
            void* (*resolveInternalCall)(const char* name);
            std::uint32_t (*newWeakHandle)(UnityObject object, bool trackResurrection);
            UnityObject (*getHandleTarget)(std::uint32_t handle);
            void (*freeHandle)(std::uint32_t handle);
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
                   LoadExport(exports.resolveInternalCall, "il2cpp_resolve_icall") &&
                   LoadExport(exports.newWeakHandle, "il2cpp_gchandle_new_weakref") &&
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

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            FullScreenMode (*getFullScreenMode)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
            void (*setFullScreen)(bool fullScreen);
        };
        ScreenCalls screen{};

        struct Vector3
        {
            float x;
            float y;
            float z;
        };

        struct Color
        {
            float r;
            float g;
            float b;
            float a;
        };

        struct CameraCalls
        {
            void (*setBackgroundColor)(UnityObject camera, const Color* color);
        };
        CameraCalls camera{};

        enum class VideoRenderMode : int
        {
            CameraFarPlane = 0,
            CameraNearPlane = 1
        };

        struct VideoCalls
        {
            void (*play)(UnityObject player);
            VideoRenderMode (*getRenderMode)(UnityObject player);
            bool (*isPlaying)(UnityObject player);
            bool (*isPaused)(UnityObject player);
        };
        VideoCalls video{};

        struct TransformCalls
        {
            UnityObject (*getTransform)(UnityObject component);
            void (*setLocalScale)(UnityObject transform, const Vector3* scale);
        };
        TransformCalls transform{};

        bool IsAlive(UnityObject object)
        {
            constexpr std::size_t nativeObjectOffset = 0x10;
            return object && FieldAt<void*>(object, nativeObjectOffset) != nullptr;
        }

        bool ResolveCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(transform.getTransform, "UnityEngine.Component::get_transform") &&
                   FindInternalCall(transform.setLocalScale, "UnityEngine.Transform::set_localScale_Injected") &&
                   FindInternalCall(camera.setBackgroundColor, "UnityEngine.Camera::set_backgroundColor_Injected") &&
                   FindInternalCall(video.play, "UnityEngine.Video.VideoPlayer::Play") &&
                   FindInternalCall(video.getRenderMode, "UnityEngine.Video.VideoPlayer::get_renderMode") &&
                   FindInternalCall(video.isPlaying, "UnityEngine.Video.VideoPlayer::get_isPlaying") &&
                   FindInternalCall(video.isPaused, "UnityEngine.Video.VideoPlayer::get_isPaused") &&
                   FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution") &&
                   FindInternalCall(screen.setFullScreen, "UnityEngine.Screen::set_fullScreen");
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

        constexpr FloatRange fovRange{ 0.5f, 2.0f };
        constexpr int maxDimension = 16384;

        std::atomic<float> fovMultiplier = 1.0f;
        std::atomic<bool> hideCutsceneBars = true;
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

        bool HideCutsceneBars()
        {
            return hideCutsceneBars.load();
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
            hideCutsceneBars = ReadBool(ini, L"CutsceneBars", L"Hide", true);
            const Size size = ReadCustomResolution(ini).value_or(Size{});
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen), FOV Multiplier={:.3f}, Hide cutscene bars={}.", size.width,
                        size.height, FovMultiplier(), HideCutsceneBars());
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
        SafetyHookInline setFullScreenHook;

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
            constexpr int defaultRefreshRate = 0;
            SPDLOG_INFO("Resolution request {}x{} (mode {}) -> {}x{} (mode {}).", width, height,
                        static_cast<int>(mode), wanted.width, wanted.height, static_cast<int>(wantedMode));
            setResolutionHook.call<void>(wanted.width, wanted.height, wantedMode, defaultRefreshRate);
        }

        void Reapply()
        {
            const Size current = Current();
            OnSetResolution(current.width, current.height, Unity::screen.getFullScreenMode(), 0);
        }

        void OnSetFullScreen(bool)
        {
            Reapply();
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
                               OnSetResolution, "Screen.SetResolution") &&
                   InstallHook(setFullScreenHook, reinterpret_cast<void*>(Unity::screen.setFullScreen),
                               OnSetFullScreen, "Screen.set_fullScreen");
        }
    }
}

namespace Videos
{
    namespace
    {
        struct Playing
        {
            std::uint32_t handle;
            ULONGLONG startTime;
        };

        SafetyHookInline playHook;
        std::vector<Playing> playing;

        bool DrawsOnCamera(UnityObject player)
        {
            const auto mode = Unity::video.getRenderMode(player);
            return mode == Unity::VideoRenderMode::CameraFarPlane || mode == Unity::VideoRenderMode::CameraNearPlane;
        }

        bool IsRunning(const Playing& video)
        {
            constexpr ULONGLONG prepareMilliseconds = 3000;
            const UnityObject player = Il2Cpp::exports.getHandleTarget(video.handle);
            if (!Unity::IsAlive(player))
                return false;
            return Unity::video.isPlaying(player) || Unity::video.isPaused(player) ||
                   GetTickCount64() - video.startTime < prepareMilliseconds;
        }

        bool AnyOnCamera()
        {
            std::erase_if(playing, [](const Playing& video) {
                if (IsRunning(video))
                    return false;
                Il2Cpp::exports.freeHandle(video.handle);
                return true;
            });
            return !playing.empty();
        }

        void OnPlay(UnityObject player)
        {
            if (DrawsOnCamera(player))
                playing.push_back({ Il2Cpp::exports.newWeakHandle(player, false), GetTickCount64() });
            playHook.call<void>(player);
        }

        bool Install()
        {
            return InstallHook(playHook, reinterpret_cast<void*>(Unity::video.play), OnPlay, "VideoPlayer.Play");
        }
    }
}

namespace Letterbox
{
    namespace
    {
        struct Fields
        {
            std::size_t wantedAspect;
            std::size_t camera;
        };

        SafetyHookInline setupCameraHook;
        SafetyHookInline updateHook;
        Fields fields{};
        std::unordered_map<UnityObject, bool> boxedControllers;

        bool IsGameAspect(float aspect)
        {
            constexpr float tolerance = 0.001f;
            return std::fabs(aspect - gameAspect) < tolerance;
        }

        void ClearToBlack(UnityObject camera)
        {
            const Unity::Color black{ 0.0f, 0.0f, 0.0f, 1.0f };
            if (Unity::IsAlive(camera))
                Unity::camera.setBackgroundColor(camera, &black);
        }

        void OnSetupCamera(UnityObject controller, MethodInfo method)
        {
            const Size screen = Resolution::Current();
            const bool boxed = Videos::AnyOnCamera();
            boxedControllers[controller] = boxed;
            if (screen.IsValid() && !boxed)
                FieldAt<float>(controller, fields.wantedAspect) = screen.Aspect();
            else
                FieldAt<float>(controller, fields.wantedAspect) = gameAspect;
            setupCameraHook.call<void>(controller, method);
            if (screen.IsValid() && !IsGameAspect(screen.Aspect()))
                ClearToBlack(FieldAt<UnityObject>(controller, fields.camera));
        }

        void OnUpdate(UnityObject controller, MethodInfo method)
        {
            Resolution::ReapplyIfChanged();
            updateHook.call<void>(controller, method);
            const auto applied = boxedControllers.find(controller);
            if (applied == boxedControllers.end() || applied->second != Videos::AnyOnCamera())
                OnSetupCamera(controller, nullptr);
        }

        bool Install()
        {
            const auto type = Il2Cpp::FindClass("", "CameraAspectRatioController");
            const auto wantedAspect = Il2Cpp::FindFieldOffset(type, "WantedAspectRatio");
            const auto camera = Il2Cpp::FindFieldOffset(type, "ControlledCamera");
            if (!wantedAspect || !camera)
                return false;
            fields = { *wantedAspect, *camera };
            return InstallHook(setupCameraHook, Il2Cpp::FindMethodCode(type, "SetupCamera", 0), OnSetupCamera,
                               "CameraAspectRatioController.SetupCamera") &&
                   InstallHook(updateHook, Il2Cpp::FindMethodCode(type, "Update", 0), OnUpdate,
                               "CameraAspectRatioController.Update");
        }
    }
}


namespace FieldOfView
{
    namespace
    {
        SafetyHookInline applyParametersHook;
        SafetyHookInline horizontalToVerticalHook;
        thread_local int applyingCameraParameters = 0;

        float Widen(float verticalDegrees, float multiplier)
        {
            constexpr float degreesToRadians = std::numbers::pi_v<float> / 180.0f;
            const float halfTangent = std::tan(verticalDegrees * 0.5f * degreesToRadians) * multiplier;
            return 2.0f * std::atan(halfTangent) / degreesToRadians;
        }

        float OnHorizontalToVertical(float horizontalDegrees, float aspect, MethodInfo method)
        {
            if (applyingCameraParameters == 0)
                return horizontalToVerticalHook.call<float>(horizontalDegrees, aspect, method);
            const float vertical = horizontalToVerticalHook.call<float>(horizontalDegrees, (std::min)(aspect, gameAspect), method);
            const float multiplier = Config::FovMultiplier();
            return multiplier == 1.0f ? vertical : Widen(vertical, multiplier);
        }

        void OnApplyParameters(UnityObject manager, void* parameters, MethodInfo method)
        {
            ++applyingCameraParameters;
            applyParametersHook.call<void>(manager, parameters, method);
            --applyingCameraParameters;
        }

        bool Install()
        {
            return InstallHook(horizontalToVerticalHook,
                               Il2Cpp::FindMethodCode(Il2Cpp::FindClass("UnityEngine", "Camera"),
                                                      "HorizontalToVerticalFieldOfView", 2),
                               OnHorizontalToVertical, "Camera.HorizontalToVerticalFieldOfView") &&
                   InstallHook(applyParametersHook,
                               Il2Cpp::FindMethodCode(Il2Cpp::FindClass("", "CameraManager"), "ApplyParametersToCamera", 1),
                               OnApplyParameters, "CameraManager.ApplyParametersToCamera");
        }
    }
}

namespace CutsceneBars
{
    namespace
    {
        SafetyHookInline updateHook;
        std::size_t topOffset = 0;
        std::size_t bottomOffset = 0;

        float WidthScale()
        {
            if (Config::HideCutsceneBars())
                return 0.0f;
            const Size screen = Resolution::Current();
            return screen.IsValid() ? (std::max)(1.0f, screen.Aspect() / gameAspect) : 1.0f;
        }

        void Rescale(UnityObject bar, float widthScale)
        {
            const UnityObject transform = bar ? Unity::transform.getTransform(bar) : nullptr;
            if (!transform)
                return;
            const Unity::Vector3 scale{ widthScale, widthScale == 0.0f ? 0.0f : 1.0f, 1.0f };
            Unity::transform.setLocalScale(transform, &scale);
        }

        void OnUpdate(UnityObject widget, MethodInfo method)
        {
            updateHook.call<void>(widget, method);
            const float widthScale = WidthScale();
            Rescale(FieldAt<UnityObject>(widget, topOffset), widthScale);
            Rescale(FieldAt<UnityObject>(widget, bottomOffset), widthScale);
        }

        bool Install()
        {
            const auto type = Il2Cpp::FindClass("", "LetterBoxWidget");
            const auto top = Il2Cpp::FindFieldOffset(type, "Top");
            const auto bottom = Il2Cpp::FindFieldOffset(type, "Bottom");
            if (!top || !bottom)
                return false;
            topOffset = *top;
            bottomOffset = *bottom;
            return InstallHook(updateHook, Il2Cpp::FindMethodCode(type, "Update", 0), OnUpdate, "LetterBoxWidget.Update");
        }
    }
}

namespace Startup
{
    namespace
    {
        enum class State
        {
            Waiting,
            Installed,
            Failed
        };

        SafetyHookInline screenWidthHook;
        State state = State::Waiting;

        bool InstallGameHooks()
        {
            return FieldOfView::Install() && Letterbox::Install() && CutsceneBars::Install() && Videos::Install();
        }

        int OriginalScreenWidth()
        {
            return screenWidthHook.call<int>();
        }

        int OnScreenWidth()
        {
            if (state == State::Waiting)
            {
                state = InstallGameHooks() ? State::Installed : State::Failed;
                if (state == State::Failed)
                    ReportFailure("SHINOBI_AOV_ARFix: unsupported game version. See SHINOBI_AOV_ARFix.log.");
            }
            return screenWidthHook.call<int>();
        }

        bool Install()
        {
            if (!Resolution::Install())
                return false;
            if (!InstallHook(screenWidthHook, reinterpret_cast<void*>(Unity::screen.getWidth), OnScreenWidth,
                             "Screen.get_width"))
                return false;
            Unity::screen.getWidth = OriginalScreenWidth;
            return true;
        }
    }
}

namespace
{
    DWORD WINAPI Setup(void*)
    {
        if (!Il2Cpp::WaitForGameAssembly() || !Il2Cpp::LoadExports())
        {
            ReportFailure("SHINOBI_AOV_ARFix: GameAssembly.dll is not usable. The fix is not active.");
            return 1;
        }
        if (!WaitUntil([] { return Unity::ResolveCalls(); }))
        {
            ReportFailure("SHINOBI_AOV_ARFix: Unity functions not found. The fix is not active.");
            return 1;
        }
        if (!Startup::Install())
        {
            ReportFailure("SHINOBI_AOV_ARFix: unsupported game version. See SHINOBI_AOV_ARFix.log.");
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
