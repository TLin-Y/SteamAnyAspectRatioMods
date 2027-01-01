#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <string_view>
#include <unordered_map>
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

    namespace Config
    {
        bool enabled = true;
        int width = 0;
        int height = 0;
        bool fillsScreen = false;
        float fov = 1.0f;
        bool hudCentered = true;
        bool hudTransparent = true;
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
            Object* (*runtime_delegate_invoke)(Object*, void**, Object**);
            void* (*object_unbox)(Object*);
            void* (*class_get_type)(Class*);
            Object* (*type_get_object)(Domain*, void*);
            Class* (*object_get_class)(Object*);
            const char* (*class_get_name)(Class*);
            void* (*method_desc_new)(const char*, int);
            Method* (*method_desc_search_in_class)(void*, Class*);
            void (*method_desc_free)(void*);
            std::uint32_t (*gchandle_new_weakref)(Object*, int);
            Object* (*gchandle_get_target)(std::uint32_t);
            void (*gchandle_free)(std::uint32_t);
        } api{};

        constexpr std::size_t stringLengthOffset = 0x10;
        constexpr std::size_t stringCharsOffset = 0x14;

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
            bind(api.runtime_delegate_invoke, "mono_runtime_delegate_invoke");
            bind(api.object_unbox, "mono_object_unbox");
            bind(api.class_get_type, "mono_class_get_type");
            bind(api.type_get_object, "mono_type_get_object");
            bind(api.object_get_class, "mono_object_get_class");
            bind(api.class_get_name, "mono_class_get_name");
            bind(api.method_desc_new, "mono_method_desc_new");
            bind(api.method_desc_search_in_class, "mono_method_desc_search_in_class");
            bind(api.method_desc_free, "mono_method_desc_free");
            bind(api.gchandle_new_weakref, "mono_gchandle_new_weakref");
            bind(api.gchandle_get_target, "mono_gchandle_get_target");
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

        Method* FindMethod(Class* cls, const char* signature)
        {
            void* desc = cls ? api.method_desc_new(signature, 1) : nullptr;
            Method* method = desc ? api.method_desc_search_in_class(desc, cls) : nullptr;
            if (desc)
                api.method_desc_free(desc);
            return method;
        }

        bool DerivesFrom(Object* object, const char* className)
        {
            for (Class* cls = object ? api.object_get_class(object) : nullptr; cls; cls = api.class_get_parent(cls))
                if (std::strcmp(api.class_get_name(cls), className) == 0)
                    return true;
            return false;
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

        std::wstring_view Text(Object* string)
        {
            if (!string)
                return {};
            const auto* bytes = static_cast<const std::uint8_t*>(string);
            const auto length = *reinterpret_cast<const std::int32_t*>(bytes + stringLengthOffset);
            return { reinterpret_cast<const wchar_t*>(bytes + stringCharsOffset), static_cast<std::size_t>(std::max(length, 0)) };
        }

        template <typename T>
        T& FieldAt(Object* object, std::uint32_t offset)
        {
            return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
        }
    }

    namespace Unity
    {
        Mono::Method* screenWidth = nullptr;
        Mono::Method* screenHeight = nullptr;
        Mono::Method* objectName = nullptr;
        Mono::Method* getComponent = nullptr;
        Mono::Method* componentTransform = nullptr;
        Mono::Method* cameraMain = nullptr;
        Mono::Method* cameraOrthographic = nullptr;
        Mono::Method* cameraGetOrthoSize = nullptr;
        Mono::Method* cameraSetOrthoSize = nullptr;
        Mono::Method* cameraAspect = nullptr;
        Mono::Method* transformChildCount = nullptr;
        Mono::Method* transformGetChild = nullptr;
        Mono::Method* transformGetLocalScale = nullptr;
        Mono::Method* transformSetLocalScale = nullptr;
        Mono::Method* scalerGetReference = nullptr;
        Mono::Method* scalerSetReference = nullptr;
        Mono::Object* canvasScalerType = nullptr;
        Mono::Method* getComponentInChildren = nullptr;
        Mono::Method* rectSetAnchorMin = nullptr;
        Mono::Method* rectSetAnchorMax = nullptr;
        Mono::Method* rectSetSizeDelta = nullptr;
        Mono::Method* rectSetAnchoredPosition = nullptr;
        Mono::Method* rectGetAnchorMin = nullptr;
        Mono::Method* rectGetAnchorMax = nullptr;
        Mono::Method* behaviourSetEnabled = nullptr;
        Mono::Object* imageType = nullptr;

        struct ScreenSize
        {
            int width;
            int height;
        };

        std::optional<ScreenSize> Screen()
        {
            const auto width = Mono::InvokeValue<int>(screenWidth, nullptr);
            const auto height = Mono::InvokeValue<int>(screenHeight, nullptr);
            if (!width || !height || *width <= 0 || *height <= 0)
                return std::nullopt;
            return ScreenSize{ *width, *height };
        }

        std::wstring_view Name(Mono::Object* object)
        {
            return Mono::Text(Mono::Invoke(objectName, object));
        }

        bool Resolve()
        {
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Image* ui = Mono::FindImage("UnityEngine.UI");
            if (!core || !ui)
                return false;
            Mono::Class* screen = Mono::api.class_from_name(core, "UnityEngine", "Screen");
            Mono::Class* object = Mono::api.class_from_name(core, "UnityEngine", "Object");
            Mono::Class* component = Mono::api.class_from_name(core, "UnityEngine", "Component");
            Mono::Class* camera = Mono::api.class_from_name(core, "UnityEngine", "Camera");
            Mono::Class* transform = Mono::api.class_from_name(core, "UnityEngine", "Transform");
            Mono::Class* rect = Mono::api.class_from_name(core, "UnityEngine", "RectTransform");
            Mono::Class* scaler = Mono::api.class_from_name(ui, "UnityEngine.UI", "CanvasScaler");
            Mono::Class* behaviour = Mono::api.class_from_name(core, "UnityEngine", "Behaviour");
            Mono::Class* image = Mono::api.class_from_name(ui, "UnityEngine.UI", "Image");
            if (!screen || !object || !component || !camera || !transform || !rect || !scaler || !behaviour || !image)
                return false;
            screenWidth = Mono::FindMethod(screen, "get_width", 0);
            screenHeight = Mono::FindMethod(screen, "get_height", 0);
            objectName = Mono::FindMethod(object, "get_name", 0);
            getComponent = Mono::FindMethod(component, "GetComponent", 1);
            componentTransform = Mono::FindMethod(component, "get_transform", 0);
            cameraMain = Mono::FindMethod(camera, "get_main", 0);
            cameraOrthographic = Mono::FindMethod(camera, "get_orthographic", 0);
            cameraGetOrthoSize = Mono::FindMethod(camera, "get_orthographicSize", 0);
            cameraSetOrthoSize = Mono::FindMethod(camera, "set_orthographicSize", 1);
            cameraAspect = Mono::FindMethod(camera, "get_aspect", 0);
            transformChildCount = Mono::FindMethod(transform, "get_childCount", 0);
            transformGetChild = Mono::FindMethod(transform, "GetChild", 1);
            transformGetLocalScale = Mono::FindMethod(transform, "get_localScale", 0);
            transformSetLocalScale = Mono::FindMethod(transform, "set_localScale", 1);
            scalerGetReference = Mono::FindMethod(scaler, "get_referenceResolution", 0);
            scalerSetReference = Mono::FindMethod(scaler, "set_referenceResolution", 1);
            canvasScalerType = Mono::TypeObject(scaler);
            getComponentInChildren = Mono::FindMethod(component, "UnityEngine.Component:GetComponentInChildren(System.Type)");
            rectSetAnchorMin = Mono::FindMethod(rect, "set_anchorMin", 1);
            rectSetAnchorMax = Mono::FindMethod(rect, "set_anchorMax", 1);
            rectSetSizeDelta = Mono::FindMethod(rect, "set_sizeDelta", 1);
            rectSetAnchoredPosition = Mono::FindMethod(rect, "set_anchoredPosition", 1);
            rectGetAnchorMin = Mono::FindMethod(rect, "get_anchorMin", 0);
            rectGetAnchorMax = Mono::FindMethod(rect, "get_anchorMax", 0);
            behaviourSetEnabled = Mono::FindMethod(behaviour, "set_enabled", 1);
            imageType = Mono::TypeObject(image);
            return screenWidth && screenHeight && objectName && getComponent && componentTransform && cameraMain &&
                cameraOrthographic && cameraGetOrthoSize && cameraSetOrthoSize && cameraAspect && transformChildCount &&
                transformGetChild && transformGetLocalScale && transformSetLocalScale && scalerGetReference &&
                scalerSetReference && canvasScalerType && getComponentInChildren && rectSetAnchorMin && rectSetAnchorMax &&
                rectSetSizeDelta && rectSetAnchoredPosition && rectGetAnchorMin && rectGetAnchorMax &&
                behaviourSetEnabled && imageType;
        }
    }

    namespace View
    {
        constexpr float nativeAspect = 16.0f / 9.0f;
        constexpr float worldOrthoSize = 9.0f;
        constexpr float hudTiles = 2.0f;
        constexpr Vector2 nativeCanvas{ 640.0f, 360.0f };

        float Aspect(const Unity::ScreenSize& screen)
        {
            return static_cast<float>(screen.width) / screen.height;
        }

        float NarrowScale(const Unity::ScreenSize& screen)
        {
            return std::max(1.0f, nativeAspect / Aspect(screen));
        }

        float WorldScale(const Unity::ScreenSize& screen)
        {
            return NarrowScale(screen) * Config::fov;
        }

        float Coverage(const Unity::ScreenSize& screen)
        {
            return WorldScale(screen) * std::max(1.0f, Aspect(screen) / nativeAspect);
        }

        float HudInset(const Unity::ScreenSize& screen)
        {
            return Config::hudCentered ? 0.5f * (1.0f - std::min(1.0f, nativeAspect / Aspect(screen))) : 0.0f;
        }
    }

    namespace Game
    {
        struct
        {
            std::uint32_t currentResolution, currentRenderResolution, onResolutionUpdate;
        } resolutionManager{};
        std::uint32_t resizerCamera = 0;
        std::uint32_t uiCanvas = 0;
        struct
        {
            std::uint32_t camera, hudTileHeight;
        } retroCamera{};

        SafetyHookInline updateResolutionHook;
        SafetyHookInline managerUpdateHook;
        SafetyHookInline setScreenResolutionHook;
        SafetyHookInline resizeCameraHook;
        SafetyHookInline resizeCanvasHook;
        SafetyHookInline cameraBoundsHook;
        SafetyHookInline showViewHook;
        SafetyHookInline hudStartHook;
        std::uint32_t hudHandle = 0;
        float hudInset = -1.0f;
        Mono::Object* cinematicImageType = nullptr;
        bool fullRenderApplied = false;
        int frame = 0;

        struct OrthoState
        {
            float base;
            float applied;
        };
        std::unordered_map<Mono::Object*, OrthoState> orthoStates;

        struct ScaleState
        {
            Vector3 base;
            Vector3 applied;
            float coverage;
        };
        std::unordered_map<Mono::Object*, ScaleState> attachmentStates;

        void FillScreen(Mono::Object* manager)
        {
            const auto screen = Unity::Screen();
            if (!screen)
            {
                updateResolutionHook.call<void>(manager);
                return;
            }
            const Vector2 size{ static_cast<float>(screen->width), static_cast<float>(screen->height) };
            Mono::FieldAt<Vector2>(manager, resolutionManager.currentRenderResolution) = size;
            Mono::FieldAt<Vector2>(manager, resolutionManager.currentResolution) = size;
            SPDLOG_INFO("Render area: full screen {}x{}.", screen->width, screen->height);
            if (Mono::Object* callback = Mono::FieldAt<Mono::Object*>(manager, resolutionManager.onResolutionUpdate))
            {
                Mono::Object* exception = nullptr;
                Mono::api.runtime_delegate_invoke(callback, nullptr, &exception);
            }
        }

        bool IsScreenAttachment(std::wstring_view name)
        {
            return name.ends_with(L"MaskLayer") || name.find(L"RoomBackground") != std::wstring_view::npos;
        }

        void ScaleScreenAttachments(Mono::Object* camera, float coverage)
        {
            Mono::Object* transform = Mono::Invoke(Unity::componentTransform, camera);
            const int count = transform ? Mono::InvokeValue<int>(Unity::transformChildCount, transform).value_or(0) : 0;
            for (int i = 0; i < count; ++i)
            {
                int index = i;
                void* args[] = { &index };
                Mono::Object* child = Mono::Invoke(Unity::transformGetChild, transform, args);
                if (!child || !IsScreenAttachment(Unity::Name(child)))
                    continue;
                const auto scale = Mono::InvokeValue<Vector3>(Unity::transformGetLocalScale, child);
                if (!scale)
                    continue;
                ScaleState& state = attachmentStates[child];
                if (std::memcmp(&state.applied, &*scale, sizeof(Vector3)) != 0)
                    state.base = *scale;
                else if (state.coverage == coverage)
                    continue;
                Vector3 target{ state.base.x * coverage, state.base.y * coverage, state.base.z };
                void* setArgs[] = { &target };
                Mono::Invoke(Unity::transformSetLocalScale, child, setArgs);
                state.applied = Mono::InvokeValue<Vector3>(Unity::transformGetLocalScale, child).value_or(target);
                state.coverage = coverage;
            }
        }

        void LayoutHudChildren(Mono::Object* transform, float inset)
        {
            const int count = Mono::InvokeValue<int>(Unity::transformChildCount, transform).value_or(0);
            for (int i = 0; i < count; ++i)
            {
                int index = i;
                void* args[] = { &index };
                Mono::Object* child = Mono::Invoke(Unity::transformGetChild, transform, args);
                const auto anchorMin = child ? Mono::InvokeValue<Vector2>(Unity::rectGetAnchorMin, child) : std::nullopt;
                const auto anchorMax = child ? Mono::InvokeValue<Vector2>(Unity::rectGetAnchorMax, child) : std::nullopt;
                if (!anchorMin || !anchorMax)
                    continue;
                if (anchorMin->x == 0.0f && anchorMax->x == 1.0f)
                {
                    if (Config::hudTransparent)
                    {
                        void* imageArgs[] = { Unity::imageType };
                        if (Mono::Object* image = Mono::Invoke(Unity::getComponent, child, imageArgs))
                        {
                            bool enabled = false;
                            void* enableArgs[] = { &enabled };
                            Mono::Invoke(Unity::behaviourSetEnabled, image, enableArgs);
                        }
                    }
                    LayoutHudChildren(child, inset);
                }
                else if (anchorMin->x == anchorMax->x && anchorMin->x != 0.5f)
                {
                    const float x = anchorMin->x < 0.5f ? inset : 1.0f - inset;
                    Vector2 newMin{ x, anchorMin->y };
                    Vector2 newMax{ x, anchorMax->y };
                    void* minArgs[] = { &newMin };
                    void* maxArgs[] = { &newMax };
                    Mono::Invoke(Unity::rectSetAnchorMin, child, minArgs);
                    Mono::Invoke(Unity::rectSetAnchorMax, child, maxArgs);
                }
            }
        }

        void LayoutHud(Mono::Object* hud)
        {
            const auto screen = Unity::Screen();
            Mono::Object* transform = screen ? Mono::Invoke(Unity::componentTransform, hud) : nullptr;
            if (!transform)
                return;
            hudInset = View::HudInset(*screen);
            LayoutHudChildren(transform, hudInset);
        }

        void HudStart(Mono::Object* hud)
        {
            hudStartHook.call<void>(hud);
            if (hudHandle)
                Mono::api.gchandle_free(hudHandle);
            hudHandle = Mono::api.gchandle_new_weakref(hud, 0);
            LayoutHud(hud);
        }

        void UpdateResolution(Mono::Object* manager)
        {
            FillScreen(manager);
        }

        void ManagerUpdate(Mono::Object* manager)
        {
            if (!fullRenderApplied)
            {
                fullRenderApplied = true;
                FillScreen(manager);
            }
            if (++frame % 30 == 0)
                if (const auto screen = Unity::Screen())
                {
                    if (Mono::Object* camera = Mono::Invoke(Unity::cameraMain, nullptr))
                        ScaleScreenAttachments(camera, View::Coverage(*screen));
                    if (Mono::Object* hud = hudHandle ? Mono::api.gchandle_get_target(hudHandle) : nullptr)
                        if (View::HudInset(*screen) != hudInset)
                            LayoutHud(hud);
                }
            managerUpdateHook.call<void>(manager);
        }

        void SetScreenResolution(Mono::Object* manager, int width, int height, bool fullscreen)
        {
            if (Config::width > 0 && Config::height > 0)
            {
                width = Config::width;
                height = Config::height;
                fullscreen = fullscreen || Config::fillsScreen;
            }
            SPDLOG_INFO("Screen resolution {}x{}, fullscreen {}.", width, height, fullscreen);
            setScreenResolutionHook.call<void>(manager, width, height, fullscreen);
        }

        void ResizeCamera(Mono::Object* resizer, int width, int height)
        {
            resizeCameraHook.call<void>(resizer, width, height);
            Mono::Object* camera = Mono::FieldAt<Mono::Object*>(resizer, resizerCamera);
            const auto screen = Unity::Screen();
            if (!camera || !screen || !Mono::InvokeValue<bool>(Unity::cameraOrthographic, camera).value_or(false))
                return;
            const float size = Mono::InvokeValue<float>(Unity::cameraGetOrthoSize, camera).value_or(0.0f);
            if (!(size > 0.0f))
                return;
            OrthoState& state = orthoStates[camera];
            if (state.applied != size)
                state.base = size;
            if (std::fabs(state.base - View::worldOrthoSize) > 0.01f)
                return;
            float target = state.base * View::WorldScale(*screen);
            void* args[] = { &target };
            Mono::Invoke(Unity::cameraSetOrthoSize, camera, args);
            state.applied = Mono::InvokeValue<float>(Unity::cameraGetOrthoSize, camera).value_or(target);
            ScaleScreenAttachments(camera, View::Coverage(*screen));
        }

        void ResizeCanvas(Mono::Object* manager)
        {
            resizeCanvasHook.call<void>(manager);
            Mono::Object* canvas = Mono::FieldAt<Mono::Object*>(manager, uiCanvas);
            const auto screen = Unity::Screen();
            if (!canvas || !screen)
                return;
            void* args[] = { Unity::canvasScalerType };
            Mono::Object* scaler = Mono::Invoke(Unity::getComponent, canvas, args);
            auto reference = scaler ? Mono::InvokeValue<Vector2>(Unity::scalerGetReference, scaler) : std::nullopt;
            if (!reference)
                return;
            reference->y *= View::NarrowScale(*screen);
            void* setArgs[] = { &*reference };
            Mono::Invoke(Unity::scalerSetReference, scaler, setArgs);
        }

        void ChangeCameraBounds(Mono::Object* retro, float minX, float maxX, float minY, float maxY, bool instant, float speed)
        {
            Mono::Object* camera = Mono::FieldAt<Mono::Object*>(retro, retroCamera.camera);
            const auto screen = Unity::Screen();
            const auto ortho = camera ? Mono::InvokeValue<float>(Unity::cameraGetOrthoSize, camera) : std::nullopt;
            const auto aspect = camera ? Mono::InvokeValue<float>(Unity::cameraAspect, camera) : std::nullopt;
            if (screen && ortho && aspect && *ortho > 0.0f && *aspect > 0.0f)
            {
                const float gameHud = static_cast<float>(Mono::FieldAt<int>(retro, retroCamera.hudTileHeight));
                maxY += View::hudTiles * View::WorldScale(*screen) - gameHud;
                const float halfWidth = *ortho * *aspect;
                if (maxX - minX < 2.0f * halfWidth)
                {
                    const float center = 0.5f * (minX + maxX);
                    minX = center - halfWidth;
                    maxX = center + halfWidth;
                }
                if (maxY - minY + gameHud < 2.0f * *ortho)
                {
                    const float center = 0.5f * (minY + maxY + gameHud);
                    minY = center - *ortho;
                    maxY = center + *ortho - gameHud;
                }
            }
            cameraBoundsHook.call<void>(retro, minX, maxX, minY, maxY, instant, speed);
        }

        bool IsStoryView(Mono::Object* view)
        {
            if (Mono::DerivesFrom(view, "SlideshowScreen"))
                return true;
            void* args[] = { cinematicImageType };
            return cinematicImageType && Mono::Invoke(Unity::getComponentInChildren, view, args);
        }

        void BoxToNativeCanvas(Mono::Object* view)
        {
            Mono::Object* rect = Mono::Invoke(Unity::componentTransform, view);
            if (!rect)
                return;
            Vector2 center{ 0.5f, 0.5f };
            Vector2 size = View::nativeCanvas;
            Vector2 zero{ 0.0f, 0.0f };
            void* centerArgs[] = { &center };
            void* sizeArgs[] = { &size };
            void* zeroArgs[] = { &zero };
            Mono::Invoke(Unity::rectSetAnchorMin, rect, centerArgs);
            Mono::Invoke(Unity::rectSetAnchorMax, rect, centerArgs);
            Mono::Invoke(Unity::rectSetSizeDelta, rect, sizeArgs);
            Mono::Invoke(Unity::rectSetAnchoredPosition, rect, zeroArgs);
        }

        Mono::Object* ShowView(Mono::Object* manager, Mono::Object* type, int layer, Mono::Object* params, bool transitionIn, int updateMode)
        {
            Mono::Object* view = showViewHook.call<Mono::Object*>(manager, type, layer, params, transitionIn, updateMode);
            if (view && IsStoryView(view))
                BoxToNativeCanvas(view);
            return view;
        }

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
                SPDLOG_ERROR("Cannot hook {}: error {}.", name, static_cast<int>(result.error().type));
                return false;
            }
            hook = std::move(*result);
            return true;
        }

        bool ResolveFields(Mono::Class* manager, Mono::Class* resizer, Mono::Class* ui, Mono::Class* retro)
        {
            const auto current = Mono::FieldOffset(manager, "currentResolution");
            const auto render = Mono::FieldOffset(manager, "currentRenderResolution");
            const auto callback = Mono::FieldOffset(manager, "onResolutionUpdate");
            const auto cam = Mono::FieldOffset(resizer, "cam");
            const auto canvas = Mono::FieldOffset(ui, "canvasInstance");
            const auto retroCam = Mono::FieldOffset(retro, "camera");
            const auto hud = Mono::FieldOffset(retro, "hudTileHeight");
            if (!current || !render || !callback || !cam || !canvas || !retroCam || !hud)
                return false;
            resolutionManager = { *current, *render, *callback };
            resizerCamera = *cam;
            uiCanvas = *canvas;
            retroCamera = { *retroCam, *hud };
            return true;
        }

        bool Install()
        {
            Mono::Image* image = Mono::FindImage("Assembly-CSharp");
            Mono::Class* manager = image ? Mono::api.class_from_name(image, "", "ResolutionManager") : nullptr;
            Mono::Class* resizer = image ? Mono::api.class_from_name(image, "", "CameraResizer") : nullptr;
            Mono::Class* ui = image ? Mono::api.class_from_name(image, "", "UIManager") : nullptr;
            Mono::Class* retro = image ? Mono::api.class_from_name(image, "", "RetroCamera") : nullptr;
            Mono::Class* hud = image ? Mono::api.class_from_name(image, "", "InGameHud") : nullptr;
            cinematicImageType = Mono::TypeObject(image ? Mono::api.class_from_name(image, "", "CinematicImage") : nullptr);
            if (!ResolveFields(manager, resizer, ui, retro) || !Unity::Resolve() || !cinematicImageType)
            {
                SPDLOG_ERROR("Game or Unity types not found. No hooks installed.");
                return false;
            }
            const bool created = Hook(updateResolutionHook, manager, "UpdateResolution", 0, UpdateResolution) &&
                Hook(managerUpdateHook, manager, "Update", 0, ManagerUpdate) &&
                Hook(setScreenResolutionHook, manager, "SetScreenResolution", 3, SetScreenResolution) &&
                Hook(resizeCameraHook, resizer, "ResizeCamera", 2, ResizeCamera) &&
                Hook(resizeCanvasHook, ui, "ResizeCanvasToFitCamera", 0, ResizeCanvas) &&
                Hook(cameraBoundsHook, retro, "ChangeCameraBounds", 6, ChangeCameraBounds) &&
                Hook(showViewHook, ui, "ShowView", 5, ShowView) &&
                Hook(hudStartHook, hud, "Start", 0, HudStart);
            if (!created)
                return false;
            for (SafetyHookInline* hook : { &hudStartHook, &showViewHook, &cameraBoundsHook, &resizeCameraHook, &resizeCanvasHook,
                     &setScreenResolutionHook, &updateResolutionHook, &managerUpdateHook })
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
        inipp::get_value(ini.sections["HUD"], "Centered", Config::hudCentered);
        inipp::get_value(ini.sections["HUD"], "Transparent", Config::hudTransparent);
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
        SPDLOG_INFO("Enabled={}, Resolution={}x{}, FOV={}, HUD Centered={}, Transparent={}", Config::enabled, Config::width,
            Config::height, Config::fov, Config::hudCentered, Config::hudTransparent);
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
        for (int attempt = 0; attempt < 600 && !domain; ++attempt)
        {
            if (!mono && (mono = GetModuleHandleW(L"mono.dll")) && !Mono::Load(mono))
                return false;
            if (mono && Mono::api.get_root_domain() && Mono::FindImage("Assembly-CSharp") && Mono::FindImage("UnityEngine.UI"))
                domain = Mono::api.get_root_domain();
            else
                Sleep(50);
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
