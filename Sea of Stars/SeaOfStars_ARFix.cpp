#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr const wchar_t* gameExecutable = L"SeaOfStars.exe";
    constexpr const wchar_t* unityWindowClass = L"UnityWndClass";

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

    int RoundToEven(float value)
    {
        return (std::max)(2, static_cast<int>(std::lround(value / 2.0f)) * 2);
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
            Class (*getObjectClass)(const void* object);
            int (*getStringLength)(const void* string);
            const wchar_t* (*getStringCharacters)(const void* string);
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
                   LoadExport(exports.getObjectClass, "il2cpp_object_get_class") &&
                   LoadExport(exports.getStringLength, "il2cpp_string_length") &&
                   LoadExport(exports.getStringCharacters, "il2cpp_string_chars");
        }

        bool IsInstanceOf(const void* object, Class type)
        {
            return object && type && exports.getObjectClass(object) == type;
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
            return nullptr;
        }

        void* FindMethodCode(Class type, const char* name, int parameterCount)
        {
            const MethodInfo method = type ? exports.getMethod(type, name, parameterCount) : nullptr;
            return method ? *static_cast<void**>(method) : nullptr;
        }

        std::wstring_view Text(const void* string)
        {
            return string ? std::wstring_view(exports.getStringCharacters(string),
                                              static_cast<std::size_t>(exports.getStringLength(string)))
                          : std::wstring_view();
        }

        std::optional<std::size_t> FindFieldOffset(Class type, const char* name)
        {
            void* const field = type ? exports.getField(type, name) : nullptr;
            if (!field)
                return std::nullopt;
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

        struct CameraCalls
        {
            bool (*isOrthographic)(UnityObject camera);
            float (*getOrthographicSize)(UnityObject camera);
            void (*setOrthographicSize)(UnityObject camera, float value);
        };
        CameraCalls camera{};

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            FullScreenMode (*getFullScreenMode)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
            void (*setFullScreen)(bool fullScreen);
        };
        ScreenCalls screen{};

        struct Vector2
        {
            float x;
            float y;
        };

        struct Vector3
        {
            float x;
            float y;
            float z;
        };

        struct Rect
        {
            float x;
            float y;
            float width;
            float height;
        };

        struct RectTransformCalls
        {
            UnityObject (*getTransform)(UnityObject component);
            void (*getRect)(UnityObject transform, Rect* rect);
            void (*getSizeDelta)(UnityObject transform, Vector2* size);
            void (*setSizeDelta)(UnityObject transform, const Vector2* size);
            void (*setLocalScale)(UnityObject transform, const Vector3* scale);
        };
        RectTransformCalls rectTransform{};

        const void* (*getName)(UnityObject object) = nullptr;

        bool ResolveRectTransformCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(rectTransform.getTransform, "UnityEngine.Component::get_transform") &&
                   FindInternalCall(rectTransform.getRect, "UnityEngine.RectTransform::get_rect_Injected") &&
                   FindInternalCall(rectTransform.getSizeDelta, "UnityEngine.RectTransform::get_sizeDelta_Injected") &&
                   FindInternalCall(rectTransform.setSizeDelta, "UnityEngine.RectTransform::set_sizeDelta_Injected") &&
                   FindInternalCall(rectTransform.setLocalScale, "UnityEngine.Transform::set_localScale_Injected");
        }

        bool ResolveCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(camera.isOrthographic, "UnityEngine.Camera::get_orthographic") &&
                   FindInternalCall(camera.getOrthographicSize, "UnityEngine.Camera::get_orthographicSize") &&
                   FindInternalCall(camera.setOrthographicSize, "UnityEngine.Camera::set_orthographicSize") &&
                   FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution") &&
                   FindInternalCall(screen.setFullScreen, "UnityEngine.Screen::set_fullScreen") &&
                   FindInternalCall(getName, "UnityEngine.Object::GetName") && ResolveRectTransformCalls();
        }
    }
}

namespace Config
{
    namespace
    {
        constexpr float minFovMultiplier = 1.0f;
        constexpr float maxFovMultiplier = 2.0f;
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

        float ReadFovMultiplier(const std::filesystem::path& ini)
        {
            const std::string text = ReadAsciiText(ini, L"FOV", L"Multiplier");
            if (text.empty())
                return 1.0f;
            float value = 0.0f;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && value >= minFovMultiplier && value <= maxFovMultiplier)
                return value;
            SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minFovMultiplier, maxFovMultiplier);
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
            fovMultiplier = ReadFovMultiplier(ini);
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

namespace CameraSize
{
    namespace
    {
        struct OrthographicSize
        {
            float scale = 1.0f;
            float game = 0.0f;
            float applied = 0.0f;
        };

        SafetyHookInline setOrthographicSizeHook;
        std::unordered_map<UnityObject, OrthographicSize> sizes;

        void Scale(UnityObject camera, float scale)
        {
            if (!Unity::camera.isOrthographic(camera))
                return;
            OrthographicSize& size = sizes[camera];
            const float current = Unity::camera.getOrthographicSize(camera);
            if (current != size.applied)
                size.game = current;
            size.scale = scale;
            size.applied = size.game * scale;
            if (size.applied != current)
                setOrthographicSizeHook.call<void>(camera, size.applied);
        }

        void OnSetOrthographicSize(UnityObject camera, float value)
        {
            if (const auto size = sizes.find(camera); size != sizes.end())
            {
                size->second.game = value;
                size->second.applied = value * size->second.scale;
                value = size->second.applied;
            }
            setOrthographicSizeHook.call<void>(camera, value);
        }

        bool Install()
        {
            return InstallHook(setOrthographicSizeHook, reinterpret_cast<void*>(Unity::camera.setOrthographicSize),
                               OnSetOrthographicSize, "Camera.set_orthographicSize");
        }
    }
}

namespace PixelPerfect
{
    namespace
    {
        struct Fields
        {
            std::size_t referenceSize;
            std::size_t camera;
        };

        struct Reference
        {
            Size game;
            Size applied;
        };

        Fields fields{};
        SafetyHookInline offscreenSizeHook;
        SafetyHookInline updateCameraHook;
        std::unordered_map<UnityObject, Reference> references;

        Size FittedReference(Size game, Size screen)
        {
            const float multiplier = Config::FovMultiplier();
            if (screen.Aspect() >= game.Aspect())
            {
                const int height = RoundToEven(game.height * multiplier);
                return { RoundToEven(height * screen.Aspect()), height };
            }
            const int width = RoundToEven(game.width * multiplier);
            return { width, RoundToEven(width / screen.Aspect()) };
        }

        void LogChange(const Reference& reference, Size fitted, Size screen)
        {
            if (fitted == reference.applied)
                return;
            SPDLOG_INFO("Screen {}x{}: pixel-perfect reference {}x{} -> {}x{}.", screen.width, screen.height,
                        reference.game.width, reference.game.height, fitted.width, fitted.height);
        }

        void Fit(UnityObject component)
        {
            Resolution::ReapplyIfChanged();
            const Size screen = Resolution::Current();
            Size& referenceSize = FieldAt<Size>(component, fields.referenceSize);
            Reference& reference = references[component];
            if (!(referenceSize == reference.applied))
                reference.game = referenceSize;
            if (!screen.IsValid() || !reference.game.IsValid())
                return;
            const Size fitted = FittedReference(reference.game, screen);
            LogChange(reference, fitted, screen);
            reference.applied = fitted;
            referenceSize = fitted;
            if (const UnityObject camera = FieldAt<UnityObject>(component, fields.camera))
                CameraSize::Scale(camera, static_cast<float>(fitted.height) / reference.game.height);
        }

        std::uint64_t OnOffscreenSize(UnityObject component, MethodInfo method)
        {
            Fit(component);
            return offscreenSizeHook.call<std::uint64_t>(component, method);
        }

        void OnUpdateCamera(UnityObject component, MethodInfo method)
        {
            Fit(component);
            updateCameraHook.call<void>(component, method);
        }

        bool FindFields(Il2Cpp::Class type)
        {
            const auto width = Il2Cpp::FindFieldOffset(type, "m_RefResolutionX");
            const auto height = Il2Cpp::FindFieldOffset(type, "m_RefResolutionY");
            const auto camera = Il2Cpp::FindFieldOffset(type, "m_Camera");
            if (!width || !height || !camera || *height != *width + sizeof(int))
            {
                SPDLOG_ERROR("PixelPerfectCamera fields not found.");
                return false;
            }
            fields = { *width, *camera };
            return true;
        }

        bool Install()
        {
            const auto type = Il2Cpp::FindClass("UnityEngine.Experimental.Rendering.Universal", "PixelPerfectCamera");
            return FindFields(type) &&
                   InstallHook(offscreenSizeHook, Il2Cpp::FindMethodCode(type, "get_offscreenRTSize", 0),
                               OnOffscreenSize, "PixelPerfectCamera.get_offscreenRTSize") &&
                   InstallHook(updateCameraHook, Il2Cpp::FindMethodCode(type, "UpdateCameraProperties", 0),
                               OnUpdateCamera, "PixelPerfectCamera.UpdateCameraProperties");
        }
    }
}

namespace UiLayout
{
    namespace
    {
        constexpr Unity::Vector2 gameLayout{ 640.0f, 360.0f };
        constexpr std::wstring_view plainColorSprite = L"ui-white-square";

        SafetyHookInline worldToViewportHook;
        SafetyHookInline viewportToWorldHook;
        SafetyHookInline graphicRectHook;
        Il2Cpp::Class imageClass = nullptr;
        std::size_t spriteField = 0;

        Unity::Vector2 VisibleSize(Unity::Vector2 layout, Size screen)
        {
            const float layoutAspect = layout.x / layout.y;
            if (screen.Aspect() >= layoutAspect)
                return { layout.y * screen.Aspect(), layout.y };
            return { layout.x, layout.x / screen.Aspect() };
        }

        Unity::Vector2 VisibleLayouts()
        {
            const Size screen = Resolution::Current();
            if (!screen.IsValid())
                return { 1.0f, 1.0f };
            const Unity::Vector2 visible = VisibleSize(gameLayout, screen);
            return { visible.x / gameLayout.x, visible.y / gameLayout.y };
        }

        float ScaleFromCenter(float position, float scale)
        {
            return 0.5f + (position - 0.5f) * scale;
        }

        Unity::Vector3* OnWorldToViewport(Unity::Vector3* result, UnityObject manager, const Unity::Vector3* world,
                                          MethodInfo method)
        {
            worldToViewportHook.call<Unity::Vector3*>(result, manager, world, method);
            const Unity::Vector2 layouts = VisibleLayouts();
            result->x = ScaleFromCenter(result->x, layouts.x);
            result->y = ScaleFromCenter(result->y, layouts.y);
            return result;
        }

        Unity::Vector3* OnViewportToWorld(Unity::Vector3* result, UnityObject manager, const Unity::Vector3* viewport,
                                          float distance, MethodInfo method)
        {
            const Unity::Vector2 layouts = VisibleLayouts();
            const Unity::Vector3 cameraViewport{ ScaleFromCenter(viewport->x, 1.0f / layouts.x),
                                                 ScaleFromCenter(viewport->y, 1.0f / layouts.y), viewport->z };
            return viewportToWorldHook.call<Unity::Vector3*>(result, manager, &cameraViewport, distance, method);
        }

        bool CoversGameLayout(const Unity::Rect& rect)
        {
            constexpr float tolerance = 1.0f;
            return rect.width > gameLayout.x - tolerance && rect.height > gameLayout.y - tolerance;
        }

        bool IsPlainColor(UnityObject graphic)
        {
            if (!Il2Cpp::IsInstanceOf(graphic, imageClass))
                return false;
            const UnityObject sprite = FieldAt<UnityObject>(graphic, spriteField);
            return !sprite || Il2Cpp::Text(Unity::getName(sprite)) == plainColorSprite;
        }

        Unity::Rect* OnGraphicRect(Unity::Rect* result, UnityObject graphic, MethodInfo method)
        {
            graphicRectHook.call<Unity::Rect*>(result, graphic, method);
            if (!CoversGameLayout(*result) || !IsPlainColor(graphic))
                return result;
            const Unity::Vector2 layouts = VisibleLayouts();
            const float sideMargin = gameLayout.x * (layouts.x - 1.0f) / 2.0f;
            const float topMargin = gameLayout.y * (layouts.y - 1.0f) / 2.0f;
            *result = { result->x - sideMargin, result->y - topMargin, result->width + 2.0f * sideMargin,
                        result->height + 2.0f * topMargin };
            return result;
        }

        bool FindImageFields()
        {
            imageClass = Il2Cpp::FindClass("UnityEngine.UI", "Image");
            const auto sprite = Il2Cpp::FindFieldOffset(imageClass, "m_Sprite");
            if (!sprite)
            {
                SPDLOG_ERROR("Image fields not found.");
                return false;
            }
            spriteField = *sprite;
            return true;
        }

        bool Install()
        {
            const auto manager = Il2Cpp::FindClass("", "UIManager");
            const auto graphic = Il2Cpp::FindClass("UnityEngine.UI", "Graphic");
            return FindImageFields() &&
                   InstallHook(worldToViewportHook, Il2Cpp::FindMethodCode(manager, "WorldToViewport", 1),
                               OnWorldToViewport, "UIManager.WorldToViewport") &&
                   InstallHook(viewportToWorldHook, Il2Cpp::FindMethodCode(manager, "ViewportToWorld", 2),
                               OnViewportToWorld, "UIManager.ViewportToWorld") &&
                   InstallHook(graphicRectHook, Il2Cpp::FindMethodCode(graphic, "GetPixelAdjustedRect", 0),
                               OnGraphicRect, "Graphic.GetPixelAdjustedRect");
        }
    }
}

namespace CutsceneBars
{
    namespace
    {
        SafetyHookInline playInHook;
        Il2Cpp::Class barsClass = nullptr;

        void StretchToScreen(UnityObject view)
        {
            const Size screen = Resolution::Current();
            const UnityObject transform = Unity::rectTransform.getTransform(view);
            if (!screen.IsValid() || !transform)
                return;
            Unity::Rect rect{};
            Unity::Vector2 sizeDelta{};
            Unity::rectTransform.getRect(transform, &rect);
            Unity::rectTransform.getSizeDelta(transform, &sizeDelta);
            const Unity::Vector2 layout{ rect.width - sizeDelta.x, rect.height - sizeDelta.y };
            if (layout.x <= 0.0f || layout.y <= 0.0f)
                return;
            const Unity::Vector2 visible = UiLayout::VisibleSize(layout, screen);
            const Unity::Vector2 stretched{ visible.x - layout.x, visible.y - layout.y };
            Unity::rectTransform.setSizeDelta(transform, &stretched);
        }

        void SetVisible(UnityObject view, bool visible)
        {
            const float scale = visible ? 1.0f : 0.0f;
            const Unity::Vector3 localScale{ scale, scale, 1.0f };
            if (const UnityObject transform = Unity::rectTransform.getTransform(view))
                Unity::rectTransform.setLocalScale(transform, &localScale);
        }

        void OnPlayIn(UnityObject view, MethodInfo method)
        {
            playInHook.call<void>(view, method);
            if (!Il2Cpp::IsInstanceOf(view, barsClass))
                return;
            const bool visible = !Config::HideCutsceneBars();
            SetVisible(view, visible);
            if (visible)
                StretchToScreen(view);
        }

        bool Install()
        {
            barsClass = Il2Cpp::FindClass("", "CutsceneBars");
            if (!barsClass)
            {
                SPDLOG_ERROR("CutsceneBars not found.");
                return false;
            }
            return InstallHook(playInHook, Il2Cpp::FindMethodCode(Il2Cpp::FindClass("", "View"), "PlayInAnimation", 0),
                               OnPlayIn, "View.PlayInAnimation");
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
            return CameraSize::Install() && PixelPerfect::Install() && UiLayout::Install() &&
                   CutsceneBars::Install();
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
                    ReportFailure("SeaOfStars_ARFix: unsupported game version. See SeaOfStars_ARFix.log.");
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
            ReportFailure("SeaOfStars_ARFix: GameAssembly.dll is not usable. The fix is not active.");
            return 1;
        }
        if (!WaitUntil([] { return Unity::ResolveCalls(); }))
        {
            ReportFailure("SeaOfStars_ARFix: Unity functions not found. The fix is not active.");
            return 1;
        }
        if (!Startup::Install())
        {
            ReportFailure("SeaOfStars_ARFix: unsupported game version. See SeaOfStars_ARFix.log.");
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
