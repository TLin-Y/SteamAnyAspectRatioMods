#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;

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

    struct Color
    {
        float r, g, b, a;
    };

    namespace Config
    {
        bool enabled = true;
        int width = 0;
        int height = 0;
        bool fillsScreen = false;
        float fov = 1.0f;
        bool fitLevel = true;
        bool blackBorders = true;
        bool mapFix = true;
        bool hudFix = true;
    }

    namespace Mono
    {
        using Domain = void;
        using Assembly = void;
        using Image = void;
        using Class = void;
        using Method = void;
        using Field = void;
        using Object = void;
        using Thread = void;

        struct Api
        {
            Domain* (*get_root_domain)();
            Thread* (*thread_attach)(Domain*);
            void (*thread_detach)(Thread*);
            void (*assembly_foreach)(void (*)(Assembly*, void*), void*);
            Image* (*assembly_get_image)(Assembly*);
            const char* (*image_get_name)(Image*);
            Class* (*class_from_name)(Image*, const char*, const char*);
            Class* (*class_get_parent)(Class*);
            Method* (*class_get_method_from_name)(Class*, const char*, int);
            Field* (*class_get_field_from_name)(Class*, const char*);
            std::uint32_t (*field_get_offset)(Field*);
            void* (*compile_method)(Method*);
            Object* (*runtime_invoke)(Method*, void*, void**, Object**);
            void* (*object_unbox)(Object*);
            void* (*class_get_type)(Class*);
            Object* (*type_get_object)(Domain*, void*);
            Class* (*object_get_class)(Object*);
            std::uint32_t (*gchandle_new)(Object*, int);
            void (*gchandle_free)(std::uint32_t);
        } api{};

        constexpr std::size_t arrayLengthOffset = 0x18;
        constexpr std::size_t arrayDataOffset = 0x20;

        bool Load(HMODULE module)
        {
            bool ok = true;
            auto bind = [&](auto& slot, const char* name) {
                slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(GetProcAddress(module, name));
                if (!slot)
                {
                    SPDLOG_ERROR("mono.dll export missing: {}", name);
                    ok = false;
                }
            };
            bind(api.get_root_domain, "mono_get_root_domain");
            bind(api.thread_attach, "mono_thread_attach");
            bind(api.thread_detach, "mono_thread_detach");
            bind(api.assembly_foreach, "mono_assembly_foreach");
            bind(api.assembly_get_image, "mono_assembly_get_image");
            bind(api.image_get_name, "mono_image_get_name");
            bind(api.class_from_name, "mono_class_from_name");
            bind(api.class_get_parent, "mono_class_get_parent");
            bind(api.class_get_method_from_name, "mono_class_get_method_from_name");
            bind(api.class_get_field_from_name, "mono_class_get_field_from_name");
            bind(api.field_get_offset, "mono_field_get_offset");
            bind(api.compile_method, "mono_compile_method");
            bind(api.runtime_invoke, "mono_runtime_invoke");
            bind(api.object_unbox, "mono_object_unbox");
            bind(api.class_get_type, "mono_class_get_type");
            bind(api.type_get_object, "mono_type_get_object");
            bind(api.object_get_class, "mono_object_get_class");
            bind(api.gchandle_new, "mono_gchandle_new");
            bind(api.gchandle_free, "mono_gchandle_free");
            return ok;
        }

        Image* FindImage(const char* name)
        {
            struct Search
            {
                const char* name;
                Image* found;
            } search{ name, nullptr };
            api.assembly_foreach([](Assembly* assembly, void* data) {
                auto* s = static_cast<Search*>(data);
                Image* image = api.assembly_get_image(assembly);
                const char* imageName = image ? api.image_get_name(image) : nullptr;
                if (!s->found && imageName && std::strcmp(imageName, s->name) == 0)
                    s->found = image;
            }, &search);
            return search.found;
        }

        Method* FindMethod(Class* cls, const char* name, int argc)
        {
            for (Class* current = cls; current; current = api.class_get_parent(current))
                if (Method* method = api.class_get_method_from_name(current, name, argc))
                    return method;
            return nullptr;
        }

        Object* TypeObject(Class* cls)
        {
            return cls ? api.type_get_object(api.get_root_domain(), api.class_get_type(cls)) : nullptr;
        }

        std::optional<std::uint32_t> FieldOffset(Class* cls, const char* name)
        {
            Field* field = cls ? api.class_get_field_from_name(cls, name) : nullptr;
            if (!field)
                return std::nullopt;
            return api.field_get_offset(field);
        }

        Object* Invoke(Method* method, void* self, void** args = nullptr)
        {
            Object* exception = nullptr;
            Object* result = api.runtime_invoke(method, self, args, &exception);
            return exception ? nullptr : result;
        }

        template <typename T>
        std::optional<T> InvokeValue(Method* method, void* self, void** args = nullptr)
        {
            Object* boxed = Invoke(method, self, args);
            if (!boxed)
                return std::nullopt;
            T value{};
            std::memcpy(&value, api.object_unbox(boxed), sizeof(T));
            return value;
        }

        template <typename T>
        T& FieldAt(Object* object, std::uint32_t offset)
        {
            return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
        }

        std::size_t ArrayLength(Object* array)
        {
            return array ? FieldAt<std::size_t>(array, arrayLengthOffset) : 0;
        }
    }

    namespace Unity
    {
        Mono::Method* screenFullScreen = nullptr;
        Mono::Method* screenSetResolution = nullptr;
        Mono::Method* getComponent = nullptr;
        Mono::Method* cameraGetRect = nullptr;
        Mono::Method* cameraSetRect = nullptr;
        Mono::Method* cameraOrthographic = nullptr;
        Mono::Method* cameraGetOrthoSize = nullptr;
        Mono::Method* cameraSetOrthoSize = nullptr;
        Mono::Method* cameraSetBackground = nullptr;
        Mono::Method* edgeGetPoints = nullptr;
        Mono::Method* componentTransform = nullptr;
        Mono::Method* transformGetPosition = nullptr;
        Mono::Method* edgeSetPoints = nullptr;
        Mono::Method* screenWidth = nullptr;
        Mono::Method* screenHeight = nullptr;
        Mono::Method* findObjectsOfType = nullptr;
        Mono::Method* transformSetPosition = nullptr;
        Mono::Method* transformGetLocalScale = nullptr;
        Mono::Method* transformSetLocalScale = nullptr;
        Mono::Method* canvasRenderMode = nullptr;
        Mono::Method* canvasWorldCamera = nullptr;
        Mono::Method* canvasIsRoot = nullptr;
        Mono::Object* canvasType = nullptr;

        struct ScreenSize
        {
            int width;
            int height;
        };

        bool Resolve()
        {
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Image* ui = Mono::FindImage("UnityEngine.UI");
            Mono::Image* physics = Mono::FindImage("UnityEngine.Physics2DModule");
            Mono::Image* uiModule = Mono::FindImage("UnityEngine.UIModule");
            if (!core || !ui || !physics || !uiModule)
                return false;
            Mono::Class* screen = Mono::api.class_from_name(core, "UnityEngine", "Screen");
            Mono::Class* component = Mono::api.class_from_name(core, "UnityEngine", "Component");
            Mono::Class* camera = Mono::api.class_from_name(core, "UnityEngine", "Camera");
            Mono::Class* edge = Mono::api.class_from_name(physics, "UnityEngine", "EdgeCollider2D");
            Mono::Class* transform = Mono::api.class_from_name(core, "UnityEngine", "Transform");
            Mono::Class* object = Mono::api.class_from_name(core, "UnityEngine", "Object");
            Mono::Class* canvas = Mono::api.class_from_name(uiModule, "UnityEngine", "Canvas");
            if (!screen || !component || !camera || !edge || !transform || !object || !canvas)
                return false;
            screenWidth = Mono::FindMethod(screen, "get_width", 0);
            screenHeight = Mono::FindMethod(screen, "get_height", 0);
            findObjectsOfType = Mono::FindMethod(object, "FindObjectsOfType", 1);
            transformSetPosition = Mono::FindMethod(transform, "set_position", 1);
            transformGetLocalScale = Mono::FindMethod(transform, "get_localScale", 0);
            transformSetLocalScale = Mono::FindMethod(transform, "set_localScale", 1);
            canvasRenderMode = Mono::FindMethod(canvas, "get_renderMode", 0);
            canvasWorldCamera = Mono::FindMethod(canvas, "get_worldCamera", 0);
            canvasIsRoot = Mono::FindMethod(canvas, "get_isRootCanvas", 0);
            canvasType = Mono::TypeObject(canvas);
            screenFullScreen = Mono::FindMethod(screen, "get_fullScreen", 0);
            screenSetResolution = Mono::FindMethod(screen, "SetResolution", 3);
            getComponent = Mono::FindMethod(component, "GetComponent", 1);
            cameraGetRect = Mono::FindMethod(camera, "get_rect", 0);
            cameraSetRect = Mono::FindMethod(camera, "set_rect", 1);
            cameraOrthographic = Mono::FindMethod(camera, "get_orthographic", 0);
            cameraGetOrthoSize = Mono::FindMethod(camera, "get_orthographicSize", 0);
            cameraSetOrthoSize = Mono::FindMethod(camera, "set_orthographicSize", 1);
            cameraSetBackground = Mono::FindMethod(camera, "set_backgroundColor", 1);
            edgeGetPoints = Mono::FindMethod(edge, "get_points", 0);
            componentTransform = Mono::FindMethod(component, "get_transform", 0);
            transformGetPosition = Mono::FindMethod(transform, "get_position", 0);
            edgeSetPoints = Mono::FindMethod(edge, "set_points", 1);
            return screenWidth && screenHeight && findObjectsOfType && transformSetPosition && transformGetLocalScale &&
                transformSetLocalScale && canvasRenderMode && canvasWorldCamera && canvasIsRoot && canvasType && componentTransform && transformGetPosition && edgeGetPoints && edgeSetPoints && screenFullScreen && screenSetResolution && getComponent &&
                cameraGetRect && cameraSetRect && cameraOrthographic && cameraGetOrthoSize &&
                cameraSetOrthoSize && cameraSetBackground;
        }

        float ScreenAspect()
        {
            const auto width = Mono::InvokeValue<int>(screenWidth, nullptr);
            const auto height = Mono::InvokeValue<int>(screenHeight, nullptr);
            return width && height && *height > 0 ? static_cast<float>(*width) / static_cast<float>(*height) : 0.0f;
        }
    }

    namespace View
    {
        constexpr float nativeAspect = 16.0f / 9.0f;
        constexpr float overscanStep = 0.1f;

        float NarrowScale(float aspect)
        {
            return aspect > 0.0f ? std::max(1.0f, nativeAspect / aspect) : 1.0f;
        }

        Vector2 GameViewScale(float aspect)
        {
            const float vertical = NarrowScale(aspect) * Config::fov;
            return { vertical * aspect / nativeAspect, vertical };
        }

        Rect FullRect(float overscan)
        {
            const float size = 1.0f - overscanStep * overscan;
            const float offset = 0.5f * (1.0f - size);
            return { offset, offset, size, size };
        }

        Rect LayoutRect(float aspect, float overscan)
        {
            if (!Config::hudFix || !(aspect > nativeAspect))
                return FullRect(overscan);
            const float size = 1.0f - overscanStep * overscan;
            const float width = size * nativeAspect / aspect;
            return { 0.5f * (1.0f - width), 0.5f * (1.0f - size), width, size };
        }
    }

    namespace Window
    {
        HWND Find()
        {
            HWND found = nullptr;
            EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) {
                wchar_t name[64]{};
                GetClassNameW(hwnd, name, 64);
                if (std::wcscmp(name, L"UnityWndClass") != 0)
                    return TRUE;
                *reinterpret_cast<HWND*>(data) = hwnd;
                return FALSE;
            }, reinterpret_cast<LPARAM>(&found));
            return found;
        }

        Unity::ScreenSize FitMonitor(Unity::ScreenSize size)
        {
            HWND window = Find();
            HMONITOR monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY)
                                      : MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO info{ sizeof(info) };
            if (!GetMonitorInfoW(monitor, &info))
                return size;
            const int monitorWidth = info.rcMonitor.right - info.rcMonitor.left;
            const int monitorHeight = info.rcMonitor.bottom - info.rcMonitor.top;
            const double scale = std::min({ 1.0, static_cast<double>(monitorWidth) / size.width,
                static_cast<double>(monitorHeight) / size.height });
            return { static_cast<int>(size.width * scale), static_cast<int>(size.height * scale) };
        }
    }

    namespace Game
    {
        Mono::Object* cupheadCameraType = nullptr;
        Mono::Object* gameCameraType = nullptr;
        Mono::Object* levelCameraType = nullptr;
        Mono::Method* settingsData = nullptr;
        std::uint32_t settingsOverscan = 0;
        std::uint32_t cupheadCameraField = 0;

        SafetyHookInline updateRectHook;
        SafetyHookInline canvasUpdateHook;
        SafetyHookInline preCullHook;
        SafetyHookInline postRenderHook;
        SafetyHookInline startupSettingsHook;
        SafetyHookInline levelInitHook;
        SafetyHookInline mapUpdateHook;
        SafetyHookInline mapCollidersHook;

        Mono::Method* cameraWidth = nullptr;
        Mono::Method* cameraHeight = nullptr;
        Mono::Method* cameraBounds = nullptr;
        Mono::Method* pathLerp = nullptr;

        struct
        {
            std::uint32_t left, right, bottom, top, mode, path;
        } levelLimits{};

        struct
        {
            std::uint32_t properties, offset, bounds;
            std::uint32_t left, right, top, bottom;
            std::uint32_t edge, secretEdge;
        } mapCamera{};

        class Pin
        {
        public:
            explicit Pin(Mono::Object* object) : handle(Mono::api.gchandle_new(object, 0)) {}
            Pin(Pin&& other) noexcept : handle(std::exchange(other.handle, 0)) {}
            Pin(const Pin&) = delete;
            Pin& operator=(const Pin&) = delete;
            ~Pin()
            {
                if (handle)
                    Mono::api.gchandle_free(handle);
            }

        private:
            std::uint32_t handle;
        };

        struct CameraState
        {
            Pin pin;
            std::optional<float> ortho;
            std::optional<Vector3> position;
            std::optional<Rect> rect;
        };

        struct CanvasState
        {
            Pin pin;
            Mono::Object* transform;
            Vector3 position;
            Vector3 scale;
            Vector3 appliedPosition;
            Vector3 appliedScale;
        };

        struct PendingRect
        {
            Pin pin;
            Mono::Object* camera;
            Rect rect;
        };

        std::unordered_map<Mono::Object*, CameraState> cameraStates;
        std::vector<CanvasState> canvasStates;
        std::vector<PendingRect> pendingRects;
        std::unordered_set<Mono::Object*> layoutCameras;

        constexpr int screenSpaceCamera = 1;
        constexpr float unbounded = 1e30f;
        constexpr int platformingMode = 3;
        constexpr int pathMode = 4;

        struct
        {
            Mono::Object* camera;
            float startX;
            std::optional<std::pair<float, float>> path;
        } levelView{};

        bool operator==(const Vector3& a, const Vector3& b)
        {
            return a.x == b.x && a.y == b.y && a.z == b.z;
        }

        template <typename T>
        void Set(Mono::Method* setter, Mono::Object* object, T value)
        {
            void* args[] = { &value };
            Mono::Invoke(setter, object, args);
        }

        Mono::Object* ArrayItem(Mono::Object* array, std::size_t index)
        {
            return reinterpret_cast<Mono::Object**>(static_cast<std::uint8_t*>(array) + Mono::arrayDataOffset)[index];
        }

        Mono::Object* Transform(Mono::Object* component)
        {
            return Mono::Invoke(Unity::componentTransform, component);
        }

        std::optional<Vector3> Position(Mono::Object* component)
        {
            Mono::Object* transform = Transform(component);
            return transform ? Mono::InvokeValue<Vector3>(Unity::transformGetPosition, transform) : std::nullopt;
        }

        Mono::Object* Component(Mono::Object* component, Mono::Object* type)
        {
            void* args[] = { type };
            return Mono::Invoke(Unity::getComponent, component, args);
        }

        float Overscan()
        {
            Mono::Object* data = Mono::Invoke(settingsData, nullptr);
            return data ? std::clamp(Mono::FieldAt<float>(data, settingsOverscan), 0.0f, 1.0f) : 0.0f;
        }

        Vector2 ViewScale()
        {
            return View::GameViewScale(Unity::ScreenAspect());
        }

        void RestoreRects()
        {
            for (auto& pending : pendingRects)
                Set(Unity::cameraSetRect, pending.camera, pending.rect);
            pendingRects.clear();
        }

        void UpdateRect(Mono::Object* cupheadCamera)
        {
            RestoreRects();
            Mono::Object* camera = Mono::FieldAt<Mono::Object*>(cupheadCamera, cupheadCameraField);
            const auto rect = camera ? Mono::InvokeValue<Rect>(Unity::cameraGetRect, camera) : std::nullopt;
            const Rect layout = View::LayoutRect(Unity::ScreenAspect(), Overscan());
            if (rect && *rect == layout && !layoutCameras.insert(camera).second)
                return;
            updateRectHook.call<void>(cupheadCamera);
            if (camera)
                Set(Unity::cameraSetRect, camera, layout);
        }

        std::optional<std::pair<float, float>> PathRange(Mono::Object* levelCamera)
        {
            Mono::Object* path = Mono::FieldAt<Mono::Object*>(levelCamera, levelLimits.path);
            float first = 0.0f;
            float last = 1.0f;
            void* firstArgs[] = { &first };
            void* lastArgs[] = { &last };
            const auto a = path ? Mono::InvokeValue<Vector3>(pathLerp, path, firstArgs) : std::nullopt;
            const auto b = path ? Mono::InvokeValue<Vector3>(pathLerp, path, lastArgs) : std::nullopt;
            if (!a || !b)
                return std::nullopt;
            return std::pair{ std::min(a->x, b->x), std::max(a->x, b->x) };
        }

        float FitView(float center, float low, float high, float extra)
        {
            if (!(extra > 0.0f))
                return center;
            const bool hasLow = std::fabs(low) < unbounded;
            const bool hasHigh = std::fabs(high) < unbounded;
            if (hasLow && hasHigh && low + extra > high - extra)
                return 0.5f * (low + high);
            if (hasLow)
                center = std::max(center, low + extra);
            if (hasHigh)
                center = std::min(center, high - extra);
            return center;
        }

        Vector2 LevelShift(Mono::Object* camera, Vector3 position)
        {
            Mono::Object* levelCamera = Config::fitLevel ? Component(camera, levelCameraType) : nullptr;
            const auto width = levelCamera ? Mono::InvokeValue<float>(cameraWidth, levelCamera) : std::nullopt;
            const auto height = width ? Mono::InvokeValue<float>(cameraHeight, levelCamera) : std::nullopt;
            if (!height)
                return {};
            const int mode = Mono::FieldAt<int>(levelCamera, levelLimits.mode);
            if (levelView.camera != levelCamera)
                levelView = { levelCamera, position.x, mode == pathMode ? PathRange(levelCamera) : std::nullopt };
            const Vector2 scale = ViewScale();
            const float extraX = *width * (scale.x - 1.0f);
            const float extraY = *height * (scale.y - 1.0f);
            if (mode == pathMode)
                return { levelView.path ? FitView(position.x, levelView.path->first, levelView.path->second, extraX) - position.x : 0.0f, 0.0f };
            float left = Mono::FieldAt<float>(levelCamera, levelLimits.left);
            if (mode == platformingMode)
                left = std::fabs(left) < unbounded ? std::max(left, levelView.startX) : levelView.startX;
            return { FitView(position.x, left, Mono::FieldAt<float>(levelCamera, levelLimits.right), extraX) - position.x,
                FitView(position.y, Mono::FieldAt<float>(levelCamera, levelLimits.bottom), Mono::FieldAt<float>(levelCamera, levelLimits.top), extraY) - position.y };
        }

        void FollowView(Mono::Object* camera, Vector3 center, float zoom, Vector2 shift)
        {
            void* args[] = { Unity::canvasType };
            Mono::Object* canvases = Mono::Invoke(Unity::findObjectsOfType, nullptr, args);
            for (std::size_t i = 0; i < Mono::ArrayLength(canvases); ++i)
            {
                Mono::Object* canvas = ArrayItem(canvases, i);
                if (!Mono::InvokeValue<bool>(Unity::canvasIsRoot, canvas).value_or(false) ||
                    Mono::InvokeValue<int>(Unity::canvasRenderMode, canvas).value_or(0) != screenSpaceCamera ||
                    Mono::Invoke(Unity::canvasWorldCamera, canvas) != camera)
                    continue;
                Mono::Object* transform = Transform(canvas);
                const auto position = transform ? Mono::InvokeValue<Vector3>(Unity::transformGetPosition, transform) : std::nullopt;
                const auto scale = position ? Mono::InvokeValue<Vector3>(Unity::transformGetLocalScale, transform) : std::nullopt;
                if (!scale)
                    continue;
                const Vector3 movedPosition{ center.x + shift.x + (position->x - center.x) * zoom, center.y + shift.y + (position->y - center.y) * zoom, position->z };
                const Vector3 movedScale{ scale->x * zoom, scale->y * zoom, scale->z * zoom };
                Set(Unity::transformSetPosition, transform, movedPosition);
                Set(Unity::transformSetLocalScale, transform, movedScale);
                canvasStates.push_back({ Pin(transform), transform, *position, *scale, movedPosition, movedScale });
            }
        }

        void PrepareCamera(Mono::Object* camera)
        {
            const auto position = Position(camera);
            const float size = Mono::InvokeValue<float>(Unity::cameraGetOrthoSize, camera).value_or(0.0f);
            const auto rect = Mono::InvokeValue<Rect>(Unity::cameraGetRect, camera);
            if (!position || !rect || !(size > 0.0f))
                return;
            const bool game = Component(camera, gameCameraType) != nullptr;
            const float zoom = View::NarrowScale(Unity::ScreenAspect()) * (game ? Config::fov : 1.0f);
            const Vector2 shift = game ? LevelShift(camera, *position) : Vector2{};
            const Rect full = View::FullRect(Overscan());
            CameraState state{ Pin(camera) };
            if (zoom != 1.0f)
            {
                if (game && zoom > 1.0f && Config::blackBorders)
                    Set(Unity::cameraSetBackground, camera, Color{ 0.0f, 0.0f, 0.0f, 1.0f });
                Set(Unity::cameraSetOrthoSize, camera, size * zoom);
                state.ortho = size;
            }
            if (shift.x != 0.0f || shift.y != 0.0f)
            {
                Set(Unity::transformSetPosition, Transform(camera), Vector3{ position->x + shift.x, position->y + shift.y, position->z });
                state.position = *position;
            }
            if (!(*rect == full))
            {
                Set(Unity::cameraSetRect, camera, full);
                state.rect = *rect;
            }
            if (state.ortho || state.position)
                FollowView(camera, *position, zoom, shift);
            if (state.ortho || state.position || state.rect)
                cameraStates.emplace(camera, std::move(state));
        }

        void Restore(Mono::Object* camera, CameraState& state)
        {
            if (state.position)
                Set(Unity::transformSetPosition, Transform(camera), *state.position);
            if (state.ortho)
                Set(Unity::cameraSetOrthoSize, camera, *state.ortho);
            if (state.rect)
                pendingRects.push_back({ Pin(camera), camera, *state.rect });
        }

        void CanvasUpdate()
        {
            for (auto& [camera, state] : cameraStates)
                Restore(camera, state);
            cameraStates.clear();
            RestoreRects();
            for (const auto& canvas : canvasStates)
            {
                const auto position = Mono::InvokeValue<Vector3>(Unity::transformGetPosition, canvas.transform);
                const auto scale = Mono::InvokeValue<Vector3>(Unity::transformGetLocalScale, canvas.transform);
                if (position && scale && *position == canvas.appliedPosition && *scale == canvas.appliedScale)
                {
                    Set(Unity::transformSetPosition, canvas.transform, canvas.position);
                    Set(Unity::transformSetLocalScale, canvas.transform, canvas.scale);
                }
            }
            canvasStates.clear();
            void* args[] = { cupheadCameraType };
            Mono::Object* cameras = Mono::Invoke(Unity::findObjectsOfType, nullptr, args);
            for (std::size_t i = 0; i < Mono::ArrayLength(cameras); ++i)
            {
                Mono::Object* camera = Mono::FieldAt<Mono::Object*>(ArrayItem(cameras, i), cupheadCameraField);
                if (camera && !cameraStates.contains(camera) && Mono::InvokeValue<bool>(Unity::cameraOrthographic, camera).value_or(false))
                    PrepareCamera(camera);
            }
            canvasUpdateHook.call<void>();
        }

        void PreCull(Mono::Object* camera)
        {
            RestoreRects();
            preCullHook.call<void>(camera);
        }

        void PostRender(Mono::Object* camera)
        {
            postRenderHook.call<void>(camera);
            const auto found = cameraStates.find(camera);
            if (found == cameraStates.end())
                return;
            Restore(camera, found->second);
            cameraStates.erase(found);
        }

        void LevelInit(Mono::Object* levelCamera, Mono::Object* properties)
        {
            levelView = {};
            levelInitHook.call<void>(levelCamera, properties);
        }

        void MapUpdate(Mono::Object* mapCameraObject)
        {
            Mono::Object* properties = Mono::FieldAt<Mono::Object*>(mapCameraObject, mapCamera.properties);
            if (properties && !mapCamera.bounds)
                mapCamera.bounds = Mono::FieldOffset(Mono::api.object_get_class(properties), "bounds").value_or(0);
            Mono::Object* bounds = properties && mapCamera.bounds ? Mono::FieldAt<Mono::Object*>(properties, mapCamera.bounds) : nullptr;
            const auto view = bounds ? Mono::InvokeValue<Rect>(cameraBounds, mapCameraObject) : std::nullopt;
            if (view)
            {
                const Vector2 scale = ViewScale();
                const float spanX = Mono::FieldAt<float>(bounds, mapCamera.right) - Mono::FieldAt<float>(bounds, mapCamera.left);
                const float spanY = Mono::FieldAt<float>(bounds, mapCamera.top) - Mono::FieldAt<float>(bounds, mapCamera.bottom);
                Vector2 offset{ 0.5f * view->width * scale.x, 0.5f * view->height * scale.y };
                if (spanX > 0.0f)
                    offset.x = std::min(offset.x, 0.5f * spanX);
                if (spanY > 0.0f)
                    offset.y = std::min(offset.y, 0.5f * spanY);
                Mono::FieldAt<Vector2>(mapCameraObject, mapCamera.offset) = offset;
            }
            mapUpdateHook.call<void>(mapCameraObject);
        }

        void MapColliders(Mono::Object* mapCameraObject)
        {
            mapCollidersHook.call<void>(mapCameraObject);
            const Vector2 scale = ViewScale();
            for (const std::uint32_t field : { mapCamera.edge, mapCamera.secretEdge })
            {
                Mono::Object* collider = Mono::FieldAt<Mono::Object*>(mapCameraObject, field);
                Mono::Object* points = collider ? Mono::Invoke(Unity::edgeGetPoints, collider) : nullptr;
                auto* data = points ? reinterpret_cast<Vector2*>(static_cast<std::uint8_t*>(points) + Mono::arrayDataOffset) : nullptr;
                for (std::size_t i = 0; i < Mono::ArrayLength(points); ++i)
                    data[i] = { data[i].x * scale.x, data[i].y * scale.y };
                if (points)
                {
                    void* args[] = { points };
                    Mono::Invoke(Unity::edgeSetPoints, collider, args);
                }
            }
        }

        void StartupSettings()
        {
            startupSettingsHook.call<void>();
            const auto size = Window::FitMonitor({ Config::width, Config::height });
            int width = size.width;
            int height = size.height;
            bool fullScreen = Config::fillsScreen || Mono::InvokeValue<bool>(Unity::screenFullScreen, nullptr).value_or(true);
            void* args[] = { &width, &height, &fullScreen };
            Mono::Invoke(Unity::screenSetResolution, nullptr, args);
            SPDLOG_INFO("Resolution set to {}x{}, fullscreen {}.", width, height, fullScreen);
        }

        std::vector<SafetyHookInline*> hooks;

        template <typename Detour>
        bool Hook(SafetyHookInline& hook, Mono::Class* cls, const char* name, int argc, Detour detour)
        {
            Mono::Method* method = cls ? Mono::FindMethod(cls, name, argc) : nullptr;
            void* code = method ? Mono::api.compile_method(method) : nullptr;
            if (!code)
            {
                SPDLOG_ERROR("Method not found: {}.", name);
                return false;
            }
            auto result = SafetyHookInline::create(code, detour, SafetyHookInline::StartDisabled);
            if (!result)
            {
                SPDLOG_ERROR("Cannot hook {}.", name);
                return false;
            }
            hook = std::move(*result);
            hooks.push_back(&hook);
            return true;
        }

        bool ResolveLevel(Mono::Image* image, Mono::Class* gameCamera)
        {
            Mono::Class* levelCamera = Mono::api.class_from_name(image, "", "CupheadLevelCamera");
            const auto left = Mono::FieldOffset(levelCamera, "<Left>k__BackingField");
            const auto right = Mono::FieldOffset(levelCamera, "<Right>k__BackingField");
            const auto bottom = Mono::FieldOffset(levelCamera, "<Bottom>k__BackingField");
            const auto top = Mono::FieldOffset(levelCamera, "<Top>k__BackingField");
            const auto mode = Mono::FieldOffset(levelCamera, "mode");
            const auto path = Mono::FieldOffset(levelCamera, "path");
            pathLerp = Mono::FindMethod(Mono::api.class_from_name(image, "", "VectorPath"), "Lerp", 1);
            cameraWidth = Mono::FindMethod(gameCamera, "get_Width", 0);
            cameraHeight = Mono::FindMethod(gameCamera, "get_Height", 0);
            levelCameraType = Mono::TypeObject(levelCamera);
            if (!left || !right || !bottom || !top || !mode || !path || !pathLerp || !cameraWidth || !cameraHeight || !levelCameraType)
                return false;
            levelLimits = { *left, *right, *bottom, *top, *mode, *path };
            return Hook(levelInitHook, levelCamera, "Init", 1, LevelInit);
        }

        bool ResolveMap(Mono::Image* image, Mono::Class* cupheadCamera)
        {
            Mono::Class* mapCameraClass = Mono::api.class_from_name(image, "", "CupheadMapCamera");
            Mono::Class* cupheadBounds = Mono::api.class_from_name(image, "", "CupheadBounds");
            const auto properties = Mono::FieldOffset(mapCameraClass, "properties");
            const auto offset = Mono::FieldOffset(mapCameraClass, "offset");
            const auto edge = Mono::FieldOffset(mapCameraClass, "edgeCollider");
            const auto secretEdge = Mono::FieldOffset(mapCameraClass, "secretPathEdgeCollider");
            const auto left = Mono::FieldOffset(cupheadBounds, "left");
            const auto right = Mono::FieldOffset(cupheadBounds, "right");
            const auto top = Mono::FieldOffset(cupheadBounds, "top");
            const auto bottom = Mono::FieldOffset(cupheadBounds, "bottom");
            cameraBounds = Mono::FindMethod(cupheadCamera, "get_Bounds", 0);
            if (!properties || !offset || !edge || !secretEdge || !left || !right || !top || !bottom || !cameraBounds)
                return false;
            mapCamera = { *properties, *offset, 0, *left, *right, *top, *bottom, *edge, *secretEdge };
            return Hook(mapUpdateHook, mapCameraClass, "Update", 0, MapUpdate) &&
                Hook(mapCollidersHook, mapCameraClass, "UpdateColliders", 0, MapColliders);
        }

        bool Install()
        {
            Mono::Image* image = Mono::FindImage("Assembly-CSharp");
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Image* uiModule = Mono::FindImage("UnityEngine.UIModule");
            Mono::Class* cupheadCamera = image ? Mono::api.class_from_name(image, "", "AbstractCupheadCamera") : nullptr;
            Mono::Class* gameCamera = image ? Mono::api.class_from_name(image, "", "AbstractCupheadGameCamera") : nullptr;
            Mono::Class* settings = image ? Mono::api.class_from_name(image, "", "SettingsData") : nullptr;
            Mono::Class* camera = core ? Mono::api.class_from_name(core, "UnityEngine", "Camera") : nullptr;
            Mono::Class* canvas = uiModule ? Mono::api.class_from_name(uiModule, "UnityEngine", "Canvas") : nullptr;
            const auto cameraField = Mono::FieldOffset(cupheadCamera, "_camera");
            const auto overscan = Mono::FieldOffset(settings, "overscan");
            settingsData = settings ? Mono::FindMethod(settings, "get_Data", 0) : nullptr;
            cupheadCameraType = Mono::TypeObject(cupheadCamera);
            gameCameraType = Mono::TypeObject(gameCamera);
            if (!cameraField || !overscan || !settingsData || !cupheadCameraType || !gameCameraType || !camera || !canvas || !Unity::Resolve())
            {
                SPDLOG_ERROR("Game or Unity types not found. No hooks installed.");
                return false;
            }
            cupheadCameraField = *cameraField;
            settingsOverscan = *overscan;
            const bool created = Hook(updateRectHook, cupheadCamera, "UpdateRect", 0, UpdateRect) &&
                Hook(canvasUpdateHook, canvas, "SendWillRenderCanvases", 0, CanvasUpdate) &&
                Hook(preCullHook, camera, "FireOnPreCull", 1, PreCull) &&
                Hook(postRenderHook, camera, "FireOnPostRender", 1, PostRender) &&
                (Config::width <= 0 || Config::height <= 0 || Hook(startupSettingsHook, settings, "ApplySettingsOnStartup", 0, StartupSettings)) &&
                (!Config::fitLevel || ResolveLevel(image, gameCamera)) &&
                (!Config::mapFix || ResolveMap(image, cupheadCamera));
            if (!created)
            {
                SPDLOG_ERROR("No hooks installed.");
                return false;
            }
            for (SafetyHookInline* hook : hooks)
                if (!hook->enable())
                {
                    SPDLOG_ERROR("Cannot enable hooks.");
                    return false;
                }
            SPDLOG_INFO("Hooks installed.");
            return true;
        }
    }

    bool RunningOnMac()
    {
        using GetHostVersion = void (*)(const char**, const char**);
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        auto getHostVersion = ntdll ? reinterpret_cast<GetHostVersion>(GetProcAddress(ntdll, "wine_get_host_version")) : nullptr;
        if (!getHostVersion)
            return false;
        const char* system = nullptr;
        const char* release = nullptr;
        getHostVersion(&system, &release);
        return system && std::strcmp(system, "Darwin") == 0;
    }

    bool ReadConfig(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        if (!file)
        {
            SPDLOG_INFO("No INI found: using defaults.");
            return true;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", Config::enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", Config::width);
        inipp::get_value(ini.sections["Resolution"], "Height", Config::height);
        inipp::get_value(ini.sections["View"], "FOV", Config::fov);
        inipp::get_value(ini.sections["View"], "FitLevel", Config::fitLevel);
        inipp::get_value(ini.sections["View"], "BlackBorders", Config::blackBorders);
        inipp::get_value(ini.sections["Map"], "MapFix", Config::mapFix);
        inipp::get_value(ini.sections["HUD"], "HUDFix", Config::hudFix);
        if (!(Config::fov >= 0.5f && Config::fov <= 2.0f))
        {
            SPDLOG_ERROR("Invalid [View] FOV {} (allowed 0.5 to 2.0).", Config::fov);
            return false;
        }
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        constexpr int useGameSize = 1;
        if (Config::width == useGameSize)
        {
            Config::width = Config::height = 0;
        }
        else if (Config::width <= 0 || Config::height <= 0)
        {
            Config::width = GetSystemMetrics(SM_CXSCREEN);
            Config::height = GetSystemMetrics(SM_CYSCREEN);
            Config::fillsScreen = true;
        }
        if (RunningOnMac())
        {
            Config::width = 0;
            Config::height = 0;
        }
        SPDLOG_INFO("Enabled={}, Resolution={}x{}, FOV={}, FitLevel={}, BlackBorders={}, MapFix={}, HUDFix={}", Config::enabled, Config::width, Config::height, Config::fov, Config::fitLevel, Config::blackBorders, Config::mapFix, Config::hudFix);
        return true;
    }

    bool Initialize()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(thisModule, modulePath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return false;
        const auto directory = std::filesystem::path(modulePath).parent_path();
        try
        {
            auto logger = spdlog::rotating_logger_mt(sFixName, (directory / (sFixName + ".log")).string(), 1024 * 1024, 1);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
        }
        catch (const spdlog::spdlog_ex& error)
        {
            OutputDebugStringA(error.what());
            return false;
        }
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        if (!ReadConfig(directory / (sFixName + ".ini")) || !Config::enabled)
            return true;

        HMODULE mono = nullptr;
        Mono::Domain* domain = nullptr;
        for (int attempt = 0; attempt < 3000 && !domain; ++attempt)
        {
            if (!mono && (mono = GetModuleHandleW(L"mono.dll")) && !Mono::Load(mono))
                return false;
            if (mono && Mono::api.get_root_domain() && Mono::FindImage("Assembly-CSharp") && Mono::FindImage("UnityEngine.UI"))
                domain = Mono::api.get_root_domain();
            else
                Sleep(10);
        }
        if (!domain)
        {
            SPDLOG_ERROR("Game scripts not loaded after 30 seconds. No hooks installed.");
            return false;
        }
        Mono::Thread* thread = Mono::api.thread_attach(domain);
        const bool installed = Game::Install();
        Mono::api.thread_detach(thread);
        return installed;
    }

    DWORD WINAPI Main(void*)
    {
        return Initialize() ? 0 : 1;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        if (const HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
