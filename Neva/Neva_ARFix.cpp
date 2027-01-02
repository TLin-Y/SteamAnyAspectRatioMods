#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>

namespace
{
    std::filesystem::path iniPath;

    struct Vector2
    {
        float x, y;
    };

    struct Vector3
    {
        float x, y, z;
    };

    struct Rect
    {
        float x, y, width, height;
        bool operator==(const Rect&) const = default;
    };

    constexpr float nativeAspect = 16.0f / 9.0f;

    namespace Config
    {
        int width = 0;
        int height = 0;
        float fov = 1.0f;
        float maxRatio = 0.0f;
        bool skipIntro = true;
        std::filesystem::file_time_type lastWrite{};

        void SkipByteOrderMark(std::ifstream& file)
        {
            char start[3]{};
            file.read(start, sizeof(start));
            if (file && !std::memcmp(start, "\xEF\xBB\xBF", sizeof(start)))
                return;
            file.clear();
            file.seekg(0);
        }

        float ParseRatio(const std::string& text)
        {
            float width = 0.0f;
            float height = 1.0f;
            const int parts = std::sscanf(text.c_str(), " %f : %f", &width, &height);
            const float ratio = parts >= 1 && height > 0.0f ? width / height : 0.0f;
            return std::isfinite(ratio) && ratio > 0.0f ? std::max(ratio, nativeAspect) : 0.0f;
        }

        void Read()
        {
            std::error_code error;
            lastWrite = std::filesystem::last_write_time(iniPath, error);
            std::ifstream file(iniPath);
            if (!file)
            {
                SPDLOG_ERROR("{} not found.", iniPath.filename().string());
                return;
            }
            SkipByteOrderMark(file);
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            inipp::get_value(ini.sections["Resolution"], "Width", width);
            inipp::get_value(ini.sections["Resolution"], "Height", height);
            inipp::get_value(ini.sections["View"], "FOV", fov);
            std::string ratio = "0";
            inipp::get_value(ini.sections["View"], "MaxRatio", ratio);
            maxRatio = ParseRatio(ratio);
            inipp::get_value(ini.sections["Intro"], "Skip", skipIntro);
            fov = std::isfinite(fov) ? std::clamp(fov, 0.5f, 2.0f) : 1.0f;
            SPDLOG_INFO("Resolution={}x{}, FOV={}, MaxRatio={}, Skip={}", width, height, fov, maxRatio, skipIntro);
        }

        bool Changed()
        {
            std::error_code error;
            const auto time = std::filesystem::last_write_time(iniPath, error);
            return !error && time != lastWrite;
        }
    }

    namespace Display
    {
        struct Size
        {
            int width = 0;
            int height = 0;
            bool IsValid() const { return width > 0 && height > 0; }
            bool operator==(const Size&) const = default;
        };

        constexpr int useGameSize = 1;
        constexpr int maxDimension = 16384;

        Size screen;
        Size target;
        bool fillsScreen = false;

        void BecomeDpiAware()
        {
            using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
            const auto setContext = reinterpret_cast<SetContext>(
                GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
            if (!setContext || !setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                SetProcessDPIAware();
        }

        bool RunsOnMac()
        {
            using GetHostVersion = void (*)(const char**, const char**);
            const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            const auto getHostVersion = ntdll
                ? reinterpret_cast<GetHostVersion>(GetProcAddress(ntdll, "wine_get_host_version")) : nullptr;
            const char* system = nullptr;
            const char* release = nullptr;
            if (getHostVersion)
                getHostVersion(&system, &release);
            return system && std::strcmp(system, "Darwin") == 0;
        }

        void Choose()
        {
            static const bool sizeFromGame = RunsOnMac();
            const Size ini{ Config::width, Config::height };
            target = {};
            fillsScreen = false;
            if (ini.width == useGameSize || sizeFromGame)
                return;
            if (ini.IsValid() && ini.width <= maxDimension && ini.height <= maxDimension)
            {
                target = ini;
                return;
            }
            target = screen;
            fillsScreen = true;
        }

        Size FitToScreenShape(Size size)
        {
            if (!screen.IsValid() || !size.IsValid())
                return size;
            const double shape = double(screen.width) / screen.height;
            const auto even = [](double value) { return int(std::lround(value / 2.0)) * 2; };
            if (shape >= double(size.width) / size.height)
                return { even(size.height * shape), size.height };
            return { size.width, even(size.width / shape) };
        }

        HWND GameWindow()
        {
            static HWND window = nullptr;
            if (!IsWindow(window))
                EnumWindows([](HWND candidate, LPARAM) -> BOOL {
                    DWORD process = 0;
                    wchar_t name[32]{};
                    GetWindowThreadProcessId(candidate, &process);
                    GetClassNameW(candidate, name, 32);
                    if (process != GetCurrentProcessId() || std::wcscmp(name, L"UnityWndClass") != 0)
                        return TRUE;
                    window = candidate;
                    return FALSE;
                }, 0);
            return window;
        }

        void FitWindow()
        {
            constexpr LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
            const HWND window = GameWindow();
            MONITORINFO monitor{ sizeof(monitor) };
            if (!window || IsIconic(window)
                || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
                return;
            const RECT& area = monitor.rcMonitor;
            const int areaWidth = area.right - area.left;
            const int areaHeight = area.bottom - area.top;
            const double fit = (std::min)({ 1.0, double(areaWidth) / target.width, double(areaHeight) / target.height });
            const int width = int(std::lround(target.width * fit));
            const int height = int(std::lround(target.height * fit));
            const int x = area.left + (areaWidth - width) / 2;
            const int y = area.top + (areaHeight - height) / 2;
            const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
            RECT current{};
            GetWindowRect(window, &current);
            const RECT wanted{ x, y, x + width, y + height };
            if (!(style & frame) && EqualRect(&current, &wanted))
                return;
            SetWindowLongPtrW(window, GWL_STYLE, (style & ~frame) | WS_POPUP);
            SetWindowPos(window, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }

    namespace Mono
    {
        using Object = void;
        using Image = void;
        using Class = void;
        using Method = void;

        struct
        {
            void* (*get_root_domain)();
            void* (*thread_attach)(void*);
            void (*thread_detach)(void*);
            void (*assembly_foreach)(void (*)(void*, void*), void*);
            Image* (*assembly_get_image)(void*);
            const char* (*image_get_name)(Image*);
            Class* (*class_from_name)(Image*, const char*, const char*);
            Method* (*class_get_method_from_name)(Class*, const char*, int);
            void* (*class_get_field_from_name)(Class*, const char*);
            std::uint32_t (*field_get_offset)(void*);
            void* (*compile_method)(Method*);
            void* (*lookup_internal_call)(Method*);
            Object* (*string_new)(void*, const char*);
            std::uint32_t (*gchandle_new)(Object*, int);
            void* (*method_desc_new)(const char*, int);
            Method* (*method_desc_search_in_class)(void*, Class*);
            void (*method_desc_free)(void*);
        } api{};

        bool Load(HMODULE module)
        {
            bool complete = true;
            const auto bind = [&](auto& slot, const char* name) {
                slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(GetProcAddress(module, name));
                if (!slot)
                {
                    SPDLOG_ERROR("Mono export missing: {}", name);
                    complete = false;
                }
            };
            bind(api.get_root_domain, "mono_get_root_domain");
            bind(api.thread_attach, "mono_thread_attach");
            bind(api.thread_detach, "mono_thread_detach");
            bind(api.assembly_foreach, "mono_assembly_foreach");
            bind(api.assembly_get_image, "mono_assembly_get_image");
            bind(api.image_get_name, "mono_image_get_name");
            bind(api.class_from_name, "mono_class_from_name");
            bind(api.class_get_method_from_name, "mono_class_get_method_from_name");
            bind(api.class_get_field_from_name, "mono_class_get_field_from_name");
            bind(api.field_get_offset, "mono_field_get_offset");
            bind(api.compile_method, "mono_compile_method");
            bind(api.lookup_internal_call, "mono_lookup_internal_call");
            bind(api.string_new, "mono_string_new");
            bind(api.gchandle_new, "mono_gchandle_new");
            bind(api.method_desc_new, "mono_method_desc_new");
            bind(api.method_desc_search_in_class, "mono_method_desc_search_in_class");
            bind(api.method_desc_free, "mono_method_desc_free");
            return complete;
        }

        Image* FindImage(const char* name)
        {
            struct Search
            {
                const char* name;
                Image* found;
            } search{ name, nullptr };
            api.assembly_foreach([](void* assembly, void* data) {
                auto& request = *static_cast<Search*>(data);
                Image* image = api.assembly_get_image(assembly);
                const char* imageName = image ? api.image_get_name(image) : nullptr;
                if (!request.found && imageName && std::strcmp(imageName, request.name) == 0)
                    request.found = image;
            }, &search);
            return search.found;
        }

        Method* FindMethod(Class* type, const char* name, int parameters)
        {
            Method* method = type ? api.class_get_method_from_name(type, name, parameters) : nullptr;
            if (!method)
                SPDLOG_ERROR("Method not found: {}", name);
            return method;
        }

        Method* FindMethod(Class* type, const char* signature)
        {
            void* description = type ? api.method_desc_new(signature, false) : nullptr;
            Method* method = description ? api.method_desc_search_in_class(description, type) : nullptr;
            if (description)
                api.method_desc_free(description);
            if (!method)
                SPDLOG_ERROR("Method not found: {}", signature);
            return method;
        }

        template <typename Function>
        bool BindInternalCall(Function& slot, Class* type, const char* name, int parameters)
        {
            Method* method = FindMethod(type, name, parameters);
            slot = method ? reinterpret_cast<Function>(api.lookup_internal_call(method)) : nullptr;
            if (!slot)
                SPDLOG_ERROR("Engine function not found: {}", name);
            return slot != nullptr;
        }

        bool FindField(std::uint32_t& offset, Class* type, const char* name)
        {
            void* field = type ? api.class_get_field_from_name(type, name) : nullptr;
            if (field)
                offset = api.field_get_offset(field);
            else
                SPDLOG_ERROR("Field not found: {}", name);
            return field != nullptr;
        }

        Object* PinnedString(const char* text)
        {
            Object* string = api.string_new(api.get_root_domain(), text);
            api.gchandle_new(string, 1);
            return string;
        }

        template <typename T>
        T& At(Object* object, std::uint32_t offset)
        {
            return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
        }
    }

    namespace Engine
    {
        constexpr int fullScreenWindow = 1;
        constexpr int windowed = 3;

        int (*screenWidth)();
        int (*screenHeight)();
        int (*screenMode)();
        void (*setResolution)(int, int, int, void*);
        void (*setScreenMode)(int);
        float (*getFieldOfView)(Mono::Object*);
        void (*setFieldOfView)(Mono::Object*, float);
        void (*setAspect)(Mono::Object*, float);
        void (*resetAspect)(Mono::Object*);
        void (*getRect)(Mono::Object*, Rect*);
        void (*setRect)(Mono::Object*, const Rect*);
        void (*findScene)(Mono::Object*, int*);
        Mono::Object* titleSceneName = nullptr;
        std::uint32_t nativePointer = 0;

        bool IsTitleScene()
        {
            int scene = 0;
            findScene(titleSceneName, &scene);
            return scene != 0;
        }

        bool IsAlive(Mono::Object* object)
        {
            return object && Mono::At<void*>(object, nativePointer);
        }

        bool Resolve()
        {
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            if (!core)
                return false;
            Mono::Class* screen = Mono::api.class_from_name(core, "UnityEngine", "Screen");
            Mono::Class* camera = Mono::api.class_from_name(core, "UnityEngine", "Camera");
            Mono::Class* object = Mono::api.class_from_name(core, "UnityEngine", "Object");
            Mono::Class* scenes = Mono::api.class_from_name(core, "UnityEngine.SceneManagement", "SceneManager");
            titleSceneName = Mono::PinnedString("MainMenu");
            return Mono::BindInternalCall(findScene, scenes, "GetSceneByName_Injected", 2)
                && Mono::BindInternalCall(screenWidth, screen, "get_width", 0)
                && Mono::BindInternalCall(screenHeight, screen, "get_height", 0)
                && Mono::BindInternalCall(screenMode, screen, "get_fullScreenMode", 0)
                && Mono::BindInternalCall(setResolution, screen, "SetResolution_Injected", 4)
                && Mono::BindInternalCall(setScreenMode, screen, "set_fullScreenMode", 1)
                && Mono::BindInternalCall(getFieldOfView, camera, "get_fieldOfView", 0)
                && Mono::BindInternalCall(setFieldOfView, camera, "set_fieldOfView", 1)
                && Mono::BindInternalCall(setAspect, camera, "set_aspect", 1)
                && Mono::BindInternalCall(resetAspect, camera, "ResetAspect", 0)
                && Mono::BindInternalCall(getRect, camera, "get_rect_Injected", 1)
                && Mono::BindInternalCall(setRect, camera, "set_rect_Injected", 1)
                && Mono::FindField(nativePointer, object, "m_CachedPtr");
        }
    }

    namespace View
    {
        constexpr float stockFieldOfView = 60.0f;
        constexpr float degrees = 57.29577951f;
        constexpr float titleMaxRatio = 2.4f;
        constexpr float titleArtRatio = 2.28f;

        Rect area{ 0.0f, 0.0f, 1.0f, 1.0f };
        float fieldOfView = stockFieldOfView;
        float widthGain = 1.0f;
        float heightGain = 1.0f;

        void Measure()
        {
            const int width = Engine::screenWidth();
            const int height = Engine::screenHeight();
            if (width <= 0 || height <= 0)
                return;
            const bool title = Engine::IsTitleScene();
            const float screen = static_cast<float>(width) / height;
            float limit = Config::maxRatio > 0.0f ? Config::maxRatio : screen;
            if (title)
                limit = std::min(limit, titleMaxRatio);
            const float picture = std::min(screen, limit);
            const float shape = picture / nativeAspect;
            area = { 0.5f * (1.0f - picture / screen), 0.0f, picture / screen, 1.0f };
            heightGain = title ? std::min(1.0f, titleArtRatio / picture) : std::max(1.0f, 1.0f / shape) * Config::fov;
            widthGain = heightGain * shape;
            fieldOfView = 2.0f * degrees * std::atan(std::tan(0.5f * stockFieldOfView / degrees) * heightGain);
        }

        bool IsStock()
        {
            return std::fabs(widthGain - 1.0f) < 0.001f && std::fabs(heightGain - 1.0f) < 0.001f;
        }

        void Apply(Mono::Object* camera)
        {
            if (Engine::getFieldOfView(camera) != fieldOfView)
                Engine::setFieldOfView(camera, fieldOfView);
        }

        void ApplyArea(Mono::Object* camera)
        {
            Rect current{};
            Engine::getRect(camera, &current);
            if (current != area)
                Engine::setRect(camera, &area);
        }

        class StockScope
        {
        public:
            explicit StockScope(Mono::Object* camera) : camera(!IsStock() && Engine::IsAlive(camera) ? camera : nullptr)
            {
                if (!this->camera)
                    return;
                Engine::setFieldOfView(this->camera, stockFieldOfView);
                Engine::setAspect(this->camera, nativeAspect);
            }
            ~StockScope()
            {
                if (!camera)
                    return;
                Engine::resetAspect(camera);
                Apply(camera);
            }
            StockScope(const StockScope&) = delete;
            StockScope& operator=(const StockScope&) = delete;

        private:
            Mono::Object* camera;
        };
    }

    namespace Interface
    {
        constexpr float halfCanvasHeight = 1080.0f;
        constexpr Vector2 beyondAnyScreen{ 20000.0f, 20000.0f };

        Mono::Object* (*getTransform)(Mono::Object*);
        Mono::Object* (*findChild)(Mono::Object*, Mono::Object*, bool);
        void (*setSize)(Mono::Object*, const Vector2*);
        void (*getPosition)(Mono::Object*, Vector2*);
        void (*setPosition)(Mono::Object*, const Vector2*);
        void (*setAnchorMin)(Mono::Object*, const Vector2*);
        void (*setAnchorMax)(Mono::Object*, const Vector2*);
        void (*getAnchorMin)(Mono::Object*, Vector2*);
        int (*childCount)(Mono::Object*);
        Mono::Object* (*getChild)(Mono::Object*, int);
        Mono::Object* menuBackdrop = nullptr;
        Mono::Object* previewBars = nullptr;
        Mono::Object* tutorialPanel = nullptr;
        std::vector<Mono::Object*> bottomPanels;

        Mono::Object* FindPanel(Mono::Object* component, Mono::Object* path)
        {
            Mono::Object* parent = Engine::IsAlive(component) ? getTransform(component) : nullptr;
            Mono::Object* panel = parent ? findChild(parent, path, false) : nullptr;
            return Engine::IsAlive(panel) ? panel : nullptr;
        }

        void StretchPreviewBars(Mono::Object* bars)
        {
            constexpr float reach = 5.0f;
            const int count = childCount(bars);
            for (int i = 0; i < count; ++i)
            {
                Mono::Object* bar = getChild(bars, i);
                Vector2 anchor{};
                getAnchorMin(bar, &anchor);
                const bool top = anchor.y == 1.0f;
                const Vector2 low{ -reach, top ? 1.0f : -reach };
                const Vector2 high{ 1.0f + reach, top ? 1.0f + reach : 0.0f };
                setAnchorMin(bar, &low);
                setAnchorMax(bar, &high);
            }
        }

        void CoverScreen(Mono::Object* menu)
        {
            if (Mono::Object* backdrop = FindPanel(menu, menuBackdrop))
                setSize(backdrop, &beyondAnyScreen);
            if (Mono::Object* bars = FindPanel(menu, previewBars))
                StretchPreviewBars(bars);
        }

        void KeepAtEdge(Mono::Object* hud, Mono::Object* path, float edge)
        {
            Mono::Object* panel = FindPanel(hud, path);
            if (!panel)
                return;
            const Vector2 anchor{ 0.5f, edge };
            Vector2 position{};
            getPosition(panel, &position);
            position.y += (1.0f - 2.0f * edge) * halfCanvasHeight;
            setAnchorMin(panel, &anchor);
            setAnchorMax(panel, &anchor);
            setPosition(panel, &position);
        }

        void ArrangeHud(Mono::Object* hud)
        {
            constexpr float bottom = 0.0f;
            constexpr float top = 1.0f;
            for (Mono::Object* path : bottomPanels)
                KeepAtEdge(hud, path, bottom);
            KeepAtEdge(hud, tutorialPanel, top);
        }

        bool Resolve()
        {
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Class* component = Mono::api.class_from_name(core, "UnityEngine", "Component");
            Mono::Class* transform = Mono::api.class_from_name(core, "UnityEngine", "Transform");
            Mono::Class* rect = Mono::api.class_from_name(core, "UnityEngine", "RectTransform");
            menuBackdrop = Mono::PinnedString("UIGraphic_Background");
            tutorialPanel = Mono::PinnedString("Canvas/Tutorial Handler");
            previewBars = Mono::PinnedString("BackgroundParent");
            for (const char* path : { "HealthBar/Canvas Group", "Canvas/Ride_Icon", "Canvas/Processing Icon", "Canvas/SkipVideo" })
                bottomPanels.push_back(Mono::PinnedString(path));
            return Mono::BindInternalCall(getTransform, component, "get_transform", 0)
                && Mono::BindInternalCall(findChild, transform, "FindRelativeTransformWithPath", 3)
                && Mono::BindInternalCall(childCount, transform, "get_childCount", 0)
                && Mono::BindInternalCall(getChild, transform, "GetChild", 1)
                && Mono::BindInternalCall(getAnchorMin, rect, "get_anchorMin_Injected", 1)
                && Mono::BindInternalCall(setSize, rect, "set_sizeDelta_Injected", 1)
                && Mono::BindInternalCall(getPosition, rect, "get_anchoredPosition_Injected", 1)
                && Mono::BindInternalCall(setPosition, rect, "set_anchoredPosition_Injected", 1)
                && Mono::BindInternalCall(setAnchorMin, rect, "set_anchorMin_Injected", 1)
                && Mono::BindInternalCall(setAnchorMax, rect, "set_anchorMax_Injected", 1);
        }
    }

    namespace Game
    {
        std::uint32_t mainCamera = 0;
        std::uint32_t controllerCamera = 0;
        std::uint32_t mirrorCamera = 0;
        std::uint32_t hudCamera = 0;
        bool interfaceReady = false;
        bool skippingLogo = false;
        Display::Size pickedInGame;

        SafetyHookInline setResolutionHook;
        SafetyHookInline setScreenModeHook;
        SafetyHookInline menuEnableHook;
        SafetyHookInline cameraRectHook;
        SafetyHookInline managerUpdateHook;
        SafetyHookInline cameraUpdateHook;
        SafetyHookInline activateSettingsHook;
        SafetyHookInline pointOnCameraHook;
        SafetyHookInline mirrorUpdateHook;
        SafetyHookInline logoUpdateHook;
        SafetyHookInline buttonPressedHook;
        SafetyHookInline allowedShapeHook;
        SafetyHookInline currentResolutionHook;

        void SetResolution(int width, int height, int mode, void* refreshRate)
        {
            Display::Size size{ width, height };
            if (Display::target.IsValid())
            {
                size = Display::target;
                mode = Display::fillsScreen ? Engine::fullScreenWindow : Engine::windowed;
            }
            else
            {
                pickedInGame = size;
                if (mode != Engine::windowed)
                    size = Display::FitToScreenShape(size);
            }
            SPDLOG_INFO("Resolution {}x{} (mode {}), game asked for {}x{}.", size.width, size.height, mode, width, height);
            setResolutionHook.unsafe_call<void>(size.width, size.height, mode, refreshRate);
        }

        void SetScreenMode(int mode)
        {
            if (Display::target.IsValid())
                return;
            setScreenModeHook.unsafe_call<void>(mode);
            std::uint32_t refreshRate[2]{ 0, 1 };
            SetResolution(pickedInGame.width, pickedInGame.height, mode, refreshRate);
        }

        void RequestSize()
        {
            std::uint32_t refreshRate[2]{ 0, 1 };
            SetResolution(Engine::screenWidth(), Engine::screenHeight(), Engine::screenMode(), refreshRate);
        }

        Rect* ComputeCameraRect(Rect* result)
        {
            *result = View::area;
            return result;
        }

        void RefreshSettings()
        {
            constexpr ULONGLONG interval = 250;
            static ULONGLONG next = 0;
            const ULONGLONG now = GetTickCount64();
            if (now < next)
                return;
            const bool first = next == 0;
            next = now + interval;
            if (!first && Config::Changed())
            {
                const Display::Size previous{ Config::width, Config::height };
                Config::Read();
                if (previous != Display::Size{ Config::width, Config::height })
                {
                    Display::Choose();
                    RequestSize();
                }
            }
            else if (first)
                RequestSize();
            if (Display::target.IsValid() && !Display::fillsScreen)
                Display::FitWindow();
        }

        void ArrangeHud(Mono::Object* hud)
        {
            static void* arranged = nullptr;
            if (!interfaceReady || !Engine::IsAlive(hud) || Mono::At<void*>(hud, Engine::nativePointer) == arranged)
                return;
            arranged = Mono::At<void*>(hud, Engine::nativePointer);
            Interface::ArrangeHud(hud);
        }

        void MenuEnable(Mono::Object* menu)
        {
            menuEnableHook.unsafe_call<void>(menu);
            Interface::CoverScreen(menu);
        }

        void ManagerUpdate(Mono::Object* manager)
        {
            RefreshSettings();
            managerUpdateHook.unsafe_call<void>(manager);
            View::Measure();
            ArrangeHud(Mono::At<Mono::Object*>(manager, hudCamera));
            Mono::Object* controller = Mono::At<Mono::Object*>(manager, mainCamera);
            Mono::Object* camera = Engine::IsAlive(controller) ? Mono::At<Mono::Object*>(controller, controllerCamera) : nullptr;
            if (!Engine::IsAlive(camera))
                return;
            View::ApplyArea(camera);
            View::Apply(camera);
        }

        void CameraUpdate(Mono::Object* controller)
        {
            const View::StockScope stock(Mono::At<Mono::Object*>(controller, controllerCamera));
            cameraUpdateHook.unsafe_call<void>(controller);
        }

        void ActivateSettings(Mono::Object* controller, Mono::Object* previous, Mono::Object* next, std::uint64_t skipInterpolation,
            std::uint64_t forceInterpolation, float interpolationTime, std::uint64_t recomputePositions)
        {
            const View::StockScope stock(Mono::At<Mono::Object*>(controller, controllerCamera));
            activateSettingsHook.unsafe_call<void>(controller, previous, next, skipInterpolation, forceInterpolation,
                interpolationTime, recomputePositions);
        }

        std::uint64_t IsPointOnCamera(Mono::Object* controller, Vector3* point, float marginX, float marginY)
        {
            const auto stockMargin = [](float margin, float gain) { return 0.5f - (0.5f - margin) / gain; };
            return pointOnCameraHook.unsafe_call<std::uint64_t>(controller, point, stockMargin(marginX, View::widthGain),
                stockMargin(marginY, View::heightGain));
        }

        void MirrorUpdate(Mono::Object* mirror)
        {
            mirrorUpdateHook.unsafe_call<void>(mirror);
            Mono::Object* camera = Mono::At<Mono::Object*>(mirror, mirrorCamera);
            if (Engine::IsAlive(camera))
                View::Apply(camera);
        }

        void LogoUpdate(Mono::Object* action)
        {
            skippingLogo = Config::skipIntro;
            logoUpdateHook.unsafe_call<void>(action);
            skippingLogo = false;
        }

        std::uint64_t IsButtonJustPressed(Mono::Object* input, int action)
        {
            return skippingLogo ? 1 : buttonPressedHook.unsafe_call<std::uint64_t>(input, action);
        }

        std::uint64_t IsAllowedShape(Mono::Object* menu, float width, float height)
        {
            constexpr float tolerance = 0.05f;
            const float screenShape = static_cast<float>(Display::screen.width) / std::max(1, Display::screen.height);
            return std::fabs(width / height - screenShape) < tolerance
                || (allowedShapeHook.unsafe_call<std::uint64_t>(menu, width, height) & 0xFF) != 0;
        }

        std::uint64_t IsCurrentResolution(Mono::Object*, const Display::Size* resolution)
        {
            const Display::Size current{ Engine::screenWidth(), Engine::screenHeight() };
            return *resolution == current
                || (Engine::screenMode() != Engine::windowed && Display::FitToScreenShape(*resolution) == current);
        }

        template <typename Detour>
        bool HookCode(SafetyHookInline& hook, void* code, const char* name, Detour detour)
        {
            auto result = SafetyHookInline::create(code, detour, SafetyHookInline::StartDisabled);
            if (!result)
            {
                SPDLOG_ERROR("Cannot hook {}: error {}.", name, static_cast<int>(result.error().type));
                return false;
            }
            hook = std::move(*result);
            return true;
        }

        template <typename Detour>
        bool Hook(SafetyHookInline& hook, Mono::Method* method, const char* name, Detour detour)
        {
            void* code = method ? Mono::api.compile_method(method) : nullptr;
            return code && HookCode(hook, code, name, detour);
        }

        template <typename Detour>
        bool Hook(SafetyHookInline& hook, Mono::Class* type, const char* name, int parameters, Detour detour)
        {
            return Hook(hook, Mono::FindMethod(type, name, parameters), name, detour);
        }

        bool Enable(std::initializer_list<SafetyHookInline*> hooks)
        {
            return std::ranges::all_of(hooks, [](SafetyHookInline* hook) { return hook->enable().has_value(); });
        }

        bool Install()
        {
            Mono::Image* scripts = Mono::FindImage("Assembly-CSharp");
            const auto find = [&](const char* name) { return Mono::api.class_from_name(scripts, "Home", name); };
            Mono::Class* manager = find("MainManager");
            Mono::Class* controller = find("CameraController");
            Mono::Class* mirror = find("MirrorArea");
            Mono::Class* menu = find("ResolutionMenuController");
            if (!Engine::Resolve()
                || !Mono::FindField(mainCamera, manager, "m_MainCamera")
                || !Mono::FindField(controllerCamera, controller, "<Camera>k__BackingField")
                || !HookCode(setResolutionHook, reinterpret_cast<void*>(Engine::setResolution), "SetResolution", SetResolution)
                || !Hook(cameraRectHook, find("GameUtils"), "ComputeCameraRect", 0, ComputeCameraRect)
                || !Hook(managerUpdateHook, manager, "Update", 0, ManagerUpdate)
                || !Hook(cameraUpdateHook, controller, "LateUpdate", 0, CameraUpdate)
                || !Hook(activateSettingsHook, controller, "OnActivateSettings", 6, ActivateSettings)
                || !Hook(pointOnCameraHook, controller, "IsPointOnCamera", 3, IsPointOnCamera)
                || !Enable({ &setResolutionHook, &cameraRectHook, &cameraUpdateHook, &activateSettingsHook, &pointOnCameraHook,
                    &managerUpdateHook }))
                return false;
            if (!HookCode(setScreenModeHook, reinterpret_cast<void*>(Engine::setScreenMode), "set_fullScreenMode", SetScreenMode)
                || !Enable({ &setScreenModeHook }))
                SPDLOG_ERROR("The full screen switch in the game is not handled.");
            interfaceReady = Interface::Resolve() && Mono::FindField(hudCamera, manager, "m_GUICamera");
            if (!interfaceReady || !Hook(menuEnableHook, find("BaseMenuController"), "OnEnable", 0, MenuEnable)
                || !Enable({ &menuEnableHook }))
                SPDLOG_ERROR("Menus and HUD keep the 16:9 layout.");
            if (!Mono::FindField(mirrorCamera, mirror, "MirrorCamera")
                || !Hook(mirrorUpdateHook, mirror, "Update", 0, MirrorUpdate) || !Enable({ &mirrorUpdateHook }))
                SPDLOG_ERROR("Water reflections keep the 16:9 view.");
            if (!Hook(buttonPressedHook, Mono::FindMethod(find("CustomInputManager"), ":IsButtonJustPressed(int)"),
                    "IsButtonJustPressed", IsButtonJustPressed)
                || !Hook(logoUpdateHook, find("SkipLogoAction"), "OnUpdate", 0, LogoUpdate)
                || !Enable({ &buttonPressedHook, &logoUpdateHook }))
                SPDLOG_ERROR("The startup logos are not skipped.");
            if (!Hook(allowedShapeHook, menu, "IsAllowedAspectRatio", 2, IsAllowedShape)
                || !Hook(currentResolutionHook, menu, "IsCurrentResolution", 1, IsCurrentResolution)
                || !Enable({ &allowedShapeHook, &currentResolutionHook }))
                SPDLOG_ERROR("The resolution menu only lists 16:9 sizes.");
            return true;
        }
    }

    bool IsGameProcess()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return _wcsicmp(std::filesystem::path(path).filename().c_str(), L"Neva.exe") == 0;
    }

    bool OpenLog(const std::filesystem::path& folder)
    {
        try
        {
            spdlog::set_default_logger(spdlog::rotating_logger_mt(sFixName, (folder / (sFixName + ".log")).string(), 1024 * 1024, 1));
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
            return true;
        }
        catch (const spdlog::spdlog_ex&)
        {
            return false;
        }
    }

    bool WaitForScripts()
    {
        constexpr int attempts = 3000;
        constexpr DWORD pause = 10;
        HMODULE mono = nullptr;
        for (int attempt = 0; attempt < attempts; ++attempt, Sleep(pause))
        {
            if (!mono && (mono = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !Mono::Load(mono))
                return false;
            if (mono && Mono::api.get_root_domain() && Mono::FindImage("Assembly-CSharp") && Display::GameWindow())
                return true;
        }
        SPDLOG_ERROR("Game scripts not loaded after 30 seconds.");
        return false;
    }

    DWORD WINAPI Main(void*)
    {
        if (!WaitForScripts())
            return 1;
        void* thread = Mono::api.thread_attach(Mono::api.get_root_domain());
        const bool installed = Game::Install();
        Mono::api.thread_detach(thread);
        SPDLOG_INFO("{}", installed ? "Hooks installed." : "Unsupported game version, nothing is changed.");
        return installed ? 0 : 1;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    if (!IsGameProcess())
        return TRUE;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    const auto folder = std::filesystem::path(path).parent_path();
    if (!OpenLog(folder))
        return TRUE;
    iniPath = folder / (sFixName + ".ini");
    SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
    Config::Read();
    Display::BecomeDpiAware();
    Display::screen = { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    Display::Choose();
    SPDLOG_INFO("Screen {}x{}", Display::screen.width, Display::screen.height);
    if (const HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
