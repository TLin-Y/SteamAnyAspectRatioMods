#include "stdafx.h"
#include "version.h"

#include <algorithm>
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
#include <string_view>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr const wchar_t* gameExecutable = L"SIGNALIS.exe";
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

        struct Array
        {
            void* klass;
            void* monitor;
            void* bounds;
            std::uintptr_t length;
            UnityObject items[1];
        };

        struct String
        {
            void* klass;
            void* monitor;
            int length;
            wchar_t characters[1];
        };

        HMODULE gameAssembly = nullptr;

        struct Exports
        {
            void* (*getDomain)();
            const void** (*getAssemblies)(const void* domain, std::size_t* count);
            const void* (*getImage)(const void* assembly);
            Class (*getClass)(const void* image, const char* space, const char* name);
            MethodInfo (*getMethod)(Class type, const char* name, int parameterCount);
            const void* (*classType)(Class type);
            UnityObject (*typeObject)(const void* type);
            void* (*resolveInternalCall)(const char* name);
            void* runtimeInvoke;
            UnityObject (*newObject)(Class type);
            void* (*getField)(Class type, const char* name);
            std::size_t (*getFieldOffset)(void* field);
            std::uint32_t (*pinObject)(UnityObject object, bool pinned);
            void (*getStaticValue)(void* field, void* value);
            Array* (*newArray)(Class elementType, std::uintptr_t length);
            void (*setStaticValue)(void* field, void* value);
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
                   LoadExport(exports.classType, "il2cpp_class_get_type") &&
                   LoadExport(exports.typeObject, "il2cpp_type_get_object") &&
                   LoadExport(exports.resolveInternalCall, "il2cpp_resolve_icall") &&
                   LoadExport(exports.runtimeInvoke, "il2cpp_runtime_invoke") &&
                   LoadExport(exports.newObject, "il2cpp_object_new") &&
                   LoadExport(exports.getField, "il2cpp_class_get_field_from_name") &&
                   LoadExport(exports.getFieldOffset, "il2cpp_field_get_offset") &&
                   LoadExport(exports.pinObject, "il2cpp_gchandle_new") &&
                   LoadExport(exports.getStaticValue, "il2cpp_field_static_get_value") &&
                   LoadExport(exports.newArray, "il2cpp_array_new") &&
                   LoadExport(exports.setStaticValue, "il2cpp_field_static_set_value");
        }

        bool WaitForGameAssembly()
        {
            return WaitUntil([] { return (gameAssembly = GetModuleHandleW(L"GameAssembly.dll")) != nullptr; });
        }

        void* FindInternalCallAddress(const char* name)
        {
            void* const function = exports.resolveInternalCall(name);
            if (!function)
                SPDLOG_ERROR("{} not found.", name);
            return function;
        }

        template <typename Function>
        bool FindInternalCall(Function& function, const char* name)
        {
            function = reinterpret_cast<Function>(FindInternalCallAddress(name));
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

        UnityObject TypeOf(Class type)
        {
            return type ? exports.typeObject(exports.classType(type)) : nullptr;
        }

        bool Equals(const String* text, std::string_view ascii)
        {
            if (!text || text->length != static_cast<int>(ascii.size()))
                return false;
            for (std::size_t i = 0; i < ascii.size(); ++i)
                if (text->characters[i] != static_cast<wchar_t>(ascii[i]))
                    return false;
            return true;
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

        struct Vector3
        {
            float x;
            float y;
            float z;
        };

        struct ScreenCalls
        {
            int (*getWidth)();
            int (*getHeight)();
            FullScreenMode (*getFullScreenMode)();
            void (*setResolution)(int width, int height, FullScreenMode mode, int refreshRate);
        };
        ScreenCalls screen{};

        struct ObjectMethods
        {
            Il2Cpp::Array* (*findObjects)(UnityObject type, MethodInfo);
            Il2Cpp::String* (*getName)(UnityObject object, MethodInfo);
            UnityObject (*getGameObject)(UnityObject component, MethodInfo);
            UnityObject (*getComponent)(UnityObject gameObject, UnityObject type);
            UnityObject (*getTransform)(UnityObject component, MethodInfo);
            bool (*isChildOf)(UnityObject transform, UnityObject parent, MethodInfo);
            void (*setLocalScale)(UnityObject transform, const Vector3* scale, MethodInfo);
        };
        ObjectMethods objects{};

        struct CameraMethods
        {
            UnityObject (*getMain)(MethodInfo);
            UnityObject (*getTargetTexture)(UnityObject camera, MethodInfo);
            void (*resetAspect)(UnityObject camera);
        };
        CameraMethods cameras{};

        struct TextureMethods
        {
            int (*getWidth)(UnityObject texture, MethodInfo);
            int (*getHeight)(UnityObject texture, MethodInfo);
            void (*setWidth)(UnityObject texture, int width, MethodInfo);
            void (*setHeight)(UnityObject texture, int height, MethodInfo);
            void (*release)(UnityObject texture, MethodInfo);
            bool (*create)(UnityObject texture, MethodInfo);
        };
        TextureMethods textures{};

        UnityObject cameraType = nullptr;

        bool ResolveScreen()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution");
        }

        bool ResolveObjects()
        {
            using Il2Cpp::FindClass;
            using Il2Cpp::FindMethod;
            const auto object = FindClass("UnityEngine", "Object");
            const auto component = FindClass("UnityEngine", "Component");
            const auto camera = FindClass("UnityEngine", "Camera");
            const auto texture = FindClass("UnityEngine", "RenderTexture");
            cameraType = Il2Cpp::TypeOf(camera);
            return cameraType && FindMethod(objects.findObjects, object, "FindObjectsOfType", 1) &&
                   FindMethod(objects.getName, object, "get_name", 0) &&
                   FindMethod(objects.getGameObject, component, "get_gameObject", 0) &&
                   FindMethod(objects.getTransform, component, "get_transform", 0) &&
                   FindMethod(objects.isChildOf, FindClass("UnityEngine", "Transform"), "IsChildOf", 1) &&
                   FindMethod(cameras.getMain, camera, "get_main", 0) &&
                   Il2Cpp::FindInternalCall(objects.getComponent, "UnityEngine.GameObject::GetComponent") &&
                   FindMethod(objects.setLocalScale, FindClass("UnityEngine", "Transform"), "set_localScale", 1) &&
                   FindMethod(cameras.getTargetTexture, camera, "get_targetTexture", 0) &&
                   Il2Cpp::FindInternalCall(cameras.resetAspect, "UnityEngine.Camera::ResetAspect") &&
                   FindMethod(textures.getWidth, texture, "get_width", 0) &&
                   FindMethod(textures.getHeight, texture, "get_height", 0) &&
                   FindMethod(textures.setWidth, texture, "set_width", 1) &&
                   FindMethod(textures.setHeight, texture, "set_height", 1) &&
                   FindMethod(textures.release, texture, "Release", 0) &&
                   FindMethod(textures.create, texture, "Create", 0);
        }

        bool HasComponent(UnityObject component, UnityObject type)
        {
            return objects.getComponent(objects.getGameObject(component, nullptr), type) != nullptr;
        }

        bool BelongsTo(UnityObject camera, UnityObject main)
        {
            if (!main)
                return false;
            if (camera == main)
                return true;
            const UnityObject transform = objects.getTransform(camera, nullptr);
            return transform && objects.isChildOf(transform, objects.getTransform(main, nullptr), nullptr);
        }

        Size TextureSize(UnityObject texture)
        {
            return { textures.getWidth(texture, nullptr), textures.getHeight(texture, nullptr) };
        }
    }
}

namespace Config
{
    namespace
    {
        constexpr int maxDimension = 16384;

        constexpr float minZoom = 0.5f;
        constexpr float maxZoom = 2.0f;

        bool enabled = true;
        std::atomic<float> zoom = 1.0f;
        std::atomic<bool> autoZoom = true;
        std::atomic<bool> zoomDarkRooms = false;
        bool skipIntro = true;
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

        bool ReadBool(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key, bool fallback)
        {
            wchar_t text[16]{};
            GetPrivateProfileStringW(section, key, fallback ? L"true" : L"false", text,
                                     static_cast<DWORD>(std::size(text)), ini.c_str());
            return _wcsicmp(text, L"false") != 0 && std::wcscmp(text, L"0") != 0;
        }

        float ReadZoom(const std::filesystem::path& ini, const wchar_t* key, float fallback)
        {
            wchar_t wide[32]{};
            GetPrivateProfileStringW(L"View", key, L"", wide, static_cast<DWORD>(std::size(wide)), ini.c_str());
            std::string text;
            for (const wchar_t* character = wide; *character && *character < 0x80; ++character)
                text.push_back(static_cast<char>(*character));
            if (text.empty())
                return fallback;
            float value = 0.0f;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && value >= minZoom && value <= maxZoom)
                return value;
            SPDLOG_WARN("View {} must be {}-{}; using {}.", text, minZoom, maxZoom, fallback);
            return fallback;
        }

        float Zoom()
        {
            return zoom.load();
        }

        void ToggleAutoZoom()
        {
            autoZoom = !autoZoom;
            SPDLOG_INFO("AutoZoom {}.", autoZoom.load());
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

        std::optional<std::filesystem::file_time_type> WriteTime()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(iniPath, error);
            return error ? std::nullopt : std::optional(time);
        }

        void LoadLiveSettings()
        {
            const Size size = ReadCustomResolution(iniPath).value_or(Size{});
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            zoom = ReadZoom(iniPath, L"Zoom", 1.0f);
            autoZoom = ReadBool(iniPath, L"View", L"AutoZoom", true);
            zoomDarkRooms = ReadBool(iniPath, L"View", L"AutoZoomDarkRooms", false);
            SPDLOG_INFO("Resolution={}x{} (0 = screen), Zoom={:.3f}, AutoZoom={}.", size.width, size.height, zoom.load(),
                        autoZoom.load());
        }

        void Load(const std::filesystem::path& ini)
        {
            iniPath = ini;
            loadedWriteTime = WriteTime();
            enabled = ReadBool(ini, L"AspectRatio", L"Enabled", true);
            skipIntro = ReadBool(ini, L"Intro", L"Skip", true);
            SPDLOG_INFO("AspectRatio Enabled={}, Intro Skip={}.", enabled, skipIntro);
            LoadLiveSettings();
        }

        bool ReloadIfEdited()
        {
            const auto time = WriteTime();
            if (!time || time == loadedWriteTime)
                return false;
            loadedWriteTime = time;
            SPDLOG_INFO("{}.ini changed.", sFixName);
            LoadLiveSettings();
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
            const Size current = Current();
            OnSetResolution(current.width, current.height, Unity::screen.getFullScreenMode(), 0);
        }

        bool Install()
        {
            return InstallHook(setResolutionHook, reinterpret_cast<void*>(Unity::screen.setResolution),
                               OnSetResolution, "Screen.SetResolution");
        }
    }
}

namespace View
{
    namespace
    {
        constexpr Size baseFrame{ 640, 360 };
        constexpr float quadUnitsPerPixel = 0.1f;
        constexpr ULONGLONG trackIntervalMilliseconds = 250;
        constexpr std::size_t maxDormantCameras = 64;
        constexpr std::size_t screenQuadOffset = 0x30;
        constexpr std::string_view screenTextureNames[] = { "MainScreen", "Enemy FX" };
        constexpr const char* selfSizingCameras[] = { "PixelPerfectCamera", "PixelPerfectCameraLocal",
                                                      "PixelPerfectCameraNu" };

        struct Camera
        {
            UnityObject camera;
            float gameSize;
            float gameFov;
            bool sizesItself;
            bool showsWorld;
            bool keepsFrame = false;
            float appliedSize = 0.0f;
            float appliedFov = 0.0f;
        };

        SafetyHookInline getSizeHook;
        SafetyHookInline setSizeHook;
        SafetyHookInline getFovHook;
        SafetyHookInline setFovHook;
        SafetyHookInline setAspectHook;
        SafetyHookInline setTargetHook;
        SafetyHookInline screenQuadHook;
        bool trackNow = false;
        std::vector<UnityObject> selfSizingTypes;
        std::vector<UnityObject> screenTextures;
        std::vector<Camera> tracked;
        std::vector<Camera> dormantCameras;
        float heightScale = 1.0f;
        float zoom = 1.0f;
        float roomFit = 1.0f;

        float WantedZoom()
        {
            return Config::Zoom() * (Config::autoZoom ? roomFit : 1.0f);
        }

        Camera* Find(UnityObject camera)
        {
            for (auto* list : { &tracked, &dormantCameras })
                for (auto& entry : *list)
                    if (entry.camera == camera)
                        return &entry;
            return nullptr;
        }

        float ZoomOf(const Camera& entry)
        {
            return entry.showsWorld ? zoom : 1.0f;
        }

        float WidenedFov(const Camera& entry, float fov)
        {
            constexpr float degreesToRadians = std::numbers::pi_v<float> / 180.0f;
            const float scale = (entry.keepsFrame ? 1.0f : heightScale) * ZoomOf(entry);
            return 2.0f * std::atan(std::tan(fov * degreesToRadians / 2.0f) * scale) / degreesToRadians;
        }

        float RealSize(const Camera& entry, float gameSize)
        {
            return (entry.sizesItself || entry.keepsFrame ? gameSize : gameSize * heightScale) * ZoomOf(entry);
        }

        float OnGetSize(UnityObject camera)
        {
            const Camera* const entry = Find(camera);
            return entry ? entry->gameSize : getSizeHook.call<float>(camera);
        }

        void OnSetSize(UnityObject camera, float size)
        {
            Camera* const entry = Find(camera);
            if (!entry)
            {
                setSizeHook.call<void>(camera, size);
                return;
            }
            entry->gameSize = size;
            entry->appliedSize = RealSize(*entry, size);
            setSizeHook.call<void>(camera, entry->appliedSize);
        }

        float OnGetFov(UnityObject camera)
        {
            const Camera* const entry = Find(camera);
            return entry ? entry->gameFov : getFovHook.call<float>(camera);
        }

        void OnSetFov(UnityObject camera, float fov)
        {
            Camera* const entry = Find(camera);
            if (!entry)
            {
                setFovHook.call<void>(camera, fov);
                return;
            }
            entry->gameFov = fov;
            entry->appliedFov = WidenedFov(*entry, fov);
            setFovHook.call<void>(camera, entry->appliedFov);
        }

        void OnSetAspect(UnityObject camera, float aspect)
        {
            if (Find(camera))
                Unity::cameras.resetAspect(camera);
            else
                setAspectHook.call<void>(camera, aspect);
        }

        void Apply(Camera& entry)
        {
            entry.appliedSize = RealSize(entry, entry.gameSize);
            entry.appliedFov = WidenedFov(entry, entry.gameFov);
            setSizeHook.call<void>(entry.camera, entry.appliedSize);
            setFovHook.call<void>(entry.camera, entry.appliedFov);
            Unity::cameras.resetAspect(entry.camera);
        }

        Size WantedFrame()
        {
            const Size screen = Resolution::Current();
            if (!screen.IsValid())
                return baseFrame;
            const float aspect = screen.Aspect();
            if (aspect >= gameAspect)
                return { static_cast<int>(std::lround(baseFrame.height * aspect)), baseFrame.height };
            return { baseFrame.width, static_cast<int>(std::lround(baseFrame.width / aspect)) };
        }

        bool IsScreenTexture(UnityObject texture)
        {
            return texture && std::find(screenTextures.begin(), screenTextures.end(), texture) != screenTextures.end();
        }

        bool IsNamedScreenTexture(UnityObject texture)
        {
            if (!texture)
                return false;
            const Il2Cpp::String* const name = Unity::objects.getName(texture, nullptr);
            return std::any_of(std::begin(screenTextureNames), std::end(screenTextureNames),
                               [&](std::string_view wanted) { return Il2Cpp::Equals(name, wanted); });
        }

        void OnSetTarget(UnityObject camera, UnityObject texture)
        {
            setTargetHook.call<void>(camera, texture);
            if (texture && !Find(camera) && (IsScreenTexture(texture) || IsNamedScreenTexture(texture)))
                trackNow = true;
        }

        bool SizesItself(UnityObject camera)
        {
            return std::any_of(selfSizingTypes.begin(), selfSizingTypes.end(),
                               [&](UnityObject type) { return Unity::HasComponent(camera, type); });
        }

        bool StillApplied(const Camera& entry)
        {
            return getSizeHook.call<float>(entry.camera) == entry.appliedSize &&
                   getFovHook.call<float>(entry.camera) == entry.appliedFov;
        }

        bool AppliedNow(const Camera& entry)
        {
            return entry.appliedSize == RealSize(entry, entry.gameSize) &&
                   entry.appliedFov == WidenedFov(entry, entry.gameFov);
        }

        void RememberDormant(const Camera& entry)
        {
            std::erase_if(dormantCameras, [&](const Camera& old) { return old.camera == entry.camera; });
            if (dormantCameras.size() >= maxDormantCameras)
                dormantCameras.erase(dormantCameras.begin());
            dormantCameras.push_back(entry);
        }

        void Track()
        {
            Il2Cpp::Array* const all = Unity::objects.findObjects(Unity::cameraType, nullptr);
            const UnityObject main = Unity::cameras.getMain(nullptr);
            std::vector<Camera> next;
            std::vector<UnityObject> added;
            screenTextures.clear();
            for (std::uintptr_t i = 0; all && i < all->length; ++i)
            {
                const UnityObject camera = all->items[i];
                const UnityObject target = Unity::cameras.getTargetTexture(camera, nullptr);
                const bool showsWorld = Unity::BelongsTo(camera, main);
                bool keepsFrame = false;
                if (!IsScreenTexture(target))
                {
                    if (IsNamedScreenTexture(target))
                        screenTextures.push_back(target);
                    else if (showsWorld)
                        keepsFrame = true;
                    else
                        continue;
                }
                if (const Camera* const known = Find(camera); known && StillApplied(*known))
                {
                    next.push_back(*known);
                    next.back().showsWorld = showsWorld;
                    next.back().keepsFrame = keepsFrame;
                    if (!AppliedNow(next.back()))
                        added.push_back(camera);
                    continue;
                }
                next.push_back({ camera, getSizeHook.call<float>(camera), getFovHook.call<float>(camera),
                                 SizesItself(camera), showsWorld, keepsFrame });
                added.push_back(camera);
            }
            for (const Camera& old : tracked)
                if (std::none_of(next.begin(), next.end(), [&](const Camera& kept) { return kept.camera == old.camera; }))
                    RememberDormant(old);
            std::erase_if(dormantCameras, [&](const Camera& old) {
                return std::any_of(next.begin(), next.end(), [&](const Camera& kept) { return kept.camera == old.camera; });
            });
            tracked = std::move(next);
            for (Camera& entry : tracked)
                if (std::find(added.begin(), added.end(), entry.camera) != added.end())
                    Apply(entry);
        }

        bool ResizeScreenTextures()
        {
            const Size wanted = WantedFrame();
            bool resized = false;
            for (const UnityObject texture : screenTextures)
            {
                if (Unity::TextureSize(texture) == wanted)
                    continue;
                Unity::textures.release(texture, nullptr);
                Unity::textures.setWidth(texture, wanted.width, nullptr);
                Unity::textures.setHeight(texture, wanted.height, nullptr);
                Unity::textures.create(texture, nullptr);
                resized = true;
            }
            if (resized)
                SPDLOG_INFO("Screen frame {}x{} on {} render textures.", wanted.width, wanted.height, screenTextures.size());
            return resized;
        }

        bool ActiveCamerasChanged()
        {
            constexpr std::uintptr_t maxActiveCameras = 64;
            static int (*getAll)(Il2Cpp::Array* cameras, MethodInfo) = nullptr;
            static Il2Cpp::Array* list = nullptr;
            static std::vector<UnityObject> previous;
            static bool resolved = false;
            if (!resolved)
            {
                resolved = true;
                const auto cameraClass = Il2Cpp::FindClass("UnityEngine", "Camera");
                if (Il2Cpp::FindMethod(getAll, cameraClass, "GetAllCameras", 1))
                {
                    list = Il2Cpp::exports.newArray(cameraClass, maxActiveCameras);
                    if (list)
                        Il2Cpp::exports.pinObject(list, false);
                }
            }
            if (!getAll || !list)
                return false;
            const int count = getAll(list, nullptr);
            const std::size_t active = static_cast<std::size_t>(std::clamp(count, 0, static_cast<int>(maxActiveCameras)));
            if (active == previous.size() && std::equal(previous.begin(), previous.end(), list->items))
                return false;
            previous.assign(list->items, list->items + active);
            return true;
        }

        void Update()
        {
            static ULONGLONG nextTrack = 0;
            static Size trackedScreen{};
            static float trackedZoom = 1.0f;
            const bool camerasChanged = ActiveCamerasChanged();
            const ULONGLONG now = GetTickCount64();
            const Size screen = Resolution::Current();
            if (now < nextTrack && screen == trackedScreen && WantedZoom() == trackedZoom && !camerasChanged && !trackNow)
                return;
            trackNow = false;
            nextTrack = now + trackIntervalMilliseconds;
            trackedScreen = screen;
            trackedZoom = WantedZoom();
            Track();
            if (ResizeScreenTextures())
                for (const Camera& entry : tracked)
                    Unity::cameras.resetAspect(entry.camera);
            const float wanted = screen.IsValid() ? (std::max)(1.0f, gameAspect / screen.Aspect()) : 1.0f;
            const float wantedZoom = WantedZoom();
            if (wanted == heightScale && wantedZoom == zoom)
                return;
            heightScale = wanted;
            zoom = wantedZoom;
            for (Camera& entry : tracked)
                Apply(entry);
            SPDLOG_INFO("Vertical view scale {:.3f}, zoom {:.3f} on {} cameras.", heightScale, zoom, tracked.size());
        }

        namespace EventPick
        {
            struct Vector2
            {
                float x, y;
            };

            SafetyHookInline pickHook;
            void* cursorField = nullptr;

            void OnPick(UnityObject eventCamera, MethodInfo method)
            {
                const Size frame = WantedFrame();
                Vector2 cursor{};
                Il2Cpp::exports.getStaticValue(cursorField, &cursor);
                Vector2 picked{ 0.5f + (cursor.x - 0.5f) * baseFrame.width / frame.width,
                                0.5f + (cursor.y - 0.5f) * baseFrame.height / frame.height };
                Il2Cpp::exports.setStaticValue(cursorField, &picked);
                pickHook.call<void>(eventCamera, method);
                Il2Cpp::exports.setStaticValue(cursorField, &cursor);
            }

            void Install()
            {
                const auto type = Il2Cpp::FindClass("", "EventScreen3DCam");
                cursorField = type ? Il2Cpp::exports.getField(type, "cursorPosition") : nullptr;
                if (!cursorField)
                {
                    SPDLOG_WARN("Event screen cursor fix is not available for this game version.");
                    return;
                }
                InstallHook(pickHook, Il2Cpp::FindMethodCode(type, "GetInteractionUnderCursor", 0), OnPick,
                            "EventScreen3DCam.GetInteractionUnderCursor");
            }
        }

        namespace RoomFit
        {
            struct Rect
            {
                float x, y, width, height;
            };

            struct Content
            {
                bool found = false;
                bool touchesEdge = false;
                bool exact = false;
                int litPercent = 100;
                float need = 1.0f;
                int width = 0;
                int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            };

            struct Sampler
            {
                UnityObject texture = nullptr;
                int width = 0;
                int height = 0;
            };

            constexpr int sampleShortSide = 60;
            constexpr int brightness = 5;
            constexpr float margin = 1.03f;
            constexpr float minFit = 0.5f;
            constexpr float stepOut = 1.15f;
            constexpr int maxSamples = 24;
            constexpr int settleSlack = 1;
            constexpr int edgeSlack = 2;
            constexpr int exactSettleSlack = 2;
            constexpr int exactEdgeSlack = 1;
            constexpr int minContentPercent = 1;
            constexpr int exactMinLine = 4;
            constexpr int exactBrightness = 0;
            constexpr int litBrightness = 20;
            constexpr int darkRoomLitPercent = 10;
            constexpr int maxValidations = 3;
            constexpr float validateStep = 1.02f;
            constexpr float validateTolerance = 0.005f;
            constexpr std::size_t screenTextureOffset = 0x38;
            constexpr ULONGLONG settleGapMilliseconds = 50;
            constexpr int giveUpFrames = 240;
            constexpr ULONGLONG followUpMilliseconds[] = { 300, 800 };

            UnityObject (*getTemporary)(int width, int height, MethodInfo) = nullptr;
            void (*releaseTemporary)(UnityObject texture, MethodInfo) = nullptr;
            void (*blit)(UnityObject source, UnityObject destination) = nullptr;
            UnityObject (*getActive)() = nullptr;
            void (*setActive)(UnityObject texture) = nullptr;
            void (*readPixels)(UnityObject texture, const Rect* area, int x, int y, MethodInfo) = nullptr;
            Il2Cpp::Array* (*getPixels)(UnityObject texture, MethodInfo) = nullptr;
            bool (*isAlive)(UnityObject object, MethodInfo) = nullptr;
            void (*setHideFlags)(UnityObject object, int flags, MethodInfo) = nullptr;
            SafetyHookInline enterRoomHook;
            SafetyHookInline sceneChangedHook;
            void* gameStateField = nullptr;
            bool cutsceneWas = false;
            SafetyHookInline fadeHook;
            std::size_t fadeIntensityOffset = 0;
            int fadeSampleFrame = -1;
            Sampler coarseSampler;
            Sampler exactSampler;
            bool available = false;
            Size measuredFor{};
            bool inRoom = false;
            bool measuring = false;
            bool applied = false;
            int samplesLeft = 0;
            int frame = 0;
            int appliedFrame = 0;
            int validationsLeft = 0;
            std::size_t followUp = 0;
            Content previous{};
            ULONGLONG enteredAt = 0;
            ULONGLONG nextMeasure = 0;
            bool autoZoomWas = true;

            void SetFit(float fit, const char* reason)
            {
                fit = std::clamp(fit, minFit, 1.0f);
                if (fit == roomFit)
                    return;
                roomFit = fit;
                SPDLOG_INFO("Room fit {:.3f} ({}).", roomFit, reason);
            }

            void Begin()
            {
                roomFit = 1.0f;
                measuring = Config::autoZoom;
                applied = false;
                samplesLeft = maxSamples;
                frame = 0;
                appliedFrame = 0;
                validationsLeft = 0;
                fadeSampleFrame = -1;
                followUp = 0;
                previous = {};
                enteredAt = GetTickCount64();
                nextMeasure = enteredAt;
            }

            void Finish()
            {
                measuring = false;
                SPDLOG_INFO("Room fit {:.3f} kept for this room ({} samples left).", roomFit, samplesLeft);
            }

            void OnEnterRoom(UnityObject room, MethodInfo method)
            {
                enterRoomHook.call<void>(room, method);
                inRoom = true;
                Begin();
                if (cutsceneWas)
                    measuring = false;
            }

            bool InCutscene()
            {
                constexpr int cutsceneState = 4;
                int state = 0;
                if (gameStateField)
                    Il2Cpp::exports.getStaticValue(gameStateField, &state);
                return state == cutsceneState;
            }

            void OnSceneChanged(int previousScene, int nextScene, MethodInfo method)
            {
                sceneChangedHook.call<void>(previousScene, nextScene, method);
                inRoom = false;
                measuring = false;
                SetFit(1.0f, "scene changed");
            }

            bool EnsureSample(Sampler& sampler, int width, int height)
            {
                constexpr int dontUnloadUnusedAsset = 32;
                if (sampler.texture && width == sampler.width && height == sampler.height && isAlive(sampler.texture, nullptr))
                    return true;
                static Il2Cpp::Class textureClass = Il2Cpp::FindClass("UnityEngine", "Texture2D");
                static void (*construct)(UnityObject, int, int, MethodInfo) = nullptr;
                if (!construct && !Il2Cpp::FindMethod(construct, textureClass, ".ctor", 2))
                    return false;
                const UnityObject created = Il2Cpp::exports.newObject(textureClass);
                if (!created)
                    return false;
                construct(created, width, height, nullptr);
                setHideFlags(created, dontUnloadUnusedAsset, nullptr);
                Il2Cpp::exports.pinObject(created, false);
                sampler = { created, width, height };
                return true;
            }

            bool ReadInto(Sampler& sampler, UnityObject source, bool exact)
            {
                const Size frame = Unity::TextureSize(source);
                if (!frame.IsValid())
                    return false;
                const bool wide = frame.width >= frame.height;
                const int width = exact ? frame.width : wide ? sampleShortSide * frame.width / frame.height : sampleShortSide;
                const int height = exact ? frame.height : wide ? sampleShortSide : sampleShortSide * frame.height / frame.width;
                if (!EnsureSample(sampler, width, height))
                    return false;
                const UnityObject small = exact ? nullptr : getTemporary(width, height, nullptr);
                if (!exact && !small)
                    return false;
                const UnityObject previous = getActive();
                if (small)
                    blit(source, small);
                setActive(small ? small : source);
                const Rect area{ 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height) };
                readPixels(sampler.texture, &area, 0, 0, nullptr);
                setActive(previous);
                if (small)
                    releaseTemporary(small, nullptr);
                return true;
            }

            Content Measure(UnityObject source, bool exact)
            {
                Content content;
                Sampler& sampler = exact ? exactSampler : coarseSampler;
                if (!ReadInto(sampler, source, exact))
                    return content;
                const int width = sampler.width;
                const int height = sampler.height;
                Il2Cpp::Array* const pixels = getPixels(sampler.texture, nullptr);
                if (!pixels || pixels->length < static_cast<std::uintptr_t>(width * height))
                    return content;
                const auto* rgba = reinterpret_cast<const std::uint8_t*>(pixels->items);
                const int bandWidth = (std::min)(width, static_cast<int>(height * gameAspect + 0.5f));
                const int bandStart = (width - bandWidth) / 2;
                const int bandEnd = bandStart + bandWidth;
                std::vector<int> columns(width), rows(height);
                for (int y = 0; y < height; ++y)
                    for (int x = bandStart; x < bandEnd; ++x)
                    {
                        const std::uint8_t* const pixel = rgba + 4 * (y * width + x);
                        if ((std::max)({ pixel[0], pixel[1], pixel[2] }) <= (exact ? exactBrightness : brightness))
                            continue;
                        ++columns[x];
                        ++rows[y];
                    }
                const int minLine = exact ? exactMinLine : 1;
                const auto first = [minLine](const std::vector<int>& counts) {
                    const auto found = std::find_if(counts.begin(), counts.end(), [minLine](int n) { return n >= minLine; });
                    return found == counts.end() ? -1 : static_cast<int>(found - counts.begin());
                };
                const auto last = [minLine](const std::vector<int>& counts) {
                    const auto found = std::find_if(counts.rbegin(), counts.rend(), [minLine](int n) { return n >= minLine; });
                    return found == counts.rend() ? -1 : static_cast<int>(counts.rend() - found) - 1;
                };
                const int x0 = first(columns), x1 = last(columns), y0 = first(rows), y1 = last(rows);
                if (x1 < 0 || y1 < 0 || (x1 - x0 + 1) * (y1 - y0 + 1) * 100 < width * height * minContentPercent)
                    return content;
                content.found = true;
                content.exact = exact;
                content.width = width;
                content.x0 = x0;
                content.y0 = y0;
                content.x1 = x1;
                content.y1 = y1;
                const bool horizontalEdge = bandWidth == width && (x0 == 0 || x1 == width - 1);
                content.touchesEdge = horizontalEdge || y0 == 0 || y1 == height - 1;
                int lit = 0;
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x)
                    {
                        const std::uint8_t* const pixel = rgba + 4 * (y * width + x);
                        if ((std::max)({ pixel[0], pixel[1], pixel[2] }) > litBrightness)
                            ++lit;
                    }
                content.litPercent = lit * 100 / ((x1 - x0 + 1) * (y1 - y0 + 1));
                const auto reach = [](int lo, int hi, int size) {
                    const float from = static_cast<float>(lo) / size;
                    const float to = static_cast<float>(hi + 1) / size;
                    return 2.0f * (std::max)(0.5f - from, to - 0.5f);
                };
                const int slack = exact ? exactEdgeSlack : edgeSlack;
                content.need = (std::max)(reach(x0 - slack, x1 + slack, width), reach(y0 - slack, y1 + slack, height)) *
                               (exact ? 1.0f : margin);
                return content;
            }

            bool SameBox(const Content& a, const Content& b)
            {
                const int slack = a.exact ? exactSettleSlack : settleSlack;
                const auto close = [slack](int p, int q) { return std::abs(p - q) <= slack; };
                return a.found && b.found && a.width == b.width && close(a.x0, b.x0) && close(a.x1, b.x1) && close(a.y0, b.y0) &&
                       close(a.y1, b.y1);
            }

            int FramesInRoom()
            {
                return frame;
            }

            void StartValidation()
            {
                validationsLeft = maxValidations;
                appliedFrame = frame;
            }

            void Validate(const Content& content)
            {
                --validationsLeft;
                const float target = content.touchesEdge ? roomFit * validateStep
                                                         : std::clamp(roomFit * content.need, minFit, 1.0f);
                if (!content.touchesEdge && std::abs(target - roomFit) <= validateTolerance * roomFit)
                {
                    Finish();
                    return;
                }
                SetFit(target, content.touchesEdge ? "validated: edge" : "validated: refit");
                appliedFrame = frame;
                if (validationsLeft <= 0 || roomFit >= 1.0f)
                    Finish();
            }

            void Judge(const Content& content, ULONGLONG now)
            {
                if (!content.found)
                    return;
                --samplesLeft;
                if (content.exact && validationsLeft > 0)
                {
                    Validate(content);
                    return;
                }
                if (!applied)
                {
                    const bool settled = SameBox(content, previous);
                    previous = content;
                    nextMeasure = now + settleGapMilliseconds;
                    if (!settled)
                        return;
                    applied = true;
                    enteredAt = now;
                    if (content.touchesEdge)
                    {
                        SetFit(roomFit * stepOut, "room larger than view");
                        if (roomFit >= 1.0f)
                            Finish();
                        else if (content.exact)
                            StartValidation();
                        return;
                    }
                    SPDLOG_INFO("Room lit {}%.", content.litPercent);
                    if (content.exact && content.litPercent < darkRoomLitPercent && !Config::zoomDarkRooms)
                    {
                        SetFit(1.0f, "dark room");
                        Finish();
                        return;
                    }
                    SetFit(std::clamp(roomFit * content.need, minFit, 1.0f), "room entered");
                    if (content.exact)
                        StartValidation();
                    else
                        nextMeasure = enteredAt + followUpMilliseconds[0];
                    return;
                }
                if (content.touchesEdge)
                {
                    SetFit(roomFit * stepOut, "edge reached");
                    if (roomFit >= 1.0f)
                        Finish();
                    nextMeasure = now + settleGapMilliseconds;
                    return;
                }
                const float wanted = std::clamp(roomFit * content.need, minFit, 1.0f);
                if (wanted > roomFit)
                    SetFit(wanted, "follow-up");
                if (++followUp >= std::size(followUpMilliseconds))
                {
                    Finish();
                    return;
                }
                nextMeasure = enteredAt + followUpMilliseconds[followUp];
            }

            bool WantsFadeSample()
            {
                if (!measuring || !Config::autoZoom || cutsceneWas || frame <= 0 || frame == fadeSampleFrame)
                    return false;
                return !applied || (validationsLeft > 0 && frame > appliedFrame);
            }

            void OnFade(UnityObject overlay, UnityObject source, UnityObject destination, MethodInfo method)
            {
                if (source && WantsFadeSample() && FieldAt<float>(overlay, fadeIntensityOffset) > 0.0f)
                {
                    const UnityObject main = Unity::cameras.getMain(nullptr);
                    if (main && Unity::objects.getGameObject(overlay, nullptr) == Unity::objects.getGameObject(main, nullptr))
                    {
                        fadeSampleFrame = frame;
                        Judge(Measure(source, true), GetTickCount64());
                    }
                }
                fadeHook.call<void>(overlay, source, destination, method);
            }

            void Watch()
            {
                if (!available)
                    return;
                if (const bool cutscene = InCutscene(); cutscene != cutsceneWas)
                {
                    cutsceneWas = cutscene;
                    if (cutscene)
                    {
                        measuring = false;
                        SetFit(1.0f, "cutscene");
                    }
                    else if (inRoom && Config::autoZoom)
                        Begin();
                }
            }

            void Update(UnityObject screen)
            {
                if (!available || !screen)
                    return;
                const Size current = Resolution::Current();
                if (current != measuredFor)
                {
                    measuredFor = current;
                    if (inRoom)
                        Begin();
                }
                if (Config::autoZoom != autoZoomWas)
                {
                    autoZoomWas = Config::autoZoom;
                    if (!autoZoomWas)
                        roomFit = 1.0f;
                    else if (inRoom)
                        Begin();
                }
                if (!measuring || !Config::autoZoom || cutsceneWas)
                    return;
                const ULONGLONG now = GetTickCount64();
                ++frame;
                if (!applied && frame >= giveUpFrames)
                {
                    Finish();
                    return;
                }
                if (validationsLeft > 0)
                {
                    if (frame - (std::max)(fadeSampleFrame, appliedFrame) > 2)
                        Finish();
                    return;
                }
                if (!applied && fadeSampleFrame >= 0 && frame - fadeSampleFrame <= 1)
                    return;
                if (now < nextMeasure)
                    return;
                if (samplesLeft <= 0)
                {
                    Finish();
                    return;
                }
                nextMeasure = now + settleGapMilliseconds;
                Judge(Measure(screen, false), now);
            }

            void InstallFadeSampling()
            {
                const auto overlay = Il2Cpp::FindClass("UnityStandardAssets.ImageEffects", "ScreenOverlay");
                void* const intensity = overlay ? Il2Cpp::exports.getField(overlay, "intensity") : nullptr;
                if (!intensity)
                    return;
                fadeIntensityOffset = Il2Cpp::exports.getFieldOffset(intensity);
                InstallHook(fadeHook, Il2Cpp::FindMethodCode(overlay, "OnRenderImage", 2), OnFade,
                            "ScreenOverlay.OnRenderImage");
            }

            void Install()
            {
                using Il2Cpp::FindClass;
                using Il2Cpp::FindMethod;
                const auto renderTexture = FindClass("UnityEngine", "RenderTexture");
                const auto texture2D = FindClass("UnityEngine", "Texture2D");
                const auto room = FindClass("", "Room");
                available = FindMethod(getTemporary, renderTexture, "GetTemporary", 2) &&
                            FindMethod(releaseTemporary, renderTexture, "ReleaseTemporary", 1) &&
                            Il2Cpp::FindInternalCall(blit, "UnityEngine.Graphics::Blit2") &&
                            Il2Cpp::FindInternalCall(getActive, "UnityEngine.RenderTexture::GetActive") &&
                            Il2Cpp::FindInternalCall(setActive, "UnityEngine.RenderTexture::SetActive") &&
                            FindMethod(readPixels, texture2D, "ReadPixels", 3) &&
                            FindMethod(getPixels, texture2D, "GetPixels32", 0) &&
                            FindMethod(isAlive, FindClass("UnityEngine", "Object"), "op_Implicit", 1) &&
                            FindMethod(setHideFlags, FindClass("UnityEngine", "Object"), "set_hideFlags", 1) &&
                            InstallHook(enterRoomHook, Il2Cpp::FindMethodCode(room, "EnterRoom", 0),
                                        OnEnterRoom, "Room.EnterRoom") &&
                            InstallHook(sceneChangedHook,
                                        Il2Cpp::FindMethodCode(FindClass("UnityEngine.SceneManagement", "SceneManager"),
                                                               "Internal_ActiveSceneChanged", 2),
                                        OnSceneChanged, "SceneManager.Internal_ActiveSceneChanged");
                if (!available)
                {
                    SPDLOG_WARN("AutoZoom is not available for this game version.");
                    return;
                }
                InstallFadeSampling();
                if (const auto playerState = FindClass("", "PlayerState"))
                    gameStateField = Il2Cpp::exports.getField(playerState, "gameState");
                if (!gameStateField)
                    SPDLOG_WARN("Cutscene detection is not available for this game version.");
            }
        }

        void OnScreenQuadUpdate(UnityObject scaler, MethodInfo method)
        {
            screenQuadHook.call<void>(scaler, method);
            RoomFit::Update(FieldAt<UnityObject>(scaler, RoomFit::screenTextureOffset));
            const UnityObject quad = FieldAt<UnityObject>(scaler, screenQuadOffset);
            const Size screen = Resolution::Current();
            if (!quad || !screen.IsValid())
                return;
            const Unity::Vector3 scale{ screen.width * quadUnitsPerPixel, screen.height * quadUnitsPerPixel, 1.0f };
            Unity::objects.setLocalScale(quad, &scale, nullptr);
        }

        bool Install()
        {
            for (const char* name : selfSizingCameras)
                if (const UnityObject type = Il2Cpp::TypeOf(Il2Cpp::FindClass("", name)))
                    selfSizingTypes.push_back(type);
            if (selfSizingTypes.empty())
                return false;
            const auto icall = Il2Cpp::FindInternalCallAddress;
            return InstallHook(getSizeHook, icall("UnityEngine.Camera::get_orthographicSize"), OnGetSize,
                               "Camera.get_orthographicSize") &&
                   InstallHook(setSizeHook, icall("UnityEngine.Camera::set_orthographicSize"), OnSetSize,
                               "Camera.set_orthographicSize") &&
                   InstallHook(getFovHook, icall("UnityEngine.Camera::get_fieldOfView"), OnGetFov,
                               "Camera.get_fieldOfView") &&
                   InstallHook(setFovHook, icall("UnityEngine.Camera::set_fieldOfView"), OnSetFov,
                               "Camera.set_fieldOfView") &&
                   InstallHook(setAspectHook, icall("UnityEngine.Camera::set_aspect"), OnSetAspect, "Camera.set_aspect") &&
                   InstallHook(screenQuadHook, Il2Cpp::FindMethodCode(Il2Cpp::FindClass("", "ScalePPCamera"), "Update", 0),
                               OnScreenQuadUpdate, "ScalePPCamera.Update") &&
                   (InstallHook(setTargetHook, icall("UnityEngine.Camera::set_targetTexture"), OnSetTarget,
                                "Camera.set_targetTexture"),
                    EventPick::Install(), RoomFit::Install(), true);
        }
    }
}

namespace Frame
{
    namespace
    {
        SafetyHookInline beforeCanvasesHook;

        void ToggleZoomOnKey()
        {
            constexpr int toggleKey = VK_F9;
            static bool wasDown = false;
            const bool down = (GetAsyncKeyState(toggleKey) & 0x8000) != 0;
            if (down && !wasDown && GetForegroundWindow() == Window::Find())
                Config::ToggleAutoZoom();
            wasDown = down;
        }

        void OnBeforeCanvases(MethodInfo method)
        {
            Resolution::ReapplyIfChanged();
            ToggleZoomOnKey();
            if (Config::enabled)
            {
                View::RoomFit::Watch();
                View::Update();
            }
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

namespace Intro
{
    namespace
    {
        struct Screen
        {
            const char* type;
            const char* trigger;
            SafetyHookInline hook;
            void (*skip)(UnityObject screen, MethodInfo) = nullptr;
            UnityObject skipped = nullptr;
        };

        Screen cards{ "OpeningCards", "Update" };

        void OnCards(UnityObject instance, MethodInfo method)
        {
            cards.hook.call<void>(instance, method);
            if (instance == cards.skipped)
                return;
            cards.skipped = instance;
            SPDLOG_INFO("Skipping {}.", cards.type);
            cards.skip(instance, nullptr);
        }

        void Install()
        {
            const auto type = Il2Cpp::FindClass("", cards.type);
            if (!Il2Cpp::FindMethod(cards.skip, type, "Skip", 0))
            {
                SPDLOG_WARN("{} cannot be skipped in this game version.", cards.type);
                return;
            }
            InstallHook(cards.hook, Il2Cpp::FindMethodCode(type, cards.trigger, 0), OnCards, cards.type);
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
            if (!Unity::ResolveScreen() || !Resolution::Install())
                return false;
            if (Config::enabled && (!Unity::ResolveObjects() || !View::Install()))
                return false;
            if (Config::skipIntro)
                Intro::Install();
            return Frame::Install();
        }

        UnityObject OnRuntimeInvoke(MethodInfo method, UnityObject object, void** arguments, UnityObject* exception)
        {
            std::call_once(firstInvoke, [] {
                if (!InstallRequiredHooks())
                    ReportFailure("SIGNALIS_ARFix: unsupported game version. See SIGNALIS_ARFix.log.");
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
            ReportFailure("SIGNALIS_ARFix: GameAssembly.dll is not usable. The fix is not active.");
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
