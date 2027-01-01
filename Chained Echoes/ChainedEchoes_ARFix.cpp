#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <initializer_list>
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
    using namespace std::string_view_literals;

    constexpr const wchar_t* gameExecutable = L"Chained Echoes.exe";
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

    struct ManagedArray
    {
        void* header[3];
        std::size_t count;
        UnityObject items[1];
    };

    template <typename T>
    T& FieldAt(UnityObject object, std::size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
    }

    int FloorToEven(float value)
    {
        constexpr float tolerance = 0.01f;
        return (std::max)(2, static_cast<int>(std::floor(value / 2.0f + tolerance)) * 2);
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
            MethodInfo (*nextMethod)(Class type, void** iterator);
            const char* (*getMethodName)(MethodInfo method);
            std::uint32_t (*getParameterCount)(MethodInfo method);
            const void* (*getParameter)(MethodInfo method, std::uint32_t index);
            Class (*getTypeClass)(const void* type);
            const char* (*getClassName)(Class type);
            const void* (*getClassType)(Class type);
            void* (*getTypeObject)(const void* type);
            int (*getStringLength)(const void* string);
            const wchar_t* (*getStringCharacters)(const void* string);
            const void* (*newStringOfLength)(const wchar_t* text, std::int32_t length);

            const void* newString(std::wstring_view text) const
            {
                return newStringOfLength(text.data(), static_cast<std::int32_t>(text.size()));
            }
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
                   LoadExport(exports.nextMethod, "il2cpp_class_get_methods") &&
                   LoadExport(exports.getMethodName, "il2cpp_method_get_name") &&
                   LoadExport(exports.getParameterCount, "il2cpp_method_get_param_count") &&
                   LoadExport(exports.getParameter, "il2cpp_method_get_param") &&
                   LoadExport(exports.getTypeClass, "il2cpp_class_from_type") &&
                   LoadExport(exports.getClassName, "il2cpp_class_get_name") &&
                   LoadExport(exports.getClassType, "il2cpp_class_get_type") &&
                   LoadExport(exports.getTypeObject, "il2cpp_type_get_object") &&
                   LoadExport(exports.getStringLength, "il2cpp_string_length") &&
                   LoadExport(exports.getStringCharacters, "il2cpp_string_chars") &&
                   LoadExport(exports.newStringOfLength, "il2cpp_string_new_utf16");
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

        bool HasParameters(MethodInfo method, std::initializer_list<std::string_view> types)
        {
            if (exports.getParameterCount(method) != types.size())
                return false;
            std::uint32_t index = 0;
            return std::ranges::all_of(types, [&](std::string_view type) {
                return type == exports.getClassName(exports.getTypeClass(exports.getParameter(method, index++)));
            });
        }

        template <typename Function>
        bool FindMethod(Function& function, Class type, const char* name, std::initializer_list<std::string_view> types)
        {
            void* iterator = nullptr;
            while (const MethodInfo method = type ? exports.nextMethod(type, &iterator) : nullptr)
            {
                if (std::strcmp(exports.getMethodName(method), name) != 0 || !HasParameters(method, types))
                    continue;
                function = *static_cast<Function*>(method);
                return true;
            }
            SPDLOG_ERROR("Method {} not found.", name);
            return false;
        }

        void* TypeObject(Class type)
        {
            return type ? exports.getTypeObject(exports.getClassType(type)) : nullptr;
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

        struct Rect
        {
            float x;
            float y;
            float width;
            float height;
        };

        struct Matrix
        {
            float column[4][4];
        };

        struct CameraCalls
        {
            float (*getAspect)(UnityObject camera);
            float (*getOrthographicSize)(UnityObject camera);
            void (*setOrthographicSize)(UnityObject camera, float value);
            void (*setPixelRect)(UnityObject camera, const Rect* rect);
            void (*resetViewMatrix)(UnityObject camera);
            void (*getViewMatrix)(UnityObject camera, Matrix* matrix);
            void (*setViewMatrix)(UnityObject camera, const Matrix* matrix);
        };
        CameraCalls camera{};

        struct Vector2
        {
            float x;
            float y;

            bool operator==(const Vector2&) const = default;
        };

        struct Vector3
        {
            float x;
            float y;
            float z;
        };

        struct Bounds
        {
            Vector3 center;
            Vector3 extents;
        };

        struct TransformCalls
        {
            UnityObject (*ofComponent)(UnityObject component);
            int (*getChildCount)(UnityObject transform);
            UnityObject (*getChild)(UnityObject transform, int index);
            void (*getAnchorMin)(UnityObject transform, Vector2* anchor);
            void (*setAnchorMin)(UnityObject transform, const Vector2* anchor);
            void (*getAnchorMax)(UnityObject transform, Vector2* anchor);
            void (*setAnchorMax)(UnityObject transform, const Vector2* anchor);
            void (*getPivot)(UnityObject transform, Vector2* pivot);
            void (*getSizeDelta)(UnityObject transform, Vector2* size);
            void (*setSizeDelta)(UnityObject transform, const Vector2* size);
            void (*getLocalScale)(UnityObject transform, Vector3* scale);
        };
        TransformCalls transform{};

        bool (*isEnabled)(UnityObject behaviour) = nullptr;
        void (*setEnabled)(UnityObject behaviour, bool enabled) = nullptr;
        UnityObject (*gameObjectOf)(UnityObject component) = nullptr;
        UnityObject (*addComponent)(UnityObject gameObject, void* type) = nullptr;
        const void* (*getName)(UnityObject object) = nullptr;
        void (*getRendererBounds)(UnityObject renderer, Bounds* bounds) = nullptr;
        void (*getActiveScene)(int* handle) = nullptr;

        int ActiveScene()
        {
            int handle = 0;
            getActiveScene(&handle);
            return handle;
        }

        UnityObject (*getComponent)(UnityObject gameObject, void* type, MethodInfo method) = nullptr;

        constexpr std::size_t nativePointerOffset = 0x10;
        std::size_t instanceIdOffset = 0;

        bool IsAlive(UnityObject object)
        {
            return object && FieldAt<void*>(object, nativePointerOffset);
        }

        int InstanceId(UnityObject object)
        {
            return FieldAt<int>(FieldAt<void*>(object, nativePointerOffset), instanceIdOffset);
        }

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
            void (*setFullScreen)(bool fullScreen);
        };
        ScreenCalls screen{};

        bool ResolveUiCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(transform.ofComponent, "UnityEngine.Component::get_transform") &&
                   FindInternalCall(transform.getChildCount, "UnityEngine.Transform::get_childCount") &&
                   FindInternalCall(transform.getChild, "UnityEngine.Transform::GetChild") &&
                   FindInternalCall(transform.getAnchorMin, "UnityEngine.RectTransform::get_anchorMin_Injected") &&
                   FindInternalCall(transform.setAnchorMin, "UnityEngine.RectTransform::set_anchorMin_Injected") &&
                   FindInternalCall(transform.getAnchorMax, "UnityEngine.RectTransform::get_anchorMax_Injected") &&
                   FindInternalCall(transform.setAnchorMax, "UnityEngine.RectTransform::set_anchorMax_Injected") &&
                   FindInternalCall(transform.getPivot, "UnityEngine.RectTransform::get_pivot_Injected") &&
                   FindInternalCall(transform.getSizeDelta, "UnityEngine.RectTransform::get_sizeDelta_Injected") &&
                   FindInternalCall(transform.setSizeDelta, "UnityEngine.RectTransform::set_sizeDelta_Injected") &&
                   FindInternalCall(transform.getLocalScale, "UnityEngine.Transform::get_localScale_Injected") &&
                   FindInternalCall(getRendererBounds, "UnityEngine.Renderer::get_bounds_Injected") &&
                   FindInternalCall(getActiveScene,
                                    "UnityEngine.SceneManagement.SceneManager::GetActiveScene_Injected") &&
                   FindInternalCall(setEnabled, "UnityEngine.Behaviour::set_enabled") &&
                   FindInternalCall(gameObjectOf, "UnityEngine.Component::get_gameObject") &&
                   FindInternalCall(addComponent, "UnityEngine.GameObject::Internal_AddComponentWithType") &&
                   FindInternalCall(getName, "UnityEngine.Object::GetName");
        }

        bool FindInstanceIds()
        {
            int (*getOffset)() = nullptr;
            if (!Il2Cpp::FindInternalCall(getOffset, "UnityEngine.Object::GetOffsetOfInstanceIDInCPlusPlusObject"))
                return false;
            instanceIdOffset = static_cast<std::size_t>(getOffset());
            return true;
        }

        bool ResolveCalls()
        {
            using Il2Cpp::FindInternalCall;
            return ResolveUiCalls() && FindInternalCall(isEnabled, "UnityEngine.Behaviour::get_enabled") &&
                   FindInternalCall(camera.getAspect, "UnityEngine.Camera::get_aspect") &&
                   FindInternalCall(camera.setPixelRect, "UnityEngine.Camera::set_pixelRect_Injected") &&
                   FindInternalCall(camera.resetViewMatrix, "UnityEngine.Camera::ResetWorldToCameraMatrix") &&
                   FindInternalCall(camera.getViewMatrix, "UnityEngine.Camera::get_worldToCameraMatrix_Injected") &&
                   FindInternalCall(camera.setViewMatrix, "UnityEngine.Camera::set_worldToCameraMatrix_Injected") &&
                   FindInternalCall(camera.getOrthographicSize, "UnityEngine.Camera::get_orthographicSize") &&
                   FindInternalCall(camera.setOrthographicSize, "UnityEngine.Camera::set_orthographicSize") &&
                   FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution") &&
                   FindInternalCall(screen.setFullScreen, "UnityEngine.Screen::set_fullScreen");
        }
    }
}

namespace Config
{
    namespace
    {
        constexpr int maxDimension = 16384;
        constexpr int useGameSize = 1;

        constexpr float gameAspect = 16.0f / 9.0f;
        constexpr float unlimitedAspect = 100.0f;

        std::atomic<float> maxHudAspect = gameAspect;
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

        float ParseNumber(std::string_view text)
        {
            float value = 0.0f;
            std::from_chars(text.data(), text.data() + text.size(), value);
            return value;
        }

        float ReadMaxHudAspect(const std::filesystem::path& ini)
        {
            const std::string text = ReadAsciiText(ini, L"HUD", L"MaxRatio");
            if (text == "0")
                return unlimitedAspect;
            const std::size_t separator = text.find(':');
            if (separator == std::string::npos)
                return gameAspect;
            const float width = ParseNumber(std::string_view(text).substr(0, separator));
            const float height = ParseNumber(std::string_view(text).substr(separator + 1));
            return width > 0.0f && height > 0.0f ? (std::max)(gameAspect, width / height) : gameAspect;
        }

        Size ReadResolution(const std::filesystem::path& ini)
        {
            const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str())),
                             static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str())) };
            if (RunningOnMacOS())
            {
                SPDLOG_INFO("macOS host: using the in-game resolution instead of {}x{}.", size.width, size.height);
                return { useGameSize, useGameSize };
            }
            if (!size.IsValid() || size.width > maxDimension || size.height > maxDimension)
                return {};
            return size;
        }

        Size Resolution()
        {
            const std::uint64_t packed = packedResolution.load();
            return { static_cast<int>(packed & 0xFFFFFFFF), static_cast<int>(packed >> 32) };
        }

        bool FillsScreen()
        {
            return !Resolution().IsValid();
        }

        std::optional<Size> CustomResolution()
        {
            const Size size = Resolution();
            return size.IsValid() && size.width != useGameSize ? std::optional(size) : std::nullopt;
        }

        float MaxHudAspect()
        {
            return maxHudAspect.load();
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
            maxHudAspect = ReadMaxHudAspect(ini);
            const Size size = ReadResolution(ini);
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen size, 1 = in-game), HUD MaxRatio={:.3f}.", size.width, size.height, MaxHudAspect());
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

        std::optional<Size> CustomSize(HWND window)
        {
            const Size monitor = SizeOf(MonitorArea(window));
            const auto custom = Config::CustomResolution();
            if (!custom || !monitor.IsValid())
                return custom;
            return ShrinkToFit(*custom, monitor);
        }

        RECT CenteredArea(Size size, const RECT& bounds)
        {
            const Size outer = SizeOf(bounds);
            const LONG left = bounds.left + (outer.width - size.width) / 2;
            const LONG top = bounds.top + (outer.height - size.height) / 2;
            return { left, top, left + size.width, top + size.height };
        }

        void MakeBorderless(HWND window, Size size)
        {
            constexpr LONG_PTR frameStyles = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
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
                const auto size = CustomSize(window);
                if (window && size && !IsIconic(window))
                    MakeBorderless(window, *size);
            }
        }
    }
}

namespace GameHooks
{
    void EnsureInstalled();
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

        struct Request
        {
            Size size;
            Unity::FullScreenMode mode = Unity::FullScreenMode::Windowed;
        };

        std::optional<Request> gameRequest;

        Request Wanted(const Request& game)
        {
            const HWND window = Window::Find();
            if (const auto custom = Window::CustomSize(window))
                return { *custom, Unity::FullScreenMode::Windowed };
            const Size monitor = Window::SizeOf(Window::MonitorArea(window));
            const bool staysWindowed = game.mode == Unity::FullScreenMode::Windowed && !Config::FillsScreen();
            if (staysWindowed || !monitor.IsValid())
                return game;
            return { monitor, Unity::FullScreenMode::FullScreenWindow };
        }

        void Apply(const Request& game)
        {
            const Request wanted = Wanted(game);
            constexpr int defaultRefreshRate = 0;
            SPDLOG_INFO("Resolution {}x{} (mode {}) -> {}x{} (mode {}).", game.size.width, game.size.height,
                        static_cast<int>(game.mode), wanted.size.width, wanted.size.height,
                        static_cast<int>(wanted.mode));
            setResolutionHook.call<void>(wanted.size.width, wanted.size.height, wanted.mode, defaultRefreshRate);
        }

        void OnSetResolution(int width, int height, Unity::FullScreenMode mode, int)
        {
            GameHooks::EnsureInstalled();
            gameRequest = Request{ { width, height }, mode };
            Apply(*gameRequest);
        }

        void OnSetFullScreen(bool fullScreen)
        {
            Request request = gameRequest.value_or(Request{ Current() });
            request.mode = fullScreen ? Unity::FullScreenMode::FullScreenWindow : Unity::FullScreenMode::Windowed;
            gameRequest = request;
            Apply(request);
        }

        void ReapplyIfEdited()
        {
            constexpr ULONGLONG checkIntervalMilliseconds = 1000;
            static ULONGLONG nextCheck = 0;
            const ULONGLONG now = GetTickCount64();
            if (now < nextCheck)
                return;
            nextCheck = now + checkIntervalMilliseconds;
            const std::uint64_t previous = Config::packedResolution;
            if (Config::ReloadIfEdited() && gameRequest && Config::packedResolution != previous)
                Apply(*gameRequest);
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

namespace TitlePicture
{
    namespace
    {
        constexpr const wchar_t* pictureName = L"startMenuBG01";

        SafetyHookInline startHook;
        UnityObject (*findObject)(const void* name, MethodInfo method) = nullptr;
        void* rendererType = nullptr;

        struct Picture
        {
            int scene = 0;
            Unity::Bounds bounds{};
        };

        std::optional<Picture> picture;

        void OnStart(UnityObject component, MethodInfo method)
        {
            const UnityObject object = findObject(Il2Cpp::exports.newString(pictureName), nullptr);
            const UnityObject renderer = object ? Unity::getComponent(object, rendererType, nullptr) : nullptr;
            picture.reset();
            if (renderer)
                Unity::getRendererBounds(renderer, &picture.emplace(Unity::ActiveScene()).bounds);
            startHook.unsafe_call<void>(component, method);
        }

        std::optional<Unity::Bounds> Limits()
        {
            if (picture && picture->scene != Unity::ActiveScene())
                picture.reset();
            return picture ? std::optional(picture->bounds) : std::nullopt;
        }

        bool Install()
        {
            const auto gameObject = Il2Cpp::FindClass("UnityEngine", "GameObject");
            rendererType = Il2Cpp::TypeObject(Il2Cpp::FindClass("UnityEngine", "Renderer"));
            return rendererType && Il2Cpp::FindMethod(Unity::getComponent, gameObject, "GetComponent", { "Type" }) &&
                   Il2Cpp::FindMethod(findObject, gameObject, "Find", { "String" }) &&
                   InstallHook(startHook, Il2Cpp::FindMethodCode(Il2Cpp::FindClass("", "StartMenu"), "Start", 0),
                               OnStart, "StartMenu.Start");
        }
    }
}

namespace Credits
{
    namespace
    {
        SafetyHookInline startHook;
        std::optional<int> scene;

        void OnStart(UnityObject component, MethodInfo method)
        {
            scene = Unity::ActiveScene();
            startHook.unsafe_call<void>(component, method);
        }

        bool AreRolling()
        {
            return scene && *scene == Unity::ActiveScene();
        }

        bool Install()
        {
            return InstallHook(startHook, Il2Cpp::FindMethodCode(Il2Cpp::FindClass("", "CreditsRoll"), "Start", 0),
                               OnStart, "CreditsRoll.Start");
        }
    }
}

namespace Room
{
    namespace
    {
        struct Range
        {
            float low = 0.0f;
            float high = 0.0f;

            float Length() const
            {
                return high - low;
            }

            bool Contains(const Range& other) const
            {
                constexpr float tolerance = 4.0f;
                return other.low >= low - tolerance && other.high <= high + tolerance;
            }
        };

        struct Fields
        {
            std::size_t enabled;
            std::size_t top;
            std::size_t bottom;
            std::size_t left;
            std::size_t right;
        };

        Fields fields{};
        constexpr Size gameScreen{ 1280, 720 };

        SafetyHookInline adjustDeltaHook;
        SafetyHookInline setMapSceneHook;
        SafetyHookInline screenWidthHook;
        SafetyHookInline screenHeightHook;
        bool readingRoomLimits = false;
        UnityObject boundaries = nullptr;
        UnityObject (*getController)(UnityObject component, MethodInfo method) = nullptr;
        void (*calculateScreenSize)(UnityObject controller, MethodInfo method) = nullptr;
        void (*resetStartSize)(UnityObject controller, Unity::Vector2 size, MethodInfo method) = nullptr;

        int OnScreenWidth()
        {
            return readingRoomLimits ? gameScreen.width : screenWidthHook.unsafe_call<int>();
        }

        int OnScreenHeight()
        {
            return readingRoomLimits ? gameScreen.height : screenHeightHook.unsafe_call<int>();
        }

        void OnSetMapScene(UnityObject manager, MethodInfo method)
        {
            readingRoomLimits = true;
            setMapSceneHook.unsafe_call<void>(manager, method);
            readingRoomLimits = false;
        }

        void MeasureScreenAgain(UnityObject component)
        {
            constexpr Unity::Vector2 gameView{ 640.0f, 360.0f };
            const UnityObject controller = getController(component, nullptr);
            calculateScreenSize(controller, nullptr);
            resetStartSize(controller, gameView, nullptr);
        }

        void* OnAdjustDelta(void* result, UnityObject component, float deltaTime, const void* delta, MethodInfo method)
        {
            if (component != boundaries)
                MeasureScreenAgain(component);
            boundaries = component;
            return adjustDeltaHook.unsafe_call<void*>(result, component, deltaTime, delta, method);
        }

        bool IsKnown()
        {
            return TitlePicture::Limits() || (Unity::IsAlive(boundaries) && FieldAt<bool>(boundaries, fields.enabled));
        }

        Range Horizontal()
        {
            if (const auto title = TitlePicture::Limits())
                return { title->center.x - title->extents.x, title->center.x + title->extents.x };
            return { FieldAt<float>(boundaries, fields.left), FieldAt<float>(boundaries, fields.right) };
        }

        Range Vertical()
        {
            if (const auto title = TitlePicture::Limits())
                return { title->center.y - title->extents.y, title->center.y + title->extents.y };
            return { FieldAt<float>(boundaries, fields.bottom), FieldAt<float>(boundaries, fields.top) };
        }

        bool Install()
        {
            constexpr const char* space = "Com.LuisPedroFonseca.ProCamera2D";
            const auto type = Il2Cpp::FindClass(space, "ProCamera2DNumericBoundaries");
            const auto controller = Il2Cpp::FindClass(space, "ProCamera2D");
            if (!Il2Cpp::FindMethod(getController, Il2Cpp::FindClass(space, "BasePC2D"), "get_ProCamera2D", {}) ||
                !Il2Cpp::FindMethod(calculateScreenSize, controller, "CalculateScreenSize", {}) ||
                !Il2Cpp::FindMethod(resetStartSize, controller, "ResetStartSize", { "Vector2" }))
                return false;
            const auto enabled = Il2Cpp::FindFieldOffset(type, "UseNumericBoundaries");
            const auto top = Il2Cpp::FindFieldOffset(type, "TopBoundary");
            const auto bottom = Il2Cpp::FindFieldOffset(type, "BottomBoundary");
            const auto left = Il2Cpp::FindFieldOffset(type, "LeftBoundary");
            const auto right = Il2Cpp::FindFieldOffset(type, "RightBoundary");
            if (!enabled || !top || !bottom || !left || !right)
            {
                SPDLOG_ERROR("Room limit fields not found.");
                return false;
            }
            fields = { *enabled, *top, *bottom, *left, *right };
            return InstallHook(screenWidthHook, reinterpret_cast<void*>(Unity::screen.getWidth), OnScreenWidth,
                               "Screen.get_width") &&
                   InstallHook(screenHeightHook, reinterpret_cast<void*>(Unity::screen.getHeight), OnScreenHeight,
                               "Screen.get_height") &&
                   InstallHook(setMapSceneHook,
                               Il2Cpp::FindMethodCode(Il2Cpp::FindClass("", "LvlManager"), "SetMapScene", 0),
                               OnSetMapScene, "LvlManager.SetMapScene") &&
                   InstallHook(adjustDeltaHook, Il2Cpp::FindMethodCode(type, "AdjustDelta", 2), OnAdjustDelta,
                               "ProCamera2DNumericBoundaries.AdjustDelta");
        }
    }
}

namespace View
{
    namespace
    {
        constexpr Size gameView{ 640, 360 };

        struct Fields
        {
            std::size_t referenceSize;
            std::size_t camera;
        };

        struct Axis
        {
            int length = 0;
            float slide = 0.0f;
        };

        Fields fields{};
        SafetyHookInline beginFrameHook;
        SafetyHookInline pixelPerfectFrameHook;
        SafetyHookInline finalRectHook;
        SafetyHookInline worldSizeHook;
        SafetyHookInline getAspectHook;
        SafetyHookInline getOrthographicSizeHook;
        SafetyHookInline setOrthographicSizeHook;

        UnityObject pixelPerfect = nullptr;
        UnityObject camera = nullptr;
        Size frame = gameView;
        float gameOrthographicSize = gameView.height / 2.0f;
        bool rendering = false;

        Size WantedFrame(Size screen)
        {
            if (screen.Aspect() >= gameView.Aspect())
                return { FloorToEven(gameView.height * screen.Aspect()), gameView.height };
            return { gameView.width, FloorToEven(gameView.width / screen.Aspect()) };
        }

        float VerticalScale()
        {
            return static_cast<float>(frame.height) / gameView.height;
        }

        float Zoom()
        {
            return gameOrthographicSize * 2.0f / gameView.height;
        }

        Axis FitAxis(float center, int gameLength, int wantedLength, const Room::Range& room, float zoom)
        {
            const float gameHalf = gameLength * zoom / 2.0f;
            if (wantedLength == gameLength || !room.Contains({ center - gameHalf, center + gameHalf }))
                return { gameLength, 0.0f };
            const int length = (std::min)(wantedLength, FloorToEven(room.Length() / zoom));
            const float half = length * zoom / 2.0f;
            const float fitted = (std::clamp)(center, room.low + half, (std::max)(room.low + half, room.high - half));
            return { length, fitted - center };
        }

        struct Fit
        {
            Axis horizontal;
            Axis vertical;
        };

        Fit FitToRoom(const Unity::Matrix& view)
        {
            const Size wanted = WantedFrame(Resolution::Current());
            if (!Room::IsKnown() || Credits::AreRolling())
                return { { gameView.width, 0.0f }, { gameView.height, 0.0f } };
            return { FitAxis(-view.column[3][0], gameView.width, wanted.width, Room::Horizontal(), Zoom()),
                     FitAxis(-view.column[3][1], gameView.height, wanted.height, Room::Vertical(), Zoom()) };
        }

        Unity::Matrix ViewMatrix()
        {
            Unity::Matrix view{};
            Unity::camera.getViewMatrix(camera, &view);
            return view;
        }

        void Slide(const Fit& fit)
        {
            if (fit.horizontal.slide == 0.0f && fit.vertical.slide == 0.0f)
                return;
            Unity::Matrix view = ViewMatrix();
            view.column[3][0] -= fit.horizontal.slide;
            view.column[3][1] -= fit.vertical.slide;
            Unity::camera.setViewMatrix(camera, &view);
        }

        void SetFrame(Size size)
        {
            if (size == frame)
                return;
            frame = size;
            const Size screen = Resolution::Current();
            SPDLOG_INFO("Screen {}x{}: view {}x{}.", screen.width, screen.height, frame.width, frame.height);
        }

        Unity::Rect FillScreen(Unity::Rect rect, Size screen)
        {
            constexpr float tolerance = 0.01f;
            if (std::abs(rect.width - screen.width) < screen.width * tolerance)
            {
                rect.x = 0.0f;
                rect.width = static_cast<float>(screen.width);
            }
            if (std::abs(rect.height - screen.height) < screen.height * tolerance)
            {
                rect.y = 0.0f;
                rect.height = static_cast<float>(screen.height);
            }
            return rect;
        }

        Unity::Rect FrameOnScreen()
        {
            const Size screen = Resolution::Current();
            const float scale = (std::min)(static_cast<float>(screen.width) / frame.width,
                                           static_cast<float>(screen.height) / frame.height);
            const float width = std::round(frame.width * scale);
            const float height = std::round(frame.height * scale);
            return FillScreen({ std::floor((screen.width - width) / 2.0f), std::floor((screen.height - height) / 2.0f),
                                width, height }, screen);
        }

        Unity::Rect* OnFinalRect(Unity::Rect* result, void* internal, int screenWidth, int screenHeight,
                                 MethodInfo method)
        {
            finalRectHook.unsafe_call<Unity::Rect*>(result, internal, screenWidth, screenHeight, method);
            *result = FillScreen(*result, { screenWidth, screenHeight });
            return result;
        }

        void FrameWithoutPixelPerfect()
        {
            Unity::camera.resetViewMatrix(camera);
            const Fit fit = FitToRoom(ViewMatrix());
            SetFrame({ fit.horizontal.length, fit.vertical.length });
            const Unity::Rect rect = FrameOnScreen();
            Unity::camera.setPixelRect(camera, &rect);
            setOrthographicSizeHook.unsafe_call<void>(camera, gameOrthographicSize * VerticalScale());
            Slide(fit);
        }

        void OnPixelPerfectFrame(UnityObject component, void* context, void* cameras, MethodInfo method)
        {
            pixelPerfect = component;
            camera = FieldAt<UnityObject>(component, fields.camera);
            gameOrthographicSize = gameView.height / 2.0f;
            Unity::camera.resetViewMatrix(camera);
            const Fit fit = FitToRoom(ViewMatrix());
            SetFrame({ fit.horizontal.length, fit.vertical.length });
            FieldAt<Size>(component, fields.referenceSize) = frame;
            pixelPerfectFrameHook.unsafe_call<void>(component, context, cameras, method);
            Slide(FitToRoom(ViewMatrix()));
        }

        void OnBeginFrame(void* context, void* cameras, MethodInfo method)
        {
            Resolution::ReapplyIfEdited();
            rendering = true;
            beginFrameHook.unsafe_call<void>(context, cameras, method);
            if (Unity::IsAlive(pixelPerfect) && Unity::IsAlive(camera) && !Unity::isEnabled(pixelPerfect))
                FrameWithoutPixelPerfect();
            rendering = false;
        }

        bool IsGameLogic(UnityObject target)
        {
            const bool isGameCamera = target == camera || !Unity::IsAlive(camera);
            return !rendering && isGameCamera;
        }

        std::uint64_t OnGetWorldSize(UnityObject target, float distance, MethodInfo method)
        {
            if (!IsGameLogic(target))
                return worldSizeHook.unsafe_call<std::uint64_t>(target, distance, method);
            const float height = gameOrthographicSize * 2.0f;
            return std::bit_cast<std::uint64_t>(Unity::Vector2{ height * gameView.Aspect(), height });
        }

        float OnGetAspect(UnityObject target)
        {
            return IsGameLogic(target) ? gameView.Aspect() : getAspectHook.unsafe_call<float>(target);
        }

        float OnGetOrthographicSize(UnityObject target)
        {
            return IsGameLogic(target) ? gameOrthographicSize : getOrthographicSizeHook.unsafe_call<float>(target);
        }

        void OnSetOrthographicSize(UnityObject target, float size)
        {
            if (IsGameLogic(target))
            {
                gameOrthographicSize = size;
                size *= VerticalScale();
            }
            setOrthographicSizeHook.unsafe_call<void>(target, size);
        }

        bool FindFields(Il2Cpp::Class type)
        {
            const auto width = Il2Cpp::FindFieldOffset(type, "m_RefResolutionX");
            const auto height = Il2Cpp::FindFieldOffset(type, "m_RefResolutionY");
            const auto cameraField = Il2Cpp::FindFieldOffset(type, "m_Camera");
            if (!width || !height || !cameraField || *height != *width + sizeof(int))
            {
                SPDLOG_ERROR("PixelPerfectCamera fields not found.");
                return false;
            }
            fields = { *width, *cameraField };
            return true;
        }

        bool Install()
        {
            constexpr const char* space = "UnityEngine.Experimental.Rendering.Universal";
            const auto component = Il2Cpp::FindClass(space, "PixelPerfectCamera");
            const auto internal = Il2Cpp::FindClass(space, "PixelPerfectCameraInternal");
            const auto cameraTools = Il2Cpp::FindClass("Com.LuisPedroFonseca.ProCamera2D", "Utils");
            const auto pipeline = Il2Cpp::FindClass("UnityEngine.Rendering", "RenderPipeline");
            return FindFields(component) &&
                   InstallHook(finalRectHook, Il2Cpp::FindMethodCode(internal, "CalculateFinalBlitPixelRect", 2),
                               OnFinalRect, "PixelPerfectCameraInternal.CalculateFinalBlitPixelRect") &&
                   InstallHook(worldSizeHook,
                               Il2Cpp::FindMethodCode(cameraTools, "GetScreenSizeInWorldCoords", 2), OnGetWorldSize,
                               "Utils.GetScreenSizeInWorldCoords") &&
                   InstallHook(getAspectHook, reinterpret_cast<void*>(Unity::camera.getAspect), OnGetAspect,
                               "Camera.get_aspect") &&
                   InstallHook(getOrthographicSizeHook, reinterpret_cast<void*>(Unity::camera.getOrthographicSize),
                               OnGetOrthographicSize, "Camera.get_orthographicSize") &&
                   InstallHook(setOrthographicSizeHook, reinterpret_cast<void*>(Unity::camera.setOrthographicSize),
                               OnSetOrthographicSize, "Camera.set_orthographicSize") &&
                   InstallHook(beginFrameHook, Il2Cpp::FindMethodCode(pipeline, "BeginFrameRendering", 2),
                               OnBeginFrame, "RenderPipeline.BeginFrameRendering") &&
                   InstallHook(pixelPerfectFrameHook, Il2Cpp::FindMethodCode(component, "OnBeginFrameRendering", 2),
                               OnPixelPerfectFrame, "PixelPerfectCamera.OnBeginFrameRendering");
        }
    }
}

namespace UiLayout
{
    namespace
    {
        constexpr Unity::Vector2 gameScreen{ 1280.0f, 720.0f };
        constexpr std::wstring_view borderCanvas = L"Border";
        constexpr std::wstring_view shadowCanvas = L"ShadowCanvas";
        constexpr std::wstring_view titlePanel = L"StartMenuContainer";
        constexpr std::wstring_view dialogueScreen = L"JRPG Template Standard Dialogue UI";
        constexpr std::wstring_view lowerDialogue = L"Dialogue Panel";
        constexpr std::wstring_view upperDialogue = L"Dialogue Panel (1)";
        constexpr std::array readingScreens{ L"FullScreenText"sv, L"HalfScreenText"sv, L"FullScreenTextWhiteSpace"sv };
        constexpr std::wstring_view mainPanel = L"Main Panel";
        constexpr std::wstring_view textPanel = L"Text Panel";
        constexpr std::array topPanels{ L"CTBBarOuterBox"sv, L"overDriveBar"sv, L"skillNameBox"sv, L"FleeField"sv,
                                        L"SwitchField"sv, L"LocationBG"sv, L"fastMode1"sv, L"fastMode1 (2)"sv,
                                        L"PopUps"sv };
        constexpr std::array bottomPanels{ L"BattleCommandsOuter"sv, L"PartyField"sv, L"QuestTracker"sv,
                                           L"Fishing (4)"sv };
        constexpr std::array cornerTexts{ L"Text (TMP)"sv, L"Text (TMP) (1)"sv, L"Image (1)"sv };

        constexpr std::array leftPanels{ L"BattleCommandsOuter"sv, L"overDriveBar"sv, L"FleeField"sv, L"SwitchField"sv,
                                         L"fastMode1"sv, L"fastMode1 (2)"sv };
        constexpr std::array rightPanels{ L"CTBBarOuterBox"sv, L"skillNameBox"sv, L"PartyField"sv, L"QuestTracker"sv,
                                          L"PopUps"sv };

        struct Anchors
        {
            Unity::Vector2 low;
            Unity::Vector2 high;

            bool operator==(const Anchors&) const = default;
        };

        struct Panel
        {
            Anchors game;
            Anchors applied;
        };

        struct Canvas
        {
            Size screen;
            int childCount = 0;
            float maxHudAspect = 0.0f;

            bool operator==(const Canvas&) const = default;
        };

        struct EdgePanels
        {
            bool atSides = false;
            bool atTopOrBottom = false;
        };

        struct Fields
        {
            std::size_t scaleMode;
            std::size_t referenceSize;
            std::size_t matchMode;
            std::size_t canvas;
        };

        struct MaskFields
        {
            std::size_t targetsChanged;
            std::size_t mustClip;
        };

        Fields fields{};
        MaskFields maskFields{};
        SafetyHookInline handleHook;
        SafetyHookInline clipHook;
        SafetyHookInline cullGraphicHook;
        SafetyHookInline cullTextHook;
        std::unordered_map<int, Canvas> canvases;
        std::unordered_map<int, Panel> panels;
        std::unordered_map<int, Unity::Vector2> backdrops;
        std::unordered_map<int, int> maskUpdates;
        bool clippingOwnMask = false;
        void* graphicType = nullptr;
        void* rectTransformType = nullptr;
        void* maskType = nullptr;
        void* imageType = nullptr;
        std::size_t spriteField = 0;
        ManagedArray* (*getComponentsInChildren)(UnityObject gameObject, void* type, std::uint64_t inactive,
                                                 MethodInfo method) = nullptr;
        void (*setMaskable)(UnityObject graphic, std::uint64_t maskable, MethodInfo method) = nullptr;
        void (*setMaskPadding)(UnityObject mask, const Unity::Rect* padding, MethodInfo method) = nullptr;
        int (*getRenderMode)(UnityObject canvas) = nullptr;
        bool (*isRootCanvas)(UnityObject canvas) = nullptr;

        Unity::Vector2 CanvasSize(Size screen)
        {
            if (screen.Aspect() >= gameScreen.x / gameScreen.y)
                return { gameScreen.y * screen.Aspect(), gameScreen.y };
            return { gameScreen.x, gameScreen.x / screen.Aspect() };
        }

        template <std::size_t count>
        bool Contains(const std::array<std::wstring_view, count>& names, std::wstring_view name)
        {
            return std::ranges::find(names, name) != names.end();
        }

        float LowerMargin(std::wstring_view panel, float freeHeight)
        {
            if (Contains(topPanels, panel))
                return freeHeight;
            return Contains(bottomPanels, panel) ? 0.0f : freeHeight / 2.0f;
        }

        float HudWidth(float canvasWidth)
        {
            return (std::min)(canvasWidth, gameScreen.y * Config::MaxHudAspect());
        }

        float LeftHudEdge(float canvasWidth)
        {
            return (canvasWidth - (std::max)(gameScreen.x, HudWidth(canvasWidth))) / 2.0f;
        }

        float LeftMargin(std::wstring_view panel, float canvasWidth)
        {
            const float center = (canvasWidth - gameScreen.x) / 2.0f;
            const float shift = center - LeftHudEdge(canvasWidth);
            if (Contains(leftPanels, panel))
                return center - shift;
            return Contains(rightPanels, panel) ? center + shift : center;
        }

        Anchors ReadAnchors(UnityObject transform)
        {
            Anchors anchors{};
            Unity::transform.getAnchorMin(transform, &anchors.low);
            Unity::transform.getAnchorMax(transform, &anchors.high);
            return anchors;
        }

        void WriteAnchors(UnityObject transform, const Anchors& anchors)
        {
            Unity::transform.setAnchorMin(transform, &anchors.low);
            Unity::transform.setAnchorMax(transform, &anchors.high);
        }

        Panel& UpdatedPanel(UnityObject transform)
        {
            Panel& panel = panels[Unity::InstanceId(transform)];
            const Anchors current = ReadAnchors(transform);
            if (!(current == panel.applied))
                panel.game = current;
            return panel;
        }

        void PlaceInBox(UnityObject transform, Unity::Vector2 boxCorner, Unity::Vector2 boxSize)
        {
            Panel& panel = UpdatedPanel(transform);
            const auto place = [&](Unity::Vector2 anchor) -> Unity::Vector2 {
                return { boxCorner.x + anchor.x * boxSize.x, boxCorner.y + anchor.y * boxSize.y };
            };
            panel.applied = { place(panel.game.low), place(panel.game.high) };
            WriteAnchors(transform, panel.applied);
        }

        bool IsCornerText(UnityObject transform, std::wstring_view name)
        {
            if (!Contains(cornerTexts, name))
                return false;
            const Anchors& anchors = UpdatedPanel(transform).game;
            const bool isTopOrBottom = anchors.low.y == 0.0f || anchors.low.y == 1.0f;
            return anchors.low == anchors.high && anchors.low.x == 0.0f && isTopOrBottom;
        }

        void PlacePanel(UnityObject transform, std::wstring_view name, Unity::Vector2 canvasSize)
        {
            const float freeHeight = canvasSize.y - gameScreen.y;
            const bool isCornerText = IsCornerText(transform, name);
            const float left = isCornerText ? LeftHudEdge(canvasSize.x) : LeftMargin(name, canvasSize.x);
            const float bottom = isCornerText ? UpdatedPanel(transform).game.low.y * freeHeight
                                              : LowerMargin(name, freeHeight);
            PlaceInBox(transform, { left / canvasSize.x, bottom / canvasSize.y },
                       { gameScreen.x / canvasSize.x, gameScreen.y / canvasSize.y });
        }

        bool IsUiElement(UnityObject transform)
        {
            return Unity::getComponent(Unity::gameObjectOf(transform), rectTransformType, nullptr) != nullptr;
        }

        void KeepContentSize(UnityObject backdrop, Unity::Vector2 gameSize, Unity::Vector2 grownSize)
        {
            Unity::Vector2 pivot{};
            Unity::transform.getPivot(backdrop, &pivot);
            const Unity::Vector2 share{ gameSize.x / grownSize.x, gameSize.y / grownSize.y };
            const Unity::Vector2 corner{ pivot.x * (1.0f - share.x), pivot.y * (1.0f - share.y) };
            const int count = Unity::transform.getChildCount(backdrop);
            for (int i = 0; i < count; ++i)
                if (const UnityObject child = Unity::transform.getChild(backdrop, i); IsUiElement(child))
                    PlaceInBox(child, corner, share);
        }

        bool CoversScreen(UnityObject gameObject, const Anchors& anchors)
        {
            const bool fullWidth = anchors.low.x == 0.0f && anchors.high.x == 1.0f;
            const bool fullHeight = anchors.low.y == 0.0f && anchors.high.y == 1.0f;
            const bool isBand = fullWidth && !fullHeight && anchors.high.y - anchors.low.y < 0.1f;
            return isBand || (fullWidth && fullHeight && Unity::getComponent(gameObject, graphicType, nullptr));
        }

        void ExcludeFromMask(UnityObject gameObject)
        {
            const ManagedArray* const graphics = getComponentsInChildren(gameObject, graphicType, 1, nullptr);
            for (std::size_t i = 0; graphics && i < graphics->count; ++i)
                setMaskable(graphics->items[i], 0, nullptr);
        }

        UnityObject FindChild(UnityObject parent, std::wstring_view name)
        {
            const int count = parent ? Unity::transform.getChildCount(parent) : 0;
            for (int i = 0; i < count; ++i)
                if (const UnityObject child = Unity::transform.getChild(parent, i);
                    Il2Cpp::Text(Unity::getName(child)) == name)
                    return child;
            return nullptr;
        }

        void Grow(UnityObject transform, UnityObject contentParent, Unity::Vector2 minimumSize)
        {
            Unity::Vector2 size{};
            Unity::transform.getSizeDelta(transform, &size);
            const Unity::Vector2 game = backdrops.try_emplace(Unity::InstanceId(transform), size).first->second;
            const Unity::Vector2 grown{ (std::max)(game.x, minimumSize.x), (std::max)(game.y, minimumSize.y) };
            Unity::transform.setSizeDelta(transform, &grown);
            KeepContentSize(contentParent, game, grown);
        }

        void WidenShade(UnityObject dialogue, float canvasWidth)
        {
            const UnityObject shade = FindChild(dialogue, mainPanel);
            if (!shade)
                return;
            Grow(shade, shade, { canvasWidth, 0.0f });
            ExcludeFromMask(Unity::gameObjectOf(shade));
        }

        void GrowReadingScreen(UnityObject screen, Unity::Vector2 canvasSize)
        {
            const UnityObject shade = FindChild(FindChild(screen, mainPanel), textPanel);
            if (!shade)
                return;
            Grow(screen, shade, canvasSize);
            ExcludeFromMask(Unity::gameObjectOf(screen));
        }

        void PlaceDialogues(UnityObject screen, Unity::Vector2 canvasSize)
        {
            const float toEdge = (canvasSize.y - gameScreen.y) / 2.0f / gameScreen.y;
            const int count = Unity::transform.getChildCount(screen);
            for (int i = 0; i < count; ++i)
            {
                const UnityObject child = Unity::transform.getChild(screen, i);
                const std::wstring_view name = Il2Cpp::Text(Unity::getName(child));
                if (name == lowerDialogue || name == upperDialogue)
                    PlaceInBox(child, { 0.0f, name == upperDialogue ? toEdge : -toEdge }, { 1.0f, 1.0f });
                WidenShade(child, canvasSize.x);
            }
        }

        bool IsPlainPicture(UnityObject gameObject)
        {
            const UnityObject image = Unity::getComponent(gameObject, imageType, nullptr);
            if (!image)
                return false;
            const UnityObject sprite = FieldAt<UnityObject>(image, spriteField);
            return !sprite || Il2Cpp::Text(Unity::getName(sprite)).ends_with(L"Pixel");
        }

        bool GrowBackdrop(UnityObject gameObject, UnityObject transform, Unity::Vector2 canvasSize)
        {
            const Anchors anchors = ReadAnchors(transform);
            if (!(anchors.low == anchors.high))
                return false;
            Unity::Vector2 size{};
            Unity::Vector3 scale{};
            Unity::transform.getSizeDelta(transform, &size);
            Unity::transform.getLocalScale(transform, &scale);
            const bool isBackdrop = backdrops.contains(Unity::InstanceId(transform)) ||
                (size.x * scale.x >= gameScreen.x && size.y * scale.y >= gameScreen.y && IsPlainPicture(gameObject));
            if (!isBackdrop || scale.x <= 0.0f || scale.y <= 0.0f)
                return false;
            Grow(transform, transform, { canvasSize.x / scale.x, canvasSize.y / scale.y });
            return true;
        }

        void StretchVignette(UnityObject container, Unity::Vector2 canvasSize)
        {
            const int count = Unity::transform.getChildCount(container);
            for (int i = 0; i < count; ++i)
            {
                const UnityObject child = Unity::transform.getChild(container, i);
                if (Il2Cpp::Text(Unity::getName(child)) != L"vignette")
                    continue;
                const float side = (canvasSize.x / gameScreen.x - 1.0f) / 2.0f;
                const float top = (canvasSize.y / gameScreen.y - 1.0f) / 2.0f;
                WriteAnchors(child, { { -side, -top }, { 1.0f + side, 1.0f + top } });
                ExcludeFromMask(Unity::gameObjectOf(child));
            }
        }

        void MaskOutside(UnityObject gameObject, Unity::Vector2 canvasSize, EdgePanels edgePanels)
        {
            UnityObject mask = Unity::getComponent(gameObject, maskType, nullptr);
            if (!mask)
                mask = Unity::addComponent(gameObject, maskType);
            if (!mask)
                return;
            const float width = edgePanels.atSides ? (std::max)(gameScreen.x, HudWidth(canvasSize.x)) : gameScreen.x;
            const float side = (canvasSize.x - width) / 2.0f;
            const float top = edgePanels.atTopOrBottom ? 0.0f : (canvasSize.y - gameScreen.y) / 2.0f;
            const Unity::Rect padding{ side, top, side, top };
            setMaskPadding(mask, &padding, nullptr);
            constexpr int framesUntilCanvasSettles = 3;
            maskUpdates[Unity::InstanceId(mask)] = framesUntilCanvasSettles;
        }

        void OnPerformClipping(UnityObject mask, MethodInfo method)
        {
            const auto updates = maskUpdates.find(Unity::InstanceId(mask));
            if (updates == maskUpdates.end())
            {
                clipHook.unsafe_call<void>(mask, method);
                return;
            }
            const bool isChanged = FieldAt<bool>(mask, maskFields.targetsChanged) ||
                                   FieldAt<bool>(mask, maskFields.mustClip);
            if (!isChanged && updates->second == 0)
                return;
            updates->second = (std::max)(0, updates->second - 1);
            clippingOwnMask = true;
            clipHook.unsafe_call<void>(mask, method);
            clippingOwnMask = false;
        }

        void Cull(SafetyHookInline& hook, UnityObject graphic, const Unity::Rect* clip, std::uint64_t isValid,
                  MethodInfo method)
        {
            constexpr Unity::Rect everywhere{ -1.0e6f, -1.0e6f, 2.0e6f, 2.0e6f };
            Unity::Rect area = clippingOwnMask ? everywhere : *clip;
            hook.unsafe_call<void>(graphic, &area, clippingOwnMask ? 1 : isValid, method);
        }

        void OnCullGraphic(UnityObject graphic, const Unity::Rect* clip, std::uint64_t isValid, MethodInfo method)
        {
            Cull(cullGraphicHook, graphic, clip, isValid, method);
        }

        void OnCullText(UnityObject graphic, const Unity::Rect* clip, std::uint64_t isValid, MethodInfo method)
        {
            Cull(cullTextHook, graphic, clip, isValid, method);
        }

        EdgePanels ArrangeChildren(UnityObject parent, Unity::Vector2 canvasSize)
        {
            EdgePanels edgePanels;
            const int count = Unity::transform.getChildCount(parent);
            for (int i = 0; i < count; ++i)
            {
                const UnityObject child = Unity::transform.getChild(parent, i);
                const UnityObject childObject = Unity::gameObjectOf(child);
                if (!IsUiElement(child))
                    continue;
                if (!panels.contains(Unity::InstanceId(child)) && CoversScreen(childObject, ReadAnchors(child)))
                {
                    ExcludeFromMask(childObject);
                    continue;
                }
                const std::wstring_view name = Il2Cpp::Text(Unity::getName(child));
                if (Contains(topPanels, name) || Contains(bottomPanels, name) || IsCornerText(child, name))
                    edgePanels = { true, true };
                PlacePanel(child, name, canvasSize);
                if (Contains(readingScreens, name))
                    GrowReadingScreen(child, canvasSize);
                else if (GrowBackdrop(childObject, child, canvasSize))
                    ExcludeFromMask(childObject);
                if (name == titlePanel)
                    StretchVignette(child, canvasSize);
                if (name == dialogueScreen)
                {
                    PlaceDialogues(child, canvasSize);
                    edgePanels.atTopOrBottom = true;
                }
            }
            return edgePanels;
        }

        void Arrange(UnityObject component, const Canvas& canvas)
        {
            const UnityObject gameObject = Unity::gameObjectOf(component);
            const UnityObject root = Unity::transform.ofComponent(component);
            const std::wstring_view canvasName = Il2Cpp::Text(Unity::getName(gameObject));
            if (canvasName == borderCanvas)
            {
                Unity::setEnabled(FieldAt<UnityObject>(component, fields.canvas), false);
                return;
            }
            if (canvasName == shadowCanvas)
                return;
            const Unity::Vector2 canvasSize = CanvasSize(canvas.screen);
            const EdgePanels edgePanels = ArrangeChildren(root, canvasSize);
            MaskOutside(gameObject, canvasSize, edgePanels);
        }

        bool IsGameScreen(UnityObject component)
        {
            constexpr int scaleWithScreenSize = 1;
            constexpr int worldSpace = 2;
            const UnityObject canvas = FieldAt<UnityObject>(component, fields.canvas);
            return canvas && FieldAt<int>(component, fields.scaleMode) == scaleWithScreenSize &&
                   FieldAt<Unity::Vector2>(component, fields.referenceSize) == gameScreen && isRootCanvas(canvas) &&
                   getRenderMode(canvas) != worldSpace;
        }

        void OnHandle(UnityObject component, MethodInfo method)
        {
            constexpr int expand = 1;
            if (!IsGameScreen(component))
            {
                handleHook.unsafe_call<void>(component, method);
                return;
            }
            FieldAt<int>(component, fields.matchMode) = expand;
            handleHook.unsafe_call<void>(component, method);
            const Size screen = Resolution::Current();
            const Canvas current{ screen, Unity::transform.getChildCount(Unity::transform.ofComponent(component)),
                                  Config::MaxHudAspect() };
            Canvas& arranged = canvases[Unity::InstanceId(component)];
            if (!screen.IsValid() || arranged == current)
                return;
            arranged = current;
            Arrange(component, arranged);
        }

        bool FindFields(Il2Cpp::Class type)
        {
            const auto scaleMode = Il2Cpp::FindFieldOffset(type, "m_UiScaleMode");
            const auto referenceSize = Il2Cpp::FindFieldOffset(type, "m_ReferenceResolution");
            const auto matchMode = Il2Cpp::FindFieldOffset(type, "m_ScreenMatchMode");
            const auto canvas = Il2Cpp::FindFieldOffset(type, "m_Canvas");
            if (!scaleMode || !referenceSize || !matchMode || !canvas)
                return false;
            fields = { *scaleMode, *referenceSize, *matchMode, *canvas };
            return true;
        }

        bool FindMethods()
        {
            constexpr const char* space = "UnityEngine.UI";
            const auto gameObject = Il2Cpp::FindClass("UnityEngine", "GameObject");
            const auto image = Il2Cpp::FindClass(space, "Image");
            const auto sprite = Il2Cpp::FindFieldOffset(image, "m_Sprite");
            const auto graphic = Il2Cpp::FindClass(space, "MaskableGraphic");
            const auto mask = Il2Cpp::FindClass(space, "RectMask2D");
            graphicType = Il2Cpp::TypeObject(graphic);
            maskType = Il2Cpp::TypeObject(mask);
            imageType = Il2Cpp::TypeObject(image);
            spriteField = sprite.value_or(0);
            rectTransformType = Il2Cpp::TypeObject(Il2Cpp::FindClass("UnityEngine", "RectTransform"));
            const auto targetsChanged = Il2Cpp::FindFieldOffset(mask, "m_ShouldRecalculateClipRects");
            const auto mustClip = Il2Cpp::FindFieldOffset(mask, "m_ForceClip");
            maskFields = { targetsChanged.value_or(0), mustClip.value_or(0) };
            return sprite && targetsChanged && mustClip && graphicType && maskType && rectTransformType && Unity::getComponent &&
                   Il2Cpp::FindMethod(getComponentsInChildren, gameObject, "GetComponentsInChildren",
                                      { "Type", "Boolean" }) &&
                   Il2Cpp::FindMethod(setMaskable, graphic, "set_maskable", { "Boolean" }) &&
                   Il2Cpp::FindMethod(setMaskPadding, mask, "set_padding", { "Vector4" }) &&
                   Il2Cpp::FindInternalCall(getRenderMode, "UnityEngine.Canvas::get_renderMode") &&
                   Il2Cpp::FindInternalCall(isRootCanvas, "UnityEngine.Canvas::get_isRootCanvas");
        }

        bool Install()
        {
            const auto scaler = Il2Cpp::FindClass("UnityEngine.UI", "CanvasScaler");
            if (!FindFields(scaler) || !FindMethods())
            {
                SPDLOG_ERROR("UI functions not found, the HUD and menus stay as they are.");
                return false;
            }
            const auto mask = Il2Cpp::FindClass("UnityEngine.UI", "RectMask2D");
            const auto graphic = Il2Cpp::FindClass("UnityEngine.UI", "MaskableGraphic");
            const auto text = Il2Cpp::FindClass("TMPro", "TextMeshProUGUI");
            return InstallHook(cullGraphicHook, Il2Cpp::FindMethodCode(graphic, "Cull", 2), OnCullGraphic,
                               "MaskableGraphic.Cull") &&
                   InstallHook(cullTextHook, Il2Cpp::FindMethodCode(text, "Cull", 2), OnCullText,
                               "TextMeshProUGUI.Cull") &&
                   InstallHook(clipHook, Il2Cpp::FindMethodCode(mask, "PerformClipping", 0), OnPerformClipping,
                               "RectMask2D.PerformClipping") &&
                   InstallHook(handleHook, Il2Cpp::FindMethodCode(scaler, "Handle", 0), OnHandle, "CanvasScaler.Handle");
        }
    }
}

namespace GameHooks
{
    void EnsureInstalled()
    {
        static bool tried = false;
        if (tried)
            return;
        tried = true;
        if (!Unity::FindInstanceIds() || !TitlePicture::Install() || !Room::Install() || !View::Install())
            ReportFailure("ChainedEchoes_ARFix: unsupported game version. See ChainedEchoes_ARFix.log.");
        Credits::Install();
        UiLayout::Install();
    }
}

namespace
{
    DWORD WINAPI Setup(void*)
    {
        if (!Il2Cpp::WaitForGameAssembly() || !Il2Cpp::LoadExports())
        {
            ReportFailure("ChainedEchoes_ARFix: GameAssembly.dll is not usable. The fix is not active.");
            return 1;
        }
        if (!WaitUntil([] { return Unity::ResolveCalls(); }))
        {
            ReportFailure("ChainedEchoes_ARFix: Unity functions not found. The fix is not active.");
            return 1;
        }
        if (!Resolution::Install())
        {
            ReportFailure("ChainedEchoes_ARFix: unsupported game version. See ChainedEchoes_ARFix.log.");
            return 1;
        }
        if (WaitUntil([] { return Window::Find() != nullptr; }))
            Window::KeepBorderlessForever();
        return 0;
    }

    void BecomeDpiAware()
    {
        using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        const auto setContext = reinterpret_cast<SetContext>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
        if (!setContext || !setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
            SetProcessDPIAware();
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
        BecomeDpiAware();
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
