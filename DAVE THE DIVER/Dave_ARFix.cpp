#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;
    bool enabled = true;
    int targetWidth = 0;
    int targetHeight = 0;
    float uiScale = 1.0f;
    float fovScale = 1.0f;
    bool hudToEdges = false;

    SafetyHookInline scaleHook;
    SafetyHookInline viewportHook;
    SafetyHookInline resolutionHook;
    SafetyHookInline canvasHook;
    SafetyHookInline canvasScaleHook;
    SafetyHookInline setFovHook;
    SafetyHookInline getFovHook;
    SafetyHookInline setSizeHook;
    SafetyHookInline getSizeHook;
    SafetyHookInline cameraUpdateHook;
    SafetyHookInline fitterHook;
    std::atomic<float> screenAspect{ 0.0f };
    int fitterModeOffset = -1;
    int fitterRatioOffset = -1;
    thread_local int viewportDepth = 0;
    thread_local int canvasDepth = 0;
    int mainCameraOffset = -1;
    int nativePointerOffset = -1;
    std::unordered_map<void*, float> writtenFov;
    std::unordered_map<void*, float> writtenSize;

    SafetyHookMid nativeViewportHook;
    SafetyHookMid nativeResolutionHook;
    std::atomic<bool> invalidDimensionsLogged{ false };

    constexpr int MonoVoid = 0x01;
    constexpr int MonoBoolean = 0x02;
    constexpr int MonoInt32 = 0x08;
    constexpr int MonoSingle = 0x0C;
    constexpr int MonoValueType = 0x11;
    constexpr std::uint32_t MethodStatic = 0x10;
    constexpr int UnityWindowed = 3;
    constexpr int FitInParent = 3;
    constexpr float DesignAspect = 16.0f / 9.0f;

    struct MonoApi
    {
        void* (*get_root_domain)();
        void* (*thread_attach)(void*);
        void (*thread_detach)(void*);
        void* (*image_loaded)(const char*);
        void* (*class_from_name)(void*, const char*, const char*);
        void* (*class_get_nested_types)(void*, void**);
        const char* (*class_get_name)(void*);
        void* (*class_get_method_from_name)(void*, const char*, int);
        void* (*class_get_field_from_name)(void*, const char*);
        std::uint32_t (*field_get_offset)(void*);
        std::uint32_t (*method_get_flags)(void*, std::uint32_t*);
        void* (*method_signature)(void*);
        void* (*signature_get_return_type)(void*);
        void* (*signature_get_params)(void*, void**);
        int (*type_get_type)(void*);
        void* (*compile_method)(void*);
    } mono{};

    struct MonoThread
    {
        void* thread = mono.thread_attach(mono.get_root_domain());
        ~MonoThread() { mono.thread_detach(thread); }
    };

    template <typename T>
    bool Bind(HMODULE module, const char* name, T& function)
    {
        function = reinterpret_cast<T>(GetProcAddress(module, name));
        if (!function)
            SPDLOG_ERROR("Mono export {} not found.", name);
        return function != nullptr;
    }

    bool BindMono(HMODULE module)
    {
        return Bind(module, "mono_get_root_domain", mono.get_root_domain) &
            Bind(module, "mono_thread_attach", mono.thread_attach) &
            Bind(module, "mono_thread_detach", mono.thread_detach) &
            Bind(module, "mono_image_loaded", mono.image_loaded) &
            Bind(module, "mono_class_from_name", mono.class_from_name) &
            Bind(module, "mono_class_get_nested_types", mono.class_get_nested_types) &
            Bind(module, "mono_class_get_name", mono.class_get_name) &
            Bind(module, "mono_class_get_method_from_name", mono.class_get_method_from_name) &
            Bind(module, "mono_class_get_field_from_name", mono.class_get_field_from_name) &
            Bind(module, "mono_field_get_offset", mono.field_get_offset) &
            Bind(module, "mono_method_get_flags", mono.method_get_flags) &
            Bind(module, "mono_method_signature", mono.method_signature) &
            Bind(module, "mono_signature_get_return_type", mono.signature_get_return_type) &
            Bind(module, "mono_signature_get_params", mono.signature_get_params) &
            Bind(module, "mono_type_get_type", mono.type_get_type) &
            Bind(module, "mono_compile_method", mono.compile_method);
    }

    void* WaitForImage(const char* name)
    {
        void* image = nullptr;
        for (int attempt = 0; attempt < 3000 && !(image = mono.image_loaded(name)); ++attempt)
            Sleep(10);
        if (!image)
            SPDLOG_ERROR("Mono {} did not load within 30 seconds.", name);
        return image;
    }

    void* NestedClass(void* owner, const char* prefix)
    {
        void* iterator = nullptr;
        while (void* nested = owner ? mono.class_get_nested_types(owner, &iterator) : nullptr)
        {
            const char* name = mono.class_get_name(nested);
            if (name && std::strncmp(name, prefix, std::strlen(prefix)) == 0)
                return nested;
        }
        return nullptr;
    }

    int FieldOffset(void* owner, const char* name)
    {
        void* field = owner ? mono.class_get_field_from_name(owner, name) : nullptr;
        if (!field)
        {
            SPDLOG_ERROR("Field {} not found.", name);
            return -1;
        }
        return static_cast<int>(mono.field_get_offset(field));
    }

    bool HasSignature(void* method, bool isStatic, int returnType, std::initializer_list<int> parameters)
    {
        std::uint32_t implementationFlags = 0;
        if (((mono.method_get_flags(method, &implementationFlags) & MethodStatic) != 0) != isStatic)
            return false;
        void* signature = mono.method_signature(method);
        if (!signature || mono.type_get_type(mono.signature_get_return_type(signature)) != returnType)
            return false;
        void* iterator = nullptr;
        for (int expected : parameters)
        {
            void* type = mono.signature_get_params(signature, &iterator);
            if (!type || mono.type_get_type(type) != expected)
                return false;
        }
        return true;
    }

    void* CompileMethod(void* owner, const char* label, const char* name, bool isStatic,
        int returnType, std::initializer_list<int> parameters)
    {
        void* method = owner ? mono.class_get_method_from_name(owner, name, static_cast<int>(parameters.size())) : nullptr;
        if (!method)
        {
            SPDLOG_ERROR("{} not found.", label);
            return nullptr;
        }
        if (!HasSignature(method, isStatic, returnType, parameters))
        {
            SPDLOG_ERROR("{} has an unexpected signature.", label);
            return nullptr;
        }
        void* code = mono.compile_method(method);
        if (code)
            SPDLOG_INFO("{} compiled at {}.", label, code);
        else
            SPDLOG_ERROR("{} could not be compiled.", label);
        return code;
    }

    template <typename Hook, typename Target, typename Callback>
    bool InstallHook(Hook& hook, Target target, Callback callback, const char* label)
    {
        auto result = Hook::create(target, callback);
        if (!result)
        {
            SPDLOG_ERROR("Cannot install {} hook: error {}.", label, static_cast<int>(result.error().type));
            return false;
        }
        hook = std::move(*result);
        SPDLOG_INFO("{} hook installed.", label);
        return true;
    }

    bool RunningOnMacOS()
    {
        using HostVersion = void (CDECL*)(const char**, const char**);
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto getHostVersion = ntdll
            ? reinterpret_cast<HostVersion>(GetProcAddress(ntdll, "wine_get_host_version"))
            : nullptr;
        if (!getHostVersion)
            return false;
        const char* sysname = nullptr;
        const char* release = nullptr;
        getHostVersion(&sysname, &release);
        return sysname && std::strcmp(sysname, "Darwin") == 0;
    }

    void LogViewport(int width, int height)
    {
        thread_local int lastWidth = 0;
        thread_local int lastHeight = 0;
        if (width == lastWidth && height == lastHeight)
            return;
        SPDLOG_INFO("Camera viewport: {}x{}; full viewport, original camera zoom.", width, height);
        lastWidth = width;
        lastHeight = height;
    }

    float SnappedScaleHeight(int width, int height)
    {
        if (width > 0 && height > 0)
            screenAspect = static_cast<float>(width) / height;
        if (viewportDepth == 0)
            return scaleHook.call<float>(width, height);
        LogViewport(width, height);
        return 1.0f;
    }

    std::uintptr_t UpdateViewport(void* coroutine)
    {
        ++viewportDepth;
        const auto result = viewportHook.call<std::uintptr_t>(coroutine);
        --viewportDepth;
        return result;
    }

    void RequestResolution(void* cameraResolution, float, float, int)
    {
        SPDLOG_INFO("Requesting Unity windowed resolution: {}x{}.", targetWidth, targetHeight);
        resolutionHook.call<void>(cameraResolution, static_cast<float>(targetWidth),
            static_cast<float>(targetHeight), UnityWindowed);
    }

    void HandleScaleWithScreenSize(void* scaler)
    {
        ++canvasDepth;
        canvasHook.call<void>(scaler);
        --canvasDepth;
    }

    void SetCanvasScaleFactor(void* scaler, float factor)
    {
        canvasScaleHook.call<void>(scaler, canvasDepth > 0 ? factor * uiScale : factor);
    }

    void UpdateFitterRect(void* fitter)
    {
        auto* bytes = static_cast<std::uint8_t*>(fitter);
        auto& ratio = *reinterpret_cast<float*>(bytes + fitterRatioOffset);
        const float designed = ratio;
        const float aspect = screenAspect;
        const bool fillScreen = *reinterpret_cast<int*>(bytes + fitterModeOffset) == FitInParent &&
            aspect > 0.0f && std::fabs(designed / DesignAspect - 1.0f) < 0.005f;
        if (fillScreen)
            ratio = aspect;
        fitterHook.call<void>(fitter);
        if (fillScreen)
            ratio = designed;
    }

    float ScaleFov(float fov, float scale)
    {
        constexpr float halfDegreesToRadians = 3.14159265f / 360.0f;
        if (!(fov > 0.0f && fov < 180.0f))
            return fov;
        return (std::min)(179.0f, std::atan(std::tan(fov * halfDegreesToRadians) * scale) / halfDegreesToRadians);
    }

    void Remember(std::unordered_map<void*, float>& written, void* camera, float value)
    {
        if (written.size() > 64)
            written.clear();
        written[camera] = value;
    }

    bool WrittenByUs(const std::unordered_map<void*, float>& written, void* camera, float value)
    {
        const auto entry = written.find(camera);
        return entry != written.end() && std::fabs(entry->second - value) <= 1e-4f;
    }

    void SetFieldOfView(void* camera, float fov)
    {
        const float scaled = ScaleFov(fov, fovScale);
        Remember(writtenFov, camera, scaled);
        setFovHook.call<void>(camera, scaled);
    }

    float GetFieldOfView(void* camera)
    {
        return ScaleFov(getFovHook.call<float>(camera), 1.0f / fovScale);
    }

    void SetOrthographicSize(void* camera, float size)
    {
        Remember(writtenSize, camera, size * fovScale);
        setSizeHook.call<void>(camera, size * fovScale);
    }

    float GetOrthographicSize(void* camera)
    {
        return getSizeHook.call<float>(camera) / fovScale;
    }

    void UpdateMainCamera(void* cameraResolution)
    {
        cameraUpdateHook.call<void>(cameraResolution);
        auto* camera = *reinterpret_cast<std::uint8_t**>(static_cast<std::uint8_t*>(cameraResolution) + mainCameraOffset);
        if (!camera || !*reinterpret_cast<void**>(camera + nativePointerOffset))
            return;
        const float fov = getFovHook.call<float>(camera);
        const float size = getSizeHook.call<float>(camera);
        if (!WrittenByUs(writtenFov, camera, fov))
        {
            SetFieldOfView(camera, fov);
            SPDLOG_INFO("Main camera FOV {:.3f} -> {:.3f}.", fov, ScaleFov(fov, fovScale));
        }
        if (!WrittenByUs(writtenSize, camera, size))
            SetOrthographicSize(camera, size);
    }

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM parameter)
    {
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        if (processId != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER))
            return TRUE;
        wchar_t className[64]{};
        if (GetClassNameW(window, className, 64) && std::wcscmp(className, L"UnityWndClass") == 0)
        {
            *reinterpret_cast<HWND*>(parameter) = window;
            return FALSE;
        }
        return TRUE;
    }

    DWORD WINAPI BorderlessWindow(void*)
    {
        constexpr LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
        for (;; Sleep(250))
        {
            HWND window = nullptr;
            EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
            if (!window || IsIconic(window))
                continue;
            MONITORINFO monitor{ sizeof(monitor) };
            if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
                continue;
            const RECT& m = monitor.rcMonitor;
            const float fit = (std::min)({ 1.0f, float(m.right - m.left) / targetWidth, float(m.bottom - m.top) / targetHeight });
            const int width = (std::max)(1, int(std::lround(targetWidth * fit)));
            const int height = (std::max)(1, int(std::lround(targetHeight * fit)));
            const int x = m.left + (m.right - m.left - width) / 2;
            const int y = m.top + (m.bottom - m.top - height) / 2;
            const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
            RECT current{};
            GetWindowRect(window, &current);
            if (!(style & frame) && current.left == x && current.top == y &&
                current.right - x == width && current.bottom - y == height)
                continue;
            if (style & frame)
                SetWindowLongPtrW(window, GWL_STYLE, (style & ~frame) | WS_POPUP);
            SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            SPDLOG_INFO("Borderless window {}x{} at {},{}.", width, height, x, y);
        }
    }

    void StartBorderlessWindow()
    {
        if (HANDLE window = CreateThread(nullptr, 0, BorderlessWindow, nullptr, 0, nullptr))
            CloseHandle(window);
        else
            SPDLOG_ERROR("Cannot start borderless window thread: Win32 error {}.", GetLastError());
    }

    std::vector<std::optional<std::uint8_t>> ParsePattern(std::string_view text)
    {
        std::vector<std::optional<std::uint8_t>> bytes;
        for (std::size_t i = 0; i < text.size();)
        {
            if (text[i] == ' ')
                ++i;
            else if (text[i] == '?')
            {
                bytes.emplace_back(std::nullopt);
                i += (i + 1 < text.size() && text[i + 1] == '?') ? 2 : 1;
            }
            else
            {
                bytes.emplace_back(static_cast<std::uint8_t>(std::stoul(std::string(text.substr(i, 2)), nullptr, 16)));
                i += 2;
            }
        }
        return bytes;
    }

    std::uint8_t* FindUnique(HMODULE module, const char* name, std::string_view text, std::ptrdiff_t offset)
    {
        const auto pattern = ParsePattern(text);
        std::vector<std::uint8_t*> matches;
        auto* base = reinterpret_cast<std::uint8_t*>(module);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const auto* section = IMAGE_FIRST_SECTION(nt);
        for (WORD index = 0; index < nt->FileHeader.NumberOfSections; ++index, ++section)
        {
            const std::size_t size = section->Misc.VirtualSize;
            if (!(section->Characteristics & IMAGE_SCN_MEM_EXECUTE) || size < pattern.size())
                continue;
            auto* start = base + section->VirtualAddress;
            for (std::size_t at = 0; at <= size - pattern.size(); ++at)
            {
                std::size_t i = 0;
                while (i < pattern.size() && (!pattern[i] || start[at + i] == *pattern[i]))
                    ++i;
                if (i == pattern.size())
                    matches.push_back(start + at);
            }
        }
        if (matches.size() != 1)
        {
            SPDLOG_ERROR("{} pattern: expected 1 match, found {}.", name, matches.size());
            return nullptr;
        }
        SPDLOG_INFO("{} found at GameAssembly+{:X}.", name, matches.front() + offset - base);
        return matches.front() + offset;
    }

    struct Il2CppCameraResolution
    {
        std::byte prefix[0x58];
        int screenWidth;
        int screenHeight;
    };

    static_assert(sizeof(void*) == 8, "Dave the Diver requires Windows/x64.");
    static_assert(offsetof(Il2CppCameraResolution, screenWidth) == 0x58);
    static_assert(offsetof(Il2CppCameraResolution, screenHeight) == 0x5C);

    void UnlockNativeViewport(SafetyHookContext& ctx)
    {
        const auto* resolution = reinterpret_cast<const Il2CppCameraResolution*>(ctx.rdi);
        if (!resolution || resolution->screenWidth <= 0 || resolution->screenHeight <= 0 ||
            !std::isfinite(ctx.xmm9.f32[0]) || ctx.xmm9.f32[0] <= 0.0f)
        {
            if (!invalidDimensionsLogged.exchange(true))
                SPDLOG_ERROR("Invalid render dimensions/aspect factor; leaving this viewport calculation unchanged.");
            return;
        }
        ctx.xmm9.f32[0] = 1.0f;
        constexpr std::array<float, 4> fullRect{ 0.0f, 0.0f, 1.0f, 1.0f };
        std::memcpy(reinterpret_cast<void*>(ctx.rsp + 0x30), fullRect.data(), sizeof(fullRect));
        LogViewport(resolution->screenWidth, resolution->screenHeight);
    }

    void OverrideNativeResolution(SafetyHookContext& ctx)
    {
        ctx.xmm1.f32[0] = static_cast<float>(targetWidth);
        ctx.xmm2.f32[0] = static_cast<float>(targetHeight);
        ctx.r9 = UnityWindowed;
        SPDLOG_INFO("Requesting Unity windowed resolution: {}x{}.", targetWidth, targetHeight);
    }

    bool InstallIl2CppHooks(HMODULE assembly)
    {
        SPDLOG_INFO("IL2CPP build detected.");
        if (uiScale != 1.0f || fovScale != 1.0f || hudToEdges)
            SPDLOG_INFO("UI scale, HUD to edges and FOV scale need the Mono build; ignored.");
        auto* viewport = FindUnique(assembly, "Viewport",
            "89 47 58 33 C9 E8 ?? ?? ?? ?? 89 47 5C F3 44 0F 10 05 ?? ?? ?? ?? "
            "45 0F 28 D8 F3 45 0F 5E D9 45 0F 2F C1", 13);
        auto* setResolution = targetWidth > 0
            ? FindUnique(assembly, "SetResolution",
                "48 8B C4 48 89 58 08 57 48 81 EC D0 00 00 00 83 79 50 00 0F 57 C0 "
                "0F 29 70 E8 41 8B F9 0F 29 78 D8 0F 28 F2 0F 28 F9", 0)
            : nullptr;
        if (!viewport || (targetWidth > 0 && !setResolution))
        {
            SPDLOG_ERROR("Game code not identified. No hooks installed.");
            return false;
        }
        if (!InstallHook(nativeViewportHook, viewport, UnlockNativeViewport, "Viewport"))
            return false;
        if (targetWidth > 0)
        {
            if (!InstallHook(nativeResolutionHook, setResolution, OverrideNativeResolution, "Resolution request"))
            {
                nativeViewportHook.reset();
                return false;
            }
            StartBorderlessWindow();
        }
        return true;
    }

    void InstallUiScale()
    {
        void* ui = WaitForImage("UnityEngine.UI");
        void* handle = nullptr;
        void* setFactor = nullptr;
        if (ui)
        {
            MonoThread attached;
            void* scaler = mono.class_from_name(ui, "UnityEngine.UI", "CanvasScaler");
            handle = CompileMethod(scaler, "CanvasScaler.HandleScaleWithScreenSize",
                "HandleScaleWithScreenSize", false, MonoVoid, {});
            setFactor = CompileMethod(scaler, "CanvasScaler.SetScaleFactor",
                "SetScaleFactor", false, MonoVoid, { MonoSingle });
        }
        if (!(handle && setFactor &&
            InstallHook(canvasScaleHook, setFactor, SetCanvasScaleFactor, "UI scale factor") &&
            InstallHook(canvasHook, handle, HandleScaleWithScreenSize, "UI scale")))
        {
            canvasScaleHook.reset();
            SPDLOG_ERROR("UI scale {} not applied.", uiScale);
        }
    }

    void InstallHudToEdges()
    {
        void* ui = WaitForImage("UnityEngine.UI");
        void* updateRect = nullptr;
        if (ui)
        {
            MonoThread attached;
            void* fitter = mono.class_from_name(ui, "UnityEngine.UI", "AspectRatioFitter");
            updateRect = CompileMethod(fitter, "AspectRatioFitter.UpdateRect", "UpdateRect", false, MonoVoid, {});
            fitterModeOffset = FieldOffset(fitter, "m_AspectMode");
            fitterRatioOffset = FieldOffset(fitter, "m_AspectRatio");
        }
        if (!(updateRect && fitterModeOffset > 0 && fitterRatioOffset > 0 &&
            InstallHook(fitterHook, updateRect, UpdateFitterRect, "HUD to edges")))
            SPDLOG_ERROR("HUD to edges not applied.");
    }

    void InstallFovScale(void* game)
    {
        void* core = WaitForImage("UnityEngine.CoreModule");
        void* setFov = nullptr;
        void* getFov = nullptr;
        void* setSize = nullptr;
        void* getSize = nullptr;
        void* update = nullptr;
        if (core)
        {
            MonoThread attached;
            void* camera = mono.class_from_name(core, "UnityEngine", "Camera");
            void* cameraResolution = mono.class_from_name(game, "", "CameraResolution");
            setFov = CompileMethod(camera, "Camera.set_fieldOfView", "set_fieldOfView", false, MonoVoid, { MonoSingle });
            getFov = CompileMethod(camera, "Camera.get_fieldOfView", "get_fieldOfView", false, MonoSingle, {});
            setSize = CompileMethod(camera, "Camera.set_orthographicSize", "set_orthographicSize", false, MonoVoid, { MonoSingle });
            getSize = CompileMethod(camera, "Camera.get_orthographicSize", "get_orthographicSize", false, MonoSingle, {});
            update = CompileMethod(cameraResolution, "CameraResolution.Update", "Update", false, MonoVoid, {});
            mainCameraOffset = FieldOffset(cameraResolution, "<MainCamera>k__BackingField");
            nativePointerOffset = FieldOffset(mono.class_from_name(core, "UnityEngine", "Object"), "m_CachedPtr");
        }
        if (!(setFov && getFov && setSize && getSize && update && mainCameraOffset > 0 && nativePointerOffset > 0 &&
            InstallHook(getFovHook, getFov, GetFieldOfView, "Field of view read") &&
            InstallHook(setFovHook, setFov, SetFieldOfView, "Field of view") &&
            InstallHook(getSizeHook, getSize, GetOrthographicSize, "Orthographic size read") &&
            InstallHook(setSizeHook, setSize, SetOrthographicSize, "Orthographic size") &&
            InstallHook(cameraUpdateHook, update, UpdateMainCamera, "Main camera")))
        {
            setSizeHook.reset();
            getSizeHook.reset();
            setFovHook.reset();
            getFovHook.reset();
            SPDLOG_ERROR("FOV scale {} not applied.", fovScale);
        }
    }

    bool InstallMonoHooks(void* game)
    {
        SPDLOG_INFO("Mono build detected.");
        void* scale = nullptr;
        void* step = nullptr;
        void* setResolution = nullptr;
        {
            MonoThread attached;
            void* cameraResolution = mono.class_from_name(game, "", "CameraResolution");
            scale = CompileMethod(cameraResolution, "CameraResolution.GetSnappedScaleHeight",
                "GetSnappedScaleHeight", true, MonoSingle, { MonoInt32, MonoInt32 });
            step = CompileMethod(NestedClass(cameraResolution, "<CoUpdateResolution>"),
                "CameraResolution.CoUpdateResolution.MoveNext", "MoveNext", false, MonoBoolean, {});
            if (targetWidth > 0)
                setResolution = CompileMethod(cameraResolution, "CameraResolution.SetResolution", "SetResolution",
                    false, MonoVoid, { MonoSingle, MonoSingle, MonoValueType });
        }
        if (!scale || !step || (targetWidth > 0 && !setResolution))
        {
            SPDLOG_ERROR("Game code not identified. No hooks installed.");
            return false;
        }
        if (!InstallHook(scaleHook, scale, SnappedScaleHeight, "Viewport scale") ||
            !InstallHook(viewportHook, step, UpdateViewport, "Viewport update"))
        {
            scaleHook.reset();
            return false;
        }
        if (targetWidth > 0)
        {
            if (!InstallHook(resolutionHook, setResolution, RequestResolution, "Resolution request"))
            {
                viewportHook.reset();
                scaleHook.reset();
                return false;
            }
            StartBorderlessWindow();
        }
        if (uiScale != 1.0f)
            InstallUiScale();
        if (hudToEdges)
            InstallHudToEdges();
        if (fovScale != 1.0f)
            InstallFovScale(game);
        return true;
    }

    bool InstallHooks()
    {
        HMODULE runtime = nullptr;
        for (int attempt = 0; attempt < 12000; ++attempt, Sleep(10))
        {
            if (HMODULE assembly = GetModuleHandleW(L"GameAssembly.dll"))
                return InstallIl2CppHooks(assembly);
            if (!runtime && (runtime = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !BindMono(runtime))
                return false;
            if (runtime && mono.get_root_domain())
                if (void* game = mono.image_loaded("Assembly-CSharp"))
                    return InstallMonoHooks(game);
        }
        SPDLOG_ERROR("Neither GameAssembly.dll nor Mono Assembly-CSharp loaded within 120 seconds. No hook installed.");
        return false;
    }

    bool Initialize()
    {
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(thisModule, path, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
        {
            OutputDebugStringA("Dave ARFix: Cannot resolve ASI path.\n");
            MessageBoxW(nullptr, L"Cannot resolve ASI path.", L"Dave ARFix", MB_OK | MB_ICONERROR);
            return false;
        }
        const auto directory = std::filesystem::path(path).parent_path();
        try
        {
            auto logger = spdlog::basic_logger_mt(sFixName,
                (directory / (sFixName + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            OutputDebugStringA(error.what());
            MessageBoxA(nullptr, error.what(), "Dave ARFix: Logging failed", MB_OK | MB_ICONERROR);
            return false;
        }
        SPDLOG_INFO("{} v{}: Dave the Diver aspect-ratio fix.", sFixName, sFixVersion);

        const auto configPath = directory / (sFixName + ".ini");
        std::error_code error;
        const bool configExists = std::filesystem::exists(configPath, error);
        if (error)
        {
            SPDLOG_ERROR("Cannot inspect configuration: {}", error.message());
            return false;
        }
        if (configExists)
        {
            std::ifstream file(configPath);
            if (!file)
            {
                SPDLOG_ERROR("Cannot open configuration: {}", configPath.string());
                return false;
            }
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            if (file.bad() || !ini.errors.empty())
            {
                SPDLOG_ERROR("Malformed configuration: {}", configPath.string());
                return false;
            }
            const auto& section = ini.sections["AspectRatio"];
            if (section.find("Enabled") != section.end() && !inipp::get_value(section, "Enabled", enabled))
            {
                SPDLOG_ERROR("Invalid [AspectRatio] Enabled; expected true or false.");
                return false;
            }
            const auto& resolution = ini.sections["Resolution"];
            for (const auto* key : { "Width", "Height" })
            {
                int& value = std::strcmp(key, "Width") == 0 ? targetWidth : targetHeight;
                if (resolution.find(key) != resolution.end() && !inipp::get_value(resolution, key, value))
                {
                    SPDLOG_ERROR("Invalid [Resolution] {}; expected an integer.", key);
                    return false;
                }
            }
            for (const auto& [sectionName, key, value] : {
                std::tuple{ "UI", "Scale", &uiScale }, std::tuple{ "Camera", "FOV", &fovScale } })
            {
                const auto& values = ini.sections[sectionName];
                if (values.find(key) != values.end() &&
                    (!inipp::get_value(values, key, *value) || !(*value >= 0.5f && *value <= 3.0f)))
                {
                    SPDLOG_ERROR("Invalid [{}] {}; expected a number from 0.5 to 3.", sectionName, key);
                    return false;
                }
            }
            const auto& ui = ini.sections["UI"];
            if (ui.find("HudToEdges") != ui.end() && !inipp::get_value(ui, "HudToEdges", hudToEdges))
            {
                SPDLOG_ERROR("Invalid [UI] HudToEdges; expected true or false.");
                return false;
            }
        }
        else
            SPDLOG_INFO("No INI found; using Enabled=true and automatic render aspect.");

        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        constexpr int useGameSize = 1;
        if (targetWidth == useGameSize)
        {
            targetWidth = targetHeight = 0;
        }
        else if (targetWidth <= 0 || targetHeight <= 0)
        {
            targetWidth = GetSystemMetrics(SM_CXSCREEN);
            targetHeight = GetSystemMetrics(SM_CYSCREEN);
        }
        if (targetWidth > 0 && RunningOnMacOS())
        {
            SPDLOG_INFO("macOS host: ignoring {}x{}; keeping the game's resolution and fullscreen settings.",
                targetWidth, targetHeight);
            targetWidth = 0;
            targetHeight = 0;
        }
        SPDLOG_INFO("Enabled={}. UI scale {}, HUD to edges {}, FOV scale {}.", enabled, uiScale, hudToEdges, fovScale);
        SPDLOG_INFO("Custom resolution: {}x{} (0/0 = game settings; positive values = Unity windowed mode).",
            targetWidth, targetHeight);
        return !enabled || InstallHooks();
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
        return length > 0 && length < MAX_PATH &&
            _wcsicmp(std::filesystem::path(path).filename().c_str(), L"DaveTheDiver.exe") == 0;
    }

    DWORD WINAPI Main(void*)
    {
        if (!IsGameProcess())
            return 0;
        return Initialize() ? 0 : 1;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        const HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr);
        if (!thread)
        {
            OutputDebugStringA("Dave ARFix: Cannot create initialization thread.\n");
            return FALSE;
        }
        CloseHandle(thread);
    }
    return TRUE;
}
