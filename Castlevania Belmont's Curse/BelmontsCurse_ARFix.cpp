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
#include <string_view>
#include <unordered_map>
#include <utility>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr const wchar_t* gameExecutables[]{ L"Castlevania Belmont's Curse.exe",
                                                L"Castlevania Belmont's Curse Demo.exe" };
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

    void ReserveHookMemoryNear(HMODULE module)
    {
        constexpr std::size_t reservedSize = 0x10000;
        auto* const address = reinterpret_cast<std::uint8_t*>(module);
        if (!module || !safetyhook::Allocator::global()->allocate_near({ address }, reservedSize))
            SPDLOG_WARN("No free memory near the game code.");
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
            Class (*getObjectClass)(const void* object);
            int (*getStringLength)(const void* string);
            const wchar_t* (*getStringCharacters)(const void* string);
            const void* (*getClassType)(Class type);
            UnityObject (*getTypeObject)(const void* type);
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
                   LoadExport(exports.getStringCharacters, "il2cpp_string_chars") &&
                   LoadExport(exports.getClassType, "il2cpp_class_get_type") &&
                   LoadExport(exports.getTypeObject, "il2cpp_type_get_object");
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

        UnityObject TypeOf(Class type)
        {
            return exports.getTypeObject(exports.getClassType(type));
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
            void (*setFullScreenMode)(FullScreenMode mode);
            void (*setResolution)(int width, int height, FullScreenMode mode, const RefreshRate* refreshRate);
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

        struct TransformCalls
        {
            UnityObject (*getTransform)(UnityObject component);
            int (*getChildCount)(UnityObject transform);
            UnityObject (*getChild)(UnityObject transform, int index);
            void (*getAnchorMin)(UnityObject transform, Vector2* anchor);
            void (*getAnchorMax)(UnityObject transform, Vector2* anchor);
            void (*setAnchorMin)(UnityObject transform, const Vector2* anchor);
            void (*setAnchorMax)(UnityObject transform, const Vector2* anchor);
            void (*setAnchoredPosition)(UnityObject transform, const Vector2* position);
            void (*setSizeDelta)(UnityObject transform, const Vector2* size);
            void (*setLocalScale)(UnityObject transform, const Vector3* scale);
        };
        TransformCalls transforms{};

        struct CameraCalls
        {
            UnityObject (*getGameObject)(UnityObject component);
            UnityObject (*getComponent)(UnityObject gameObject, UnityObject type);
            void (*setOrthographicSize)(UnityObject camera, float size);
        };
        CameraCalls cameras{};

        const void* (*getName)(UnityObject object) = nullptr;

        bool ResolveScreenCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(screen.getWidth, "UnityEngine.Screen::get_width") &&
                   FindInternalCall(screen.getHeight, "UnityEngine.Screen::get_height") &&
                   FindInternalCall(screen.getFullScreenMode, "UnityEngine.Screen::get_fullScreenMode") &&
                   FindInternalCall(screen.setFullScreenMode, "UnityEngine.Screen::set_fullScreenMode") &&
                   FindInternalCall(screen.setResolution, "UnityEngine.Screen::SetResolution_Injected");
        }

        bool ResolveTransformCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(transforms.getTransform, "UnityEngine.Component::get_transform") &&
                   FindInternalCall(transforms.getChildCount, "UnityEngine.Transform::get_childCount") &&
                   FindInternalCall(transforms.getChild, "UnityEngine.Transform::GetChild") &&
                   FindInternalCall(transforms.getAnchorMin, "UnityEngine.RectTransform::get_anchorMin_Injected") &&
                   FindInternalCall(transforms.getAnchorMax, "UnityEngine.RectTransform::get_anchorMax_Injected") &&
                   FindInternalCall(transforms.setAnchorMin, "UnityEngine.RectTransform::set_anchorMin_Injected") &&
                   FindInternalCall(transforms.setAnchorMax, "UnityEngine.RectTransform::set_anchorMax_Injected") &&
                   FindInternalCall(transforms.setAnchoredPosition,
                                    "UnityEngine.RectTransform::set_anchoredPosition_Injected") &&
                   FindInternalCall(transforms.setSizeDelta, "UnityEngine.RectTransform::set_sizeDelta_Injected") &&
                   FindInternalCall(transforms.setLocalScale, "UnityEngine.Transform::set_localScale_Injected");
        }

        bool ResolveCameraCalls()
        {
            using Il2Cpp::FindInternalCall;
            return FindInternalCall(cameras.getGameObject, "UnityEngine.Component::get_gameObject") &&
                   FindInternalCall(cameras.getComponent, "UnityEngine.GameObject::GetComponent") &&
                   FindInternalCall(cameras.setOrthographicSize, "UnityEngine.Camera::set_orthographicSize");
        }

        bool ResolveCalls()
        {
            return ResolveScreenCalls() && ResolveTransformCalls() && ResolveCameraCalls() &&
                   Il2Cpp::FindInternalCall(getName, "UnityEngine.Object::GetName");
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
        std::atomic<bool> centerHud = true;
        std::atomic<bool> skipIntro = true;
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

        bool CenterHud()
        {
            return centerHud.load();
        }

        bool SkipIntro()
        {
            return skipIntro.load();
        }

        bool IsEnabled()
        {
            return ReadBool(iniPath, L"AspectRatio", L"Enabled", true);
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
            centerHud = ReadBool(ini, L"HUD", L"CenterOnUltrawide", true);
            skipIntro = ReadBool(ini, L"Intro", L"Skip", true);
            const Size size = ReadCustomResolution(ini).value_or(Size{});
            packedResolution = static_cast<std::uint32_t>(size.width) |
                               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(size.height)) << 32);
            SPDLOG_INFO("Resolution={}x{} (0 = screen), FOV Multiplier={:.3f}, Hide cutscene bars={}, Center HUD={}, "
                        "Skip intro={}.",
                        size.width, size.height, FovMultiplier(), HideCutsceneBars(), CenterHud(), SkipIntro());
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
        SafetyHookInline setFullScreenModeHook;

        Size Current()
        {
            return { Unity::screen.getWidth(), Unity::screen.getHeight() };
        }

        void OnSetResolution(int width, int height, Unity::FullScreenMode mode,
                             const Unity::RefreshRate* refreshRate)
        {
            const Size wanted = Window::WantedSize(Window::Find());
            if (!wanted.IsValid())
            {
                setResolutionHook.call<void>(width, height, mode, refreshRate);
                return;
            }
            const auto wantedMode = Config::CustomResolution() ? Unity::FullScreenMode::Windowed
                                                             : Unity::FullScreenMode::FullScreenWindow;
            constexpr Unity::RefreshRate defaultRefreshRate{ 0, 1 };
            SPDLOG_INFO("Resolution request {}x{} (mode {}) -> {}x{} (mode {}).", width, height,
                        static_cast<int>(mode), wanted.width, wanted.height, static_cast<int>(wantedMode));
            setResolutionHook.call<void>(wanted.width, wanted.height, wantedMode, &defaultRefreshRate);
        }

        void Reapply()
        {
            const Size current = Current();
            constexpr Unity::RefreshRate defaultRefreshRate{ 0, 1 };
            OnSetResolution(current.width, current.height, Unity::screen.getFullScreenMode(), &defaultRefreshRate);
        }

        void OnSetFullScreenMode(Unity::FullScreenMode)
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
                   InstallHook(setFullScreenModeHook, reinterpret_cast<void*>(Unity::screen.setFullScreenMode),
                               OnSetFullScreenMode, "Screen.set_fullScreenMode");
        }
    }
}

namespace View
{
    namespace
    {
        struct CameraState
        {
            float fieldOfView;
            float orthographicSize;
            float unusedLens[8];
            Unity::Vector2 sensorSize;
            float unusedPose[7];
            Unity::Vector3 position;
            float unusedOrientation[8];
            Unity::Vector3 positionCorrection;
        };

        enum class SizeType : int
        {
            Horizontal = 0,
            Vertical = 1
        };

        struct ScreenSizeFields
        {
            std::size_t type;
            std::size_t width;
            std::size_t height;
        };

        ScreenSizeFields fields{};
        SafetyHookInline pullStateHook;
        SafetyHookInline screenHeightHook;
        SafetyHookInline mainMenuHook;
        bool isMainMenu = false;

        float FitWidthScale()
        {
            const Size screen = Resolution::Current();
            return screen.IsValid() ? (std::max)(1.0f, gameAspect / screen.Aspect()) : 1.0f;
        }

        float HeightScale()
        {
            return isMainMenu ? 1.0f : FitWidthScale() * Config::FovMultiplier();
        }

        float ScaleFieldOfView(float degrees, float scale)
        {
            constexpr float radiansPerDegree = std::numbers::pi_v<float> / 180.0f;
            return 2.0f * std::atan(std::tan(degrees * radiansPerDegree / 2.0f) * scale) / radiansPerDegree;
        }

        float HalfHeight(const CameraState& state)
        {
            constexpr float radiansPerDegree = std::numbers::pi_v<float> / 180.0f;
            const float distance = std::abs(state.position.z + state.positionCorrection.z);
            return distance * std::tan(state.fieldOfView * radiansPerDegree / 2.0f);
        }

        CameraState* OnPullState(CameraState* state, UnityObject camera, const Unity::Vector3* worldUp, void* lens, MethodInfo method)
        {
            CameraState* const result = pullStateHook.unsafe_call<CameraState*>(state, camera, worldUp, lens, method);
            if (const float scale = HeightScale(); scale != 1.0f)
            {
                state->fieldOfView = ScaleFieldOfView(state->fieldOfView, scale);
                state->orthographicSize *= scale;
            }
            return result;
        }

        void OnMainMenu(UnityObject menu, MethodInfo method)
        {
            isMainMenu = true;
            mainMenuHook.unsafe_call<void>(menu, method);
        }

        float OnScreenHeight(UnityObject screenSize, MethodInfo)
        {
            isMainMenu = false;
            const bool isHorizontal = FieldAt<SizeType>(screenSize, fields.type) == SizeType::Horizontal;
            const float height = isHorizontal ? FieldAt<float>(screenSize, fields.width) / gameAspect
                                              : FieldAt<float>(screenSize, fields.height);
            return height * HeightScale();
        }

        bool FindFields(Il2Cpp::Class type)
        {
            const auto sizeType = Il2Cpp::FindFieldOffset(type, "screenSizeType");
            const auto width = Il2Cpp::FindFieldOffset(type, "horizontalScreenUnits");
            const auto height = Il2Cpp::FindFieldOffset(type, "verticalScreenUnits");
            if (!sizeType || !width || !height)
            {
                SPDLOG_ERROR("CameraScreenSize fields not found.");
                return false;
            }
            fields = { *sizeType, *width, *height };
            return true;
        }

        bool CameraStateLayoutMatches()
        {
            constexpr std::size_t objectHeaderSize = 2 * sizeof(void*);
            const auto state = Il2Cpp::FindClass("Cinemachine", "CameraState");
            const auto lens = Il2Cpp::FindClass("Cinemachine", "LensSettings");
            const auto isAt = [](Il2Cpp::Class type, const char* field, std::size_t offset) {
                return Il2Cpp::FindFieldOffset(type, field) == objectHeaderSize + offset;
            };
            const bool matches = isAt(state, "Lens", 0) &&
                                 isAt(lens, "FieldOfView", offsetof(CameraState, fieldOfView)) &&
                                 isAt(lens, "OrthographicSize", offsetof(CameraState, orthographicSize)) &&
                                 isAt(lens, "m_SensorSize", offsetof(CameraState, sensorSize)) &&
                                 isAt(state, "RawPosition", offsetof(CameraState, position)) &&
                                 isAt(state, "PositionCorrection", offsetof(CameraState, positionCorrection));
            if (!matches)
                SPDLOG_ERROR("Cinemachine camera state layout is different.");
            return matches;
        }

        bool Install()
        {
            const auto virtualCamera = Il2Cpp::FindClass("Cinemachine", "CinemachineVirtualCameraBase");
            const auto screenSize = Il2Cpp::FindClass("", "CameraScreenSize");
            const auto mainMenu = Il2Cpp::FindClass("", "MainMenu");
            return CameraStateLayoutMatches() && FindFields(screenSize) &&
                   InstallHook(mainMenuHook, Il2Cpp::FindMethodCode(mainMenu, "OnEnable", 0), OnMainMenu,
                               "MainMenu.OnEnable") &&
                   InstallHook(screenHeightHook, Il2Cpp::FindMethodCode(screenSize, "GetCameraScreenHeight", 0),
                               OnScreenHeight, "CameraScreenSize.GetCameraScreenHeight") &&
                   InstallHook(pullStateHook, Il2Cpp::FindMethodCode(virtualCamera, "PullStateFromVirtualCamera", 2),
                               OnPullState, "CinemachineVirtualCameraBase.PullStateFromVirtualCamera");
        }
    }
}

namespace RoomBounds
{
    namespace
    {
        using View::CameraState;

        struct Bounds
        {
            Unity::Vector3 center;
            Unity::Vector3 extents;

            bool operator==(const Bounds& other) const
            {
                return center.x == other.center.x && center.y == other.center.y && extents.x == other.extents.x &&
                       extents.y == other.extents.y;
            }
        };

        struct Placement
        {
            Bounds room{};
            Unity::Vector2 shift{};
            Unity::Vector2 leftover{};
        };

        template <int index>
        struct Confiner
        {
            static inline SafetyHookInline hook;
            static inline std::size_t shapeField = 0;
        };

        void (*getColliderBounds)(UnityObject collider, Bounds* bounds) = nullptr;
        std::size_t nativeObjectField = 0;
        std::unordered_map<UnityObject, Placement> placements;

        float ShiftIntoRoom(float position, float viewExtent, float stockExtent, float roomCenter, float roomExtent)
        {
            const float freedom = (std::max)(0.0f, roomExtent - viewExtent);
            const float slack = (std::max)(0.0f, viewExtent - stockExtent);
            const float inside = std::clamp(position, roomCenter - freedom, roomCenter + freedom);
            return std::clamp(inside - position, -slack, slack);
        }

        Unity::Vector2 WantedShift(const CameraState& state, const Bounds& room, float stockHalfHeight,
                                   float viewHalfHeight)
        {
            const float x = state.position.x + state.positionCorrection.x;
            const float y = state.position.y + state.positionCorrection.y;
            return { ShiftIntoRoom(x, viewHalfHeight * Resolution::Current().Aspect(), stockHalfHeight * gameAspect,
                                   room.center.x, room.extents.x),
                     ShiftIntoRoom(y, viewHalfHeight, stockHalfHeight, room.center.y, room.extents.y) };
        }

        Unity::Vector2 BlendedShift(UnityObject confiner, const Bounds& room, Unity::Vector2 wanted, float deltaTime)
        {
            constexpr float blendSeconds = 0.25f;
            const bool isNew = !placements.contains(confiner);
            Placement& placement = placements[confiner];
            if (isNew || deltaTime < 0.0f)
                placement.leftover = {};
            else if (!(placement.room == room))
                placement.leftover = { placement.shift.x - wanted.x, placement.shift.y - wanted.y };
            const float decay = std::exp(-(std::max)(0.0f, deltaTime) / blendSeconds);
            placement.leftover = { placement.leftover.x * decay, placement.leftover.y * decay };
            placement.shift = { wanted.x + placement.leftover.x, wanted.y + placement.leftover.y };
            placement.room = room;
            return placement.shift;
        }

        template <int index>
        void OnStage(UnityObject confiner, UnityObject camera, int stage, CameraState* state, float deltaTime,
                     MethodInfo method)
        {
            constexpr int bodyStage = 0;
            using Target = Confiner<index>;
            const auto callOriginal = [&] {
                Target::hook.template unsafe_call<void>(confiner, camera, stage, state, deltaTime, method);
            };
            const UnityObject shape = FieldAt<UnityObject>(confiner, Target::shapeField);
            const float scale = View::HeightScale();
            if (stage != bodyStage || !shape || (scale == 1.0f && Resolution::Current().Aspect() <= gameAspect))
                return callOriginal();

            const float viewFieldOfView = state->fieldOfView;
            const Unity::Vector2 viewSensorSize = state->sensorSize;
            state->fieldOfView = View::ScaleFieldOfView(viewFieldOfView, 1.0f / scale);
            state->sensorSize = { gameAspect, 1.0f };
            const float stockHalfHeight = View::HalfHeight(*state);
            callOriginal();
            state->fieldOfView = viewFieldOfView;
            state->sensorSize = viewSensorSize;

            if (!FieldAt<void*>(shape, nativeObjectField))
                return;
            Bounds room{};
            getColliderBounds(shape, &room);
            if (room.extents.x <= 0.0f || room.extents.y <= 0.0f)
                return;
            const Unity::Vector2 wanted = WantedShift(*state, room, stockHalfHeight, stockHalfHeight * scale);
            const Unity::Vector2 shift = BlendedShift(confiner, room, wanted, deltaTime);
            state->positionCorrection.x += shift.x;
            state->positionCorrection.y += shift.y;
        }

        template <int index>
        bool InstallFor(const char* space, const char* name, const char* shapeFieldName)
        {
            const auto type = Il2Cpp::FindClass(space, name);
            const auto shape = Il2Cpp::FindFieldOffset(type, shapeFieldName);
            if (!shape)
            {
                SPDLOG_ERROR("{} fields not found.", name);
                return false;
            }
            Confiner<index>::shapeField = *shape;
            return InstallHook(Confiner<index>::hook, Il2Cpp::FindMethodCode(type, "PostPipelineStageCallback", 4),
                               OnStage<index>, name);
        }

        bool Install()
        {
            if (!Il2Cpp::FindInternalCall(getColliderBounds, "UnityEngine.Collider2D::get_bounds_Injected"))
            {
                SPDLOG_ERROR("Collider2D.bounds not found.");
                return false;
            }
            const auto nativeObject =
                Il2Cpp::FindFieldOffset(Il2Cpp::FindClass("UnityEngine", "Object"), "m_CachedPtr");
            if (!nativeObject)
            {
                SPDLOG_ERROR("Object.m_CachedPtr not found.");
                return false;
            }
            nativeObjectField = *nativeObject;
            return InstallFor<0>("MotherBase.CameraConfiner", "CinemachineConfiner2DSimplified", "boundingShape2D") &&
                   InstallFor<1>("Cinemachine", "CinemachineConfiner2D", "m_BoundingShape2D");
        }
    }
}

namespace Intro
{
    namespace
    {
        struct ObjectArray
        {
            void* header[3];
            std::uintptr_t length;
            UnityObject items[1];
        };

        struct ObjectList
        {
            void* header[2];
            ObjectArray* items;
            int size;
        };

        using OnElementOver = void (*)(UnityObject manager, UnityObject element, MethodInfo method);

        SafetyHookInline startHook;
        OnElementOver finishElement = nullptr;
        bool (*isLoadingState)(MethodInfo method) = nullptr;
        UnityObject waitingManager = nullptr;
        std::size_t elementsField = 0;
        std::size_t indexField = 0;
        Il2Cpp::Class fadesClass = nullptr;
        Il2Cpp::Class animationClass = nullptr;

        UnityObject CurrentElement(UnityObject manager)
        {
            const auto* const elements = FieldAt<ObjectList*>(manager, elementsField);
            const int index = FieldAt<int>(manager, indexField);
            return elements && index >= 0 && index < elements->size ? elements->items->items[index] : nullptr;
        }

        void OnStart(UnityObject manager, MethodInfo method)
        {
            const UnityObject element = CurrentElement(manager);
            const bool isLogo =
                Il2Cpp::IsInstanceOf(element, fadesClass) || Il2Cpp::IsInstanceOf(element, animationClass);
            if (isLogo && Config::SkipIntro())
                waitingManager = manager;
            else
                startHook.unsafe_call<void>(manager, method);
        }

        void SkipWhenLoaded()
        {
            if (!waitingManager || isLoadingState(nullptr))
                return;
            const UnityObject manager = std::exchange(waitingManager, nullptr);
            finishElement(manager, CurrentElement(manager), nullptr);
        }

        bool Install()
        {
            const auto manager = Il2Cpp::FindClass("", "SplashScreenManager");
            const auto elements = Il2Cpp::FindFieldOffset(manager, "splashScreenElements");
            const auto index = Il2Cpp::FindFieldOffset(manager, "_currentSplashScreensCounter");
            finishElement = reinterpret_cast<OnElementOver>(Il2Cpp::FindMethodCode(manager, "OnSplashScreenOver", 1));
            const auto flow = Il2Cpp::FindClass("MotherBase.ApplicationFlowManager", "ApplicationFlowManager");
            isLoadingState =
                reinterpret_cast<decltype(isLoadingState)>(Il2Cpp::FindMethodCode(flow, "get_IsLoading", 0));
            fadesClass = Il2Cpp::FindClass("", "SplashScreenElementFades");
            animationClass = Il2Cpp::FindClass("", "SplashScreenElementAnimation");
            if (!elements || !index || !finishElement || !isLoadingState || !fadesClass || !animationClass)
            {
                SPDLOG_ERROR("SplashScreenManager not found.");
                return false;
            }
            elementsField = *elements;
            indexField = *index;
            return InstallHook(startHook, Il2Cpp::FindMethodCode(manager, "StartSplashScreen", 0), OnStart,
                               "SplashScreenManager.StartSplashScreen");
        }
    }
}

namespace UiLayout
{
    namespace
    {
        enum class ScreenMatchMode : int
        {
            Expand = 1
        };

        struct Placement
        {
            float sideMargin = 0.0f;
            float hudMargin = 0.0f;
            float menuScale = 1.0f;
            bool hideBars = false;

            bool operator==(const Placement&) const = default;
        };

        constexpr std::wstring_view hudCanvasName = L"HUD_Canvas";
        constexpr std::wstring_view hudShadowName = L"Shadow";
        constexpr std::wstring_view titleCanvasName = L"StartMenuView";
        constexpr std::wstring_view titleSettingsName = L"SettingsView";
        constexpr std::wstring_view titleSettingsTabsName = L"TabsLayout_Settings";
        constexpr std::wstring_view titleSavesName = L"LoadSaveView";
        constexpr std::wstring_view titleSavesFooterName = L"Footnote_LoadSaveView";
        constexpr std::wstring_view menuCanvasName = L"GameMenu";
        constexpr std::wstring_view menuPageNames[]{ L"GameMenuView", L"FastTravelView" };
        constexpr std::wstring_view menuCameraName = L"WorldSpaceUICamera";
        constexpr std::wstring_view cutsceneBarsCanvasName = L"LetterBoxing";
        constexpr Unity::Vector2 center{ 0.5f, 0.5f };
        constexpr Unity::Vector2 layoutSize{ 3840.0f, 2160.0f };

        SafetyHookInline scaleHook;
        SafetyHookInline enableHook;
        std::size_t matchModeField = 0;
        Il2Cpp::Class rectTransformClass = nullptr;
        Il2Cpp::Class cameraClass = nullptr;
        std::unordered_map<UnityObject, Placement> placements;

        float SideMargin()
        {
            const Size screen = Resolution::Current();
            return screen.IsValid() ? (std::max)(0.0f, (1.0f - gameAspect / screen.Aspect()) / 2.0f) : 0.0f;
        }

        void SetScale(UnityObject transform, float scale)
        {
            const Unity::Vector3 localScale{ scale, scale, 1.0f };
            Unity::transforms.setLocalScale(transform, &localScale);
        }

        void SetVisible(UnityObject transform, bool visible)
        {
            SetScale(transform, visible ? 1.0f : 0.0f);
        }

        void SetLayoutFrame(UnityObject transform)
        {
            constexpr Unity::Vector2 middle{ 0.0f, 0.0f };
            Unity::transforms.setAnchorMin(transform, &center);
            Unity::transforms.setAnchorMax(transform, &center);
            Unity::transforms.setSizeDelta(transform, &layoutSize);
            Unity::transforms.setAnchoredPosition(transform, &middle);
        }

        void ForEachChild(UnityObject component, const std::function<void(UnityObject)>& action)
        {
            const UnityObject parent = Unity::transforms.getTransform(component);
            const int children = Unity::transforms.getChildCount(parent);
            for (int i = 0; i < children; ++i)
                action(Unity::transforms.getChild(parent, i));
        }

        void FitMenuCamera(UnityObject transform, float scale)
        {
            constexpr float menuHalfHeight = 1080.0f;
            if (Il2Cpp::Text(Unity::getName(transform)) != menuCameraName)
                return;
            const UnityObject gameObject = Unity::cameras.getGameObject(transform);
            if (const UnityObject camera = Unity::cameras.getComponent(gameObject, Il2Cpp::TypeOf(cameraClass)))
                Unity::cameras.setOrthographicSize(camera, menuHalfHeight * scale);
        }

        void MoveHudPart(UnityObject transform, float margin)
        {
            if (!Il2Cpp::IsInstanceOf(transform, rectTransformClass))
                return;
            Unity::Vector2 anchorMin{};
            Unity::Vector2 anchorMax{};
            Unity::transforms.getAnchorMin(transform, &anchorMin);
            Unity::transforms.getAnchorMax(transform, &anchorMax);
            if (anchorMin.x != anchorMax.x || anchorMin.x == center.x)
                return;
            anchorMin.x = anchorMax.x = anchorMin.x < center.x ? margin : 1.0f - margin;
            Unity::transforms.setAnchorMin(transform, &anchorMin);
            Unity::transforms.setAnchorMax(transform, &anchorMax);
            ForEachChild(transform, [margin](UnityObject child) {
                if (Il2Cpp::Text(Unity::getName(child)) == hudShadowName)
                    SetVisible(child, margin == 0.0f);
            });
        }

        void SetSideMargins(UnityObject transform, float margin)
        {
            const Unity::Vector2 anchorMin{ margin, 0.0f };
            const Unity::Vector2 anchorMax{ 1.0f - margin, 1.0f };
            Unity::transforms.setAnchorMin(transform, &anchorMin);
            Unity::transforms.setAnchorMax(transform, &anchorMax);
        }

        void CenterMenuPage(UnityObject transform, float margin)
        {
            if (std::ranges::contains(menuPageNames, Il2Cpp::Text(Unity::getName(transform))))
                SetSideMargins(transform, margin);
        }

        void CenterTitleSettings(UnityObject transform, float margin)
        {
            if (Il2Cpp::Text(Unity::getName(transform)) != titleSettingsName)
                return;
            ForEachChild(transform, [margin](UnityObject child) {
                if (Il2Cpp::Text(Unity::getName(child)) == titleSettingsTabsName)
                    SetSideMargins(child, margin);
            });
        }

        void AlignTitleSaves(UnityObject transform, float sceneScale)
        {
            if (Il2Cpp::Text(Unity::getName(transform)) != titleSavesName)
                return;
            SetLayoutFrame(transform);
            SetScale(transform, sceneScale);
            ForEachChild(transform, [sceneScale](UnityObject child) {
                if (Il2Cpp::Text(Unity::getName(child)) == titleSavesFooterName)
                    SetScale(child, 1.0f / sceneScale);
            });
        }

        void PlaceIfChanged(UnityObject scaler)
        {
            const float sideMargin = SideMargin();
            const Placement wanted{ sideMargin, Config::CenterHud() ? sideMargin : 0.0f, View::FitWidthScale(), Config::HideCutsceneBars() };
            const auto placed = placements.find(scaler);
            if (placed != placements.end() && placed->second == wanted)
                return;
            placements[scaler] = wanted;
            const std::wstring_view name = Il2Cpp::Text(Unity::getName(scaler));
            if (name == hudCanvasName)
                ForEachChild(scaler, [&](UnityObject child) { MoveHudPart(child, wanted.hudMargin); });
            else if (name == titleCanvasName)
                ForEachChild(scaler, [&](UnityObject child) {
                    CenterTitleSettings(child, wanted.sideMargin);
                    AlignTitleSaves(child, wanted.menuScale);
                });
            else if (name == menuCanvasName)
                ForEachChild(scaler, [&](UnityObject child) {
                    FitMenuCamera(child, wanted.menuScale);
                    CenterMenuPage(child, wanted.sideMargin);
                });
            else if (name == cutsceneBarsCanvasName)
                ForEachChild(scaler, [&](UnityObject child) { SetVisible(child, !wanted.hideBars); });
        }

        void OnScale(UnityObject scaler, MethodInfo method)
        {
            Resolution::ReapplyIfChanged();
            Intro::SkipWhenLoaded();
            FieldAt<ScreenMatchMode>(scaler, matchModeField) = ScreenMatchMode::Expand;
            scaleHook.unsafe_call<void>(scaler, method);
            PlaceIfChanged(scaler);
        }

        void OnEnable(UnityObject scaler, MethodInfo method)
        {
            placements.erase(scaler);
            enableHook.unsafe_call<void>(scaler, method);
        }

        bool Install()
        {
            const auto scaler = Il2Cpp::FindClass("UnityEngine.UI", "CanvasScaler");
            const auto matchMode = Il2Cpp::FindFieldOffset(scaler, "m_ScreenMatchMode");
            rectTransformClass = Il2Cpp::FindClass("UnityEngine", "RectTransform");
            cameraClass = Il2Cpp::FindClass("UnityEngine", "Camera");
            if (!matchMode || !rectTransformClass || !cameraClass)
            {
                SPDLOG_ERROR("CanvasScaler fields not found.");
                return false;
            }
            matchModeField = *matchMode;
            return InstallHook(enableHook, Il2Cpp::FindMethodCode(scaler, "OnEnable", 0), OnEnable,
                               "CanvasScaler.OnEnable") &&
                   InstallHook(scaleHook, Il2Cpp::FindMethodCode(scaler, "HandleScaleWithScreenSize", 0), OnScale,
                               "CanvasScaler.HandleScaleWithScreenSize");
        }
    }
}

namespace Movies
{
    namespace
    {
        SafetyHookInline playHook;
        std::size_t presenterField = 0;

        void OnPlay(UnityObject controller, UnityObject clip, MethodInfo method)
        {
            if (const UnityObject presenter = FieldAt<UnityObject>(controller, presenterField))
                UiLayout::SetLayoutFrame(Unity::transforms.getTransform(presenter));
            playHook.unsafe_call<void>(controller, clip, method);
        }

        bool Install()
        {
            const auto controller = Il2Cpp::FindClass("", "VideoController");
            const auto presenter = Il2Cpp::FindFieldOffset(controller, "_videoPresenter");
            if (!presenter)
            {
                SPDLOG_ERROR("VideoController fields not found.");
                return false;
            }
            presenterField = *presenter;
            return InstallHook(playHook, Il2Cpp::FindMethodCode(controller, "PlayVideo", 1), OnPlay,
                               "VideoController.PlayVideo");
        }
    }
}

namespace Maps
{
    namespace
    {
        SafetyHookInline levelWarmupHook;
        SafetyHookInline levelApplyHook;
        SafetyHookInline worldWarmupHook;
        SafetyHookInline worldApplyHook;
        SafetyHookInline screenHeightHook;
        bool isSizingTexture = false;

        Size TextureSize()
        {
            const Size screen = Resolution::Current();
            const int fittedWidth = static_cast<int>(std::lround(screen.height * gameAspect));
            const int fittedHeight = static_cast<int>(std::lround(screen.width / gameAspect));
            return { (std::min)(screen.width, fittedWidth), (std::min)(screen.height, fittedHeight) };
        }

        template <SafetyHookInline& hook>
        void OnWarmup(UnityObject manager, MethodInfo method)
        {
            isSizingTexture = true;
            hook.unsafe_call<void>(manager, method);
            isSizingTexture = false;
        }

        template <SafetyHookInline& hook>
        void OnApply(UnityObject manager, UnityObject map, MethodInfo method)
        {
            isSizingTexture = true;
            hook.unsafe_call<void>(manager, map, method);
            isSizingTexture = false;
        }

        int OriginalScreenHeight()
        {
            return screenHeightHook.unsafe_call<int>();
        }

        int OnScreenHeight()
        {
            return isSizingTexture ? TextureSize().height : OriginalScreenHeight();
        }

        bool Install()
        {
            const auto level = Il2Cpp::FindClass("", "UIMapLevelManager");
            const auto world = Il2Cpp::FindClass("", "UIMapWorldManager");
            if (!InstallHook(screenHeightHook, reinterpret_cast<void*>(Unity::screen.getHeight), OnScreenHeight,
                             "Screen.get_height"))
                return false;
            Unity::screen.getHeight = OriginalScreenHeight;
            return InstallHook(levelWarmupHook, Il2Cpp::FindMethodCode(level, "WarmupRenderTexture", 0),
                               OnWarmup<levelWarmupHook>, "UIMapLevelManager.WarmupRenderTexture") &&
                   InstallHook(levelApplyHook, Il2Cpp::FindMethodCode(level, "ApplyRenderTexture", 1),
                               OnApply<levelApplyHook>, "UIMapLevelManager.ApplyRenderTexture") &&
                   InstallHook(worldWarmupHook, Il2Cpp::FindMethodCode(world, "WarmupRenderTexture", 0),
                               OnWarmup<worldWarmupHook>, "UIMapWorldManager.WarmupRenderTexture") &&
                   InstallHook(worldApplyHook, Il2Cpp::FindMethodCode(world, "ApplyRenderTexture", 1),
                               OnApply<worldApplyHook>, "UIMapWorldManager.ApplyRenderTexture");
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
            return View::Install() && RoomBounds::Install() && UiLayout::Install() && Movies::Install() && Maps::Install() &&
                   Intro::Install();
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
                    ReportFailure("BelmontsCurse_ARFix: unsupported game version. See BelmontsCurse_ARFix.log.");
            }
            return Maps::isSizingTexture ? Maps::TextureSize().width : OriginalScreenWidth();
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
        if (Il2Cpp::WaitForGameAssembly())
            ReserveHookMemoryNear(Il2Cpp::gameAssembly);
        if (!Il2Cpp::gameAssembly || !Il2Cpp::LoadExports())
        {
            ReportFailure("BelmontsCurse_ARFix: GameAssembly.dll is not usable. The fix is not active.");
            return 1;
        }
        if (!WaitUntil([] { return Unity::ResolveCalls(); }))
        {
            ReportFailure("BelmontsCurse_ARFix: Unity functions not found. The fix is not active.");
            return 1;
        }
        if (!Startup::Install())
        {
            ReportFailure("BelmontsCurse_ARFix: unsupported game version. See BelmontsCurse_ARFix.log.");
            return 1;
        }
        if (WaitUntil([] { return Window::Find() != nullptr; }))
            Window::KeepBorderlessForever();
        return 0;
    }

    bool IsGameProcess()
    {
        const auto executable = ModulePath(nullptr);
        return executable && std::ranges::any_of(gameExecutables, [&](const wchar_t* name) {
                   return _wcsicmp(executable->filename().c_str(), name) == 0;
               });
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
        if (!Config::IsEnabled())
            SPDLOG_INFO("Disabled in the INI.");
        else
            ReserveHookMemoryNear(GetModuleHandleW(L"UnityPlayer.dll"));
        return Config::IsEnabled();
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
