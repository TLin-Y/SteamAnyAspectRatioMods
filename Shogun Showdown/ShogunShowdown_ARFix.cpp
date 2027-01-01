#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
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

        bool operator==(const Vector2&) const = default;
    };

    struct Vector3
    {
        float x, y, z;

        bool operator==(const Vector3&) const = default;
    };

    namespace Config
    {
        bool enabled = true;
        int width = 0;
        int height = 0;
        bool fillsScreen = false;
        float fov = 1.0f;
        float zoom = 0.75f;
        bool startZoomed = true;
        int toggleKey = VK_F9;
    }

    namespace Mono
    {
        using Domain = void;
        using Assembly = void;
        using Image = void;
        using Class = void;
        using Method = void;
        using Object = void;
        using Thread = void;

        struct Api
        {
            Domain* (*get_root_domain)();
            Object* (*string_new)(Domain*, const char*);
            Thread* (*thread_attach)(Domain*);
            void (*thread_detach)(Thread*);
            void (*assembly_foreach)(void (*)(Assembly*, void*), void*);
            Image* (*assembly_get_image)(Assembly*);
            const char* (*image_get_name)(Image*);
            Class* (*class_from_name)(Image*, const char*, const char*);
            Class* (*class_get_parent)(Class*);
            Method* (*class_get_method_from_name)(Class*, const char*, int);
            void* (*compile_method)(Method*);
            Object* (*runtime_invoke)(Method*, void*, void**, Object**);
            void* (*object_unbox)(Object*);
            void* (*class_get_type)(Class*);
            Object* (*type_get_object)(Domain*, void*);
            std::uintptr_t (*array_length)(Object*);
            char* (*array_addr_with_size)(Object*, int, std::uintptr_t);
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
                    SPDLOG_ERROR("Mono export missing: {}", name);
                    ok = false;
                }
            };
            bind(api.get_root_domain, "mono_get_root_domain");
            bind(api.string_new, "mono_string_new");
            bind(api.thread_attach, "mono_thread_attach");
            bind(api.thread_detach, "mono_thread_detach");
            bind(api.assembly_foreach, "mono_assembly_foreach");
            bind(api.assembly_get_image, "mono_assembly_get_image");
            bind(api.image_get_name, "mono_image_get_name");
            bind(api.class_from_name, "mono_class_from_name");
            bind(api.class_get_parent, "mono_class_get_parent");
            bind(api.class_get_method_from_name, "mono_class_get_method_from_name");
            bind(api.compile_method, "mono_compile_method");
            bind(api.runtime_invoke, "mono_runtime_invoke");
            bind(api.object_unbox, "mono_object_unbox");
            bind(api.class_get_type, "mono_class_get_type");
            bind(api.type_get_object, "mono_type_get_object");
            bind(api.array_length, "mono_array_length");
            bind(api.array_addr_with_size, "mono_array_addr_with_size");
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

        Object* TypeObject(Class* cls)
        {
            return cls ? api.type_get_object(api.get_root_domain(), api.class_get_type(cls)) : nullptr;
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
        void InvokeSet(Method* method, void* self, T value)
        {
            void* args[] = { &value };
            Invoke(method, self, args);
        }

        template <typename Visit>
        void ForEachElement(Object* array, Visit visit)
        {
            const std::uintptr_t count = array ? api.array_length(array) : 0;
            for (std::uintptr_t i = 0; i < count; ++i)
                if (Object* element = *reinterpret_cast<Object**>(api.array_addr_with_size(array, sizeof(Object*), i)))
                    visit(element);
        }

        std::wstring_view Text(Object* string)
        {
            if (!string)
                return {};
            const auto* bytes = static_cast<const std::uint8_t*>(string);
            const auto length = *reinterpret_cast<const std::int32_t*>(bytes + stringLengthOffset);
            return { reinterpret_cast<const wchar_t*>(bytes + stringCharsOffset), static_cast<std::size_t>(std::max(length, 0)) };
        }
    }

    namespace Unity
    {
        struct
        {
            Mono::Method *width, *height, *fullScreenMode, *setResolution;
        } screen{};
        struct
        {
            Mono::Method *name, *findObjectsOfType, *findGameObject;
        } object{};
        struct
        {
            Mono::Method *main, *targetTexture, *orthographic, *getOrthoSize, *setOrthoSize, *setAspect;
        } camera{};
        struct
        {
            Mono::Method *width, *height, *setWidth, *setHeight, *release;
        } renderTexture{};
        struct
        {
            Mono::Method *transform, *parent, *childCount, *child, *localPosition, *setLocalPosition, *localScale, *setLocalScale;
        } hierarchy{};
        struct
        {
            Mono::Method *anchorMin, *anchorMax, *sizeDelta, *setSizeDelta;
        } rect{};
        Mono::Method* frameCount = nullptr;
        Mono::Method* activeScene = nullptr;
        Mono::Object* rectTransformType = nullptr;

        struct ScreenSize
        {
            int width;
            int height;
        };

        std::optional<ScreenSize> Screen()
        {
            const auto width = Mono::InvokeValue<int>(screen.width, nullptr);
            const auto height = Mono::InvokeValue<int>(screen.height, nullptr);
            if (!width || !height || *width <= 0 || *height <= 0)
                return std::nullopt;
            return ScreenSize{ *width, *height };
        }

        void SetResolution(int width, int height, int mode)
        {
            void* args[] = { &width, &height, &mode };
            Mono::Invoke(screen.setResolution, nullptr, args);
        }

        Mono::Object* AllRectTransforms()
        {
            bool includeInactive = true;
            void* args[] = { rectTransformType, &includeInactive };
            return Mono::Invoke(object.findObjectsOfType, nullptr, args);
        }

        bool SceneHasObject(const char* name)
        {
            void* args[] = { Mono::api.string_new(Mono::api.get_root_domain(), name) };
            return Mono::Invoke(object.findGameObject, nullptr, args) != nullptr;
        }

        template <typename Visit>
        void ForEachChild(Mono::Object* transform, Visit visit)
        {
            const int count = transform ? Mono::InvokeValue<int>(hierarchy.childCount, transform).value_or(0) : 0;
            for (int i = 0; i < count; ++i)
            {
                int index = i;
                void* args[] = { &index };
                if (Mono::Object* child = Mono::Invoke(hierarchy.child, transform, args))
                    visit(child);
            }
        }

        Mono::Object* FindChild(Mono::Object* transform, std::wstring_view name)
        {
            Mono::Object* found = nullptr;
            ForEachChild(transform, [&](Mono::Object* child) {
                if (!found && Mono::Text(Mono::Invoke(object.name, child)) == name)
                    found = child;
            });
            return found;
        }

        bool Resolve(Mono::Image* core)
        {
            auto cls = [&](const char* space, const char* name) { return Mono::api.class_from_name(core, space, name); };
            Mono::Class* screenClass = cls("UnityEngine", "Screen");
            Mono::Class* objectClass = cls("UnityEngine", "Object");
            Mono::Class* gameObjectClass = cls("UnityEngine", "GameObject");
            Mono::Class* cameraClass = cls("UnityEngine", "Camera");
            Mono::Class* textureClass = cls("UnityEngine", "RenderTexture");
            Mono::Class* componentClass = cls("UnityEngine", "Component");
            Mono::Class* transformClass = cls("UnityEngine", "Transform");
            Mono::Class* rectClass = cls("UnityEngine", "RectTransform");
            Mono::Class* timeClass = cls("UnityEngine", "Time");
            Mono::Class* sceneClass = cls("UnityEngine.SceneManagement", "SceneManager");
            if (!screenClass || !objectClass || !gameObjectClass || !cameraClass || !textureClass || !componentClass || !transformClass || !rectClass ||
                !timeClass || !sceneClass)
                return false;
            screen = { Mono::FindMethod(screenClass, "get_width", 0), Mono::FindMethod(screenClass, "get_height", 0),
                Mono::FindMethod(screenClass, "get_fullScreenMode", 0), Mono::FindMethod(screenClass, "SetResolution", 3) };
            object = { Mono::FindMethod(objectClass, "get_name", 0), Mono::FindMethod(objectClass, "FindObjectsOfType", 2),
                Mono::FindMethod(gameObjectClass, "Find", 1) };
            camera = { Mono::FindMethod(cameraClass, "get_main", 0), Mono::FindMethod(cameraClass, "get_targetTexture", 0), Mono::FindMethod(cameraClass, "get_orthographic", 0),
                Mono::FindMethod(cameraClass, "get_orthographicSize", 0), Mono::FindMethod(cameraClass, "set_orthographicSize", 1),
                Mono::FindMethod(cameraClass, "set_aspect", 1) };
            renderTexture = { Mono::FindMethod(textureClass, "get_width", 0), Mono::FindMethod(textureClass, "get_height", 0),
                Mono::FindMethod(textureClass, "set_width", 1), Mono::FindMethod(textureClass, "set_height", 1),
                Mono::FindMethod(textureClass, "Release", 0) };
            hierarchy = { Mono::FindMethod(componentClass, "get_transform", 0), Mono::FindMethod(transformClass, "get_parent", 0),
                Mono::FindMethod(transformClass, "get_childCount", 0), Mono::FindMethod(transformClass, "GetChild", 1),
                Mono::FindMethod(transformClass, "get_localPosition", 0), Mono::FindMethod(transformClass, "set_localPosition", 1),
                Mono::FindMethod(transformClass, "get_localScale", 0), Mono::FindMethod(transformClass, "set_localScale", 1) };
            rect = { Mono::FindMethod(rectClass, "get_anchorMin", 0), Mono::FindMethod(rectClass, "get_anchorMax", 0),
                Mono::FindMethod(rectClass, "get_sizeDelta", 0), Mono::FindMethod(rectClass, "set_sizeDelta", 1) };
            frameCount = Mono::FindMethod(timeClass, "get_frameCount", 0);
            activeScene = Mono::FindMethod(sceneClass, "GetActiveScene", 0);
            rectTransformType = Mono::TypeObject(rectClass);
            const Mono::Method* all[] = { screen.width, screen.height, screen.fullScreenMode, screen.setResolution, object.name,
                object.findObjectsOfType, object.findGameObject, camera.main, camera.targetTexture, camera.orthographic, camera.getOrthoSize, camera.setOrthoSize, camera.setAspect,
                renderTexture.width, renderTexture.height, renderTexture.setWidth, renderTexture.setHeight, renderTexture.release,
                hierarchy.transform, hierarchy.parent, hierarchy.childCount, hierarchy.child, hierarchy.localPosition, hierarchy.setLocalPosition, hierarchy.localScale, hierarchy.setLocalScale, rect.anchorMin, rect.anchorMax,
                rect.sizeDelta, rect.setSizeDelta, frameCount, activeScene };
            return rectTransformType && std::all_of(std::begin(all), std::end(all), [](const Mono::Method* m) { return m != nullptr; });
        }
    }

    namespace View
    {
        constexpr float nativeAspect = 16.0f / 9.0f;
        constexpr float nativeOrthoSize = 135.0f / 32.0f;
        constexpr int nativeWidth = 480;
        constexpr int nativeHeight = 270;
        constexpr float edgeMargin = 4.0f;
        constexpr float displayClearance = 2.0f;

        struct Layout
        {
            int textureWidth;
            int textureHeight;
            float textureScale;
            float worldScale;
            float screenScale;
            float narrowScale;
            Vector2 visiblePixels;

            bool operator==(const Layout&) const = default;
        };

        Layout Compute(const Unity::ScreenSize& screen, bool nativeWorld, float fov)
        {
            const float aspect = static_cast<float>(screen.width) / screen.height;
            const float narrowScale = std::max(1.0f, nativeAspect / aspect);
            const float hudHeight = nativeHeight * narrowScale;
            const Vector2 hudPixels{ hudHeight * aspect, hudHeight };
            if (nativeWorld)
                return { nativeWidth, nativeHeight, 1.0f, 1.0f, narrowScale, narrowScale, hudPixels };
            const int textureHeight = static_cast<int>(std::lround(nativeHeight * fov * narrowScale));
            const int textureWidth = static_cast<int>(std::lround(textureHeight * aspect));
            const float screenScale = static_cast<float>(textureHeight) / nativeHeight;
            return { textureWidth, textureHeight, screenScale, screenScale / narrowScale, screenScale, narrowScale, hudPixels };
        }

        bool IsNativeOrthoSize(float size)
        {
            return std::fabs(size - nativeOrthoSize) < 0.01f;
        }

        bool IsNativeTexture(int width, int height)
        {
            return width == nativeWidth && height == nativeHeight;
        }

        bool IsScreenWide(const Vector2& size)
        {
            return size.x == static_cast<float>(nativeWidth);
        }
    }

    namespace Game
    {
        enum class PositioningMode
        {
            ShiftRightHalf = 0,
            ShiftLeftHalf = 1,
            ShiftRightQuarter = 2,
        };

        SafetyHookInline cameraRenderingHook;
        SafetyHookInline setResolutionHook;
        SafetyHookInline uiPositionerHook;
        SafetyHookInline mapOpenHook;
        SafetyHookInline mapDeactivateHook;
        bool startupResolutionChecked = false;

        template <typename T>
        struct Scaled
        {
            T base;
            T applied;

            const T& Update(const T& current)
            {
                if (!(current == applied))
                    base = current;
                return base;
            }
        };

        std::unordered_map<Mono::Object*, Scaled<float>> orthoSizes;
        std::unordered_map<Mono::Object*, Scaled<Vector2>> textureSizes;
        std::unordered_map<Mono::Object*, Scaled<Vector3>> displayPositions;

        namespace Hud
        {
            constexpr float edgeItemHeight = 2.0f;

            std::unordered_map<Mono::Object*, Scaled<Vector3>> scales;
            std::unordered_map<Mono::Object*, Scaled<Vector3>> positions;

            template <typename Target>
            void Set(std::unordered_map<Mono::Object*, Scaled<Vector3>>& states, Mono::Object* transform, Mono::Method* get, Mono::Method* set,
                Target target)
            {
                const auto current = Mono::InvokeValue<Vector3>(get, transform);
                if (!current)
                    return;
                Scaled<Vector3>& state = states[transform];
                const Vector3& base = state.Update(*current);
                const std::optional<Vector3> wanted = target(base);
                if (!wanted)
                    return;
                state.applied = *wanted;
                if (!(*current == state.applied))
                    Mono::InvokeSet(set, transform, state.applied);
            }

            void ScaleRoot(Mono::Object* root, float scale)
            {
                Set(scales, root, Unity::hierarchy.localScale, Unity::hierarchy.setLocalScale,
                    [&](const Vector3& base) -> std::optional<Vector3> { return Vector3{ base.x * scale, base.y * scale, base.z }; });
            }

            void MoveToEdge(Mono::Object* item, float narrowScale)
            {
                Set(positions, item, Unity::hierarchy.localPosition, Unity::hierarchy.setLocalPosition,
                    [&](const Vector3& base) -> std::optional<Vector3> {
                        if (std::fabs(base.y) < edgeItemHeight)
                            return std::nullopt;
                        return Vector3{ base.x, base.y * narrowScale, base.z };
                    });
            }

            void Reset()
            {
                scales.clear();
                positions.clear();
            }

            void Update(const View::Layout& layout)
            {
                Mono::Object* camera = Mono::Invoke(Unity::camera.main, nullptr);
                Mono::Object* transform = camera ? Mono::Invoke(Unity::hierarchy.transform, camera) : nullptr;
                if (Mono::Object* loader = Unity::FindChild(transform, L"SceneLoader"))
                    ScaleRoot(loader, layout.worldScale);
                Mono::Object* ui = Unity::FindChild(transform, L"UI");
                if (!ui)
                    return;
                ScaleRoot(ui, layout.worldScale);
                Unity::ForEachChild(ui, [&](Mono::Object* item) { MoveToEdge(item, layout.narrowScale); });
            }
        }

        namespace Zoom
        {
            bool active = Config::startZoomed;
            bool mapOpen = false;
            bool keyHeld = false;
            int lastPollFrame = -1;

            bool GameHasFocus()
            {
                DWORD process = 0;
                GetWindowThreadProcessId(GetForegroundWindow(), &process);
                return process == GetCurrentProcessId();
            }

            void PollKey()
            {
                const int frame = Mono::InvokeValue<int>(Unity::frameCount, nullptr).value_or(0);
                if (frame == lastPollFrame)
                    return;
                lastPollFrame = frame;
                const bool held = GameHasFocus() && (GetAsyncKeyState(Config::toggleKey) & 0x8000) != 0;
                if (held && !keyHeld)
                {
                    active = !active;
                    SPDLOG_INFO("Zoomed view {}.", active ? "on" : "off");
                }
                keyHeld = held;
            }

            float Fov()
            {
                return active && !mapOpen ? Config::zoom : Config::fov;
            }
        }

        namespace Panels
        {
            constexpr int scanInterval = 60;

            struct Panel
            {
                std::uint32_t handle;
                Vector2 base;
            };
            std::vector<Panel> tracked;
            std::unordered_set<Mono::Object*> inspected;
            std::optional<View::Layout> appliedLayout;
            int lastScanFrame = -scanInterval;

            Vector2 Target(const Panel& panel, const View::Layout& layout)
            {
                Vector2 size = panel.base;
                size.x = std::ceil(layout.visiblePixels.x) + View::edgeMargin;
                if (panel.base.y == static_cast<float>(View::nativeHeight))
                    size.y = std::ceil(layout.visiblePixels.y) + View::edgeMargin;
                return size;
            }

            void Apply(const Panel& panel, const View::Layout& layout)
            {
                Mono::Object* rect = Mono::api.gchandle_get_target(panel.handle);
                const auto current = rect ? Mono::InvokeValue<Vector2>(Unity::rect.sizeDelta, rect) : std::nullopt;
                const Vector2 target = Target(panel, layout);
                if (current && !(*current == target))
                    Mono::InvokeSet(Unity::rect.setSizeDelta, rect, target);
            }

            void Reset()
            {
                for (const Panel& panel : tracked)
                    Mono::api.gchandle_free(panel.handle);
                tracked.clear();
                inspected.clear();
                appliedLayout.reset();
            }

            bool IsCentred(Mono::Object* rect)
            {
                const Vector2 centre{ 0.5f, 0.5f };
                return Mono::InvokeValue<Vector2>(Unity::rect.anchorMin, rect) == centre &&
                    Mono::InvokeValue<Vector2>(Unity::rect.anchorMax, rect) == centre;
            }

            void Scan(const View::Layout& layout)
            {
                const std::size_t before = tracked.size();
                Mono::ForEachElement(Unity::AllRectTransforms(), [&](Mono::Object* rect) {
                    if (!inspected.insert(rect).second)
                        return;
                    const auto size = Mono::InvokeValue<Vector2>(Unity::rect.sizeDelta, rect);
                    if (!size || !View::IsScreenWide(*size) || !IsCentred(rect))
                        return;
                    tracked.push_back({ Mono::api.gchandle_new_weakref(rect, 0), *size });
                    Apply(tracked.back(), layout);
                });
                if (tracked.size() != before)
                    SPDLOG_INFO("Full-screen panels: {} tracked.", tracked.size());
            }

            void Update(const View::Layout& layout)
            {
                const int frame = Mono::InvokeValue<int>(Unity::frameCount, nullptr).value_or(0);
                if (frame - lastScanFrame < scanInterval && appliedLayout == layout)
                    return;
                if (appliedLayout != layout)
                {
                    for (const Panel& panel : tracked)
                        Apply(panel, layout);
                    appliedLayout = layout;
                }
                Hud::Update(layout);
                if (frame - lastScanFrame >= scanInterval)
                {
                    lastScanFrame = frame;
                    Scan(layout);
                }
            }
        }

        namespace Scene
        {
            int handle = 0;
            bool isTitle = false;

            void Update()
            {
                const int current = Mono::InvokeValue<int>(Unity::activeScene, nullptr).value_or(0);
                if (current == handle)
                    return;
                handle = current;
                Panels::Reset();
                Hud::Reset();
                Zoom::mapOpen = false;
                isTitle = Unity::SceneHasObject("TitleScreenBackground");
                SPDLOG_INFO("Scene {}: {} view.", handle, isTitle ? "title (16:9 world)" : "full");
            }
        }

        bool UsesCustomResolution()
        {
            return Config::width > 0 && Config::height > 0;
        }

        void ApplyCustomResolution(int mode)
        {
            constexpr int fullScreenWindow = 1;
            if (Config::fillsScreen)
                mode = fullScreenWindow;
            SPDLOG_INFO("Resolution {}x{}, full screen mode {}.", Config::width, Config::height, mode);
            Unity::SetResolution(Config::width, Config::height, mode);
        }

        void CheckStartupResolution()
        {
            startupResolutionChecked = true;
            const auto screen = Unity::Screen();
            if (!UsesCustomResolution() || !screen || (screen->width == Config::width && screen->height == Config::height))
                return;
            ApplyCustomResolution(Mono::InvokeValue<int>(Unity::screen.fullScreenMode, nullptr).value_or(1));
        }

        bool ScaleOrthoSize(Mono::Object* camera, float scale)
        {
            const float size = Mono::InvokeValue<float>(Unity::camera.getOrthoSize, camera).value_or(0.0f);
            Scaled<float>& state = orthoSizes[camera];
            if (!(size > 0.0f) || !View::IsNativeOrthoSize(state.Update(size)))
                return false;
            state.applied = state.base * scale;
            if (state.applied != size)
                Mono::InvokeSet(Unity::camera.setOrthoSize, camera, state.applied);
            return true;
        }

        void ResizeTexture(Mono::Object* texture, const View::Layout& layout)
        {
            const auto width = Mono::InvokeValue<int>(Unity::renderTexture.width, texture);
            const auto height = Mono::InvokeValue<int>(Unity::renderTexture.height, texture);
            if (!width || !height)
                return;
            const Vector2 current{ static_cast<float>(*width), static_cast<float>(*height) };
            Scaled<Vector2>& state = textureSizes[texture];
            const Vector2& base = state.Update(current);
            if (!View::IsNativeTexture(static_cast<int>(base.x), static_cast<int>(base.y)))
                return;
            state.applied = { static_cast<float>(layout.textureWidth), static_cast<float>(layout.textureHeight) };
            if (state.applied == current)
                return;
            Mono::Invoke(Unity::renderTexture.release, texture);
            Mono::InvokeSet(Unity::renderTexture.setWidth, texture, layout.textureWidth);
            Mono::InvokeSet(Unity::renderTexture.setHeight, texture, layout.textureHeight);
            SPDLOG_INFO("World texture {}x{}.", layout.textureWidth, layout.textureHeight);
        }

        std::optional<Vector3> BasePosition(Mono::Object* transform)
        {
            const auto current = transform ? Mono::InvokeValue<Vector3>(Unity::hierarchy.localPosition, transform) : std::nullopt;
            if (!current)
                return std::nullopt;
            return displayPositions[transform].Update(*current);
        }

        void RaisePosition(Mono::Object* transform, const Vector3& base, float lift)
        {
            Scaled<Vector3>& state = displayPositions[transform];
            state.applied = { base.x, base.y + lift, base.z };
            const auto current = Mono::InvokeValue<Vector3>(Unity::hierarchy.localPosition, transform);
            if (current && !(*current == state.applied))
                Mono::InvokeSet(Unity::hierarchy.setLocalPosition, transform, state.applied);
        }

        void LiftTextureViewer(Mono::Object* viewer, Mono::Object* display, const View::Layout& layout)
        {
            const auto viewerBase = BasePosition(viewer);
            const auto displayBase = BasePosition(display);
            if (!viewerBase || !displayBase || !(viewerBase->y > 0.0f))
                return;
            const float viewHeight = 2.0f * View::nativeOrthoSize * layout.screenScale;
            const float lift = std::max(0.0f, viewHeight + View::displayClearance - viewerBase->y);
            RaisePosition(viewer, *viewerBase, lift);
            RaisePosition(display, *displayBase, lift);
        }

        void ResizeTextureDisplay(Mono::Object* textureCamera, const View::Layout& layout)
        {
            Mono::Object* transform = Mono::Invoke(Unity::hierarchy.transform, textureCamera);
            Mono::Object* group = transform ? Mono::Invoke(Unity::hierarchy.parent, transform) : nullptr;
            Mono::Object* display = Unity::FindChild(group, L"Canvas");
            if (Mono::Object* viewer = display ? Unity::FindChild(group, L"LowResCamera") : nullptr)
                LiftTextureViewer(viewer, display, layout);
            const auto size = display ? Mono::InvokeValue<Vector2>(Unity::rect.sizeDelta, display) : std::nullopt;
            const Vector2 target{ static_cast<float>(layout.textureWidth), static_cast<float>(layout.textureHeight) };
            if (size && !(*size == target))
                Mono::InvokeSet(Unity::rect.setSizeDelta, display, target);
        }

        void FitCamera(Mono::Object* camera, const View::Layout& layout)
        {
            if (!Mono::InvokeValue<bool>(Unity::camera.orthographic, camera).value_or(false))
                return;
            if (Mono::Object* texture = Mono::Invoke(Unity::camera.targetTexture, camera))
            {
                ResizeTexture(texture, layout);
                if (!ScaleOrthoSize(camera, layout.textureScale))
                    return;
                Mono::InvokeSet(Unity::camera.setAspect, camera, static_cast<float>(layout.textureWidth) / layout.textureHeight);
                ResizeTextureDisplay(camera, layout);
                return;
            }
            if (ScaleOrthoSize(camera, layout.screenScale))
                Panels::Update(layout);
        }

        void BeginCameraRendering(void* context, Mono::Object* camera)
        {
            cameraRenderingHook.call<void>(context, camera);
            if (!startupResolutionChecked)
                CheckStartupResolution();
            if (const auto screen = camera ? Unity::Screen() : std::nullopt)
            {
                Scene::Update();
                Zoom::PollKey();
                FitCamera(camera, View::Compute(*screen, Scene::isTitle, Zoom::Fov()));
            }
        }

        void SetResolution(int option, int mode)
        {
            if (UsesCustomResolution())
                ApplyCustomResolution(mode);
            else
                setResolutionHook.call<void>(option, mode);
        }

        void MapOpen(Mono::Object* map)
        {
            Zoom::mapOpen = true;
            mapOpenHook.call<void>(map);
        }

        void MapDeactivate(Mono::Object* map)
        {
            mapDeactivateHook.call<void>(map);
            Zoom::mapOpen = false;
        }

        void ProgressionPositioningMode(Mono::Object* positioner, int mode)
        {
            switch (static_cast<PositioningMode>(mode))
            {
            case PositioningMode::ShiftRightHalf:
            case PositioningMode::ShiftLeftHalf:
            case PositioningMode::ShiftRightQuarter:
                return;
            default:
                uiPositionerHook.call<void>(positioner, mode);
            }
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

        bool Install()
        {
            Mono::Image* game = Mono::FindImage("Assembly-CSharp");
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Class* globals = game ? Mono::api.class_from_name(game, "", "Globals") : nullptr;
            Mono::Class* positioner = game ? Mono::api.class_from_name(game, "", "DynamicUIPositioner") : nullptr;
            Mono::Class* map = game ? Mono::api.class_from_name(game, "", "MapScreen") : nullptr;
            Mono::Class* pipeline = core ? Mono::api.class_from_name(core, "UnityEngine.Rendering", "RenderPipelineManager") : nullptr;
            if (!globals || !positioner || !map || !pipeline || !Unity::Resolve(core))
            {
                SPDLOG_ERROR("Game or Unity types not found. No hooks installed.");
                return false;
            }
            const bool created = Hook(cameraRenderingHook, pipeline, "BeginCameraRendering", 2, BeginCameraRendering) &&
                Hook(setResolutionHook, globals, "SetResolution", 2, SetResolution) &&
                Hook(uiPositionerHook, positioner, "ProgressionPositioningMode", 1, ProgressionPositioningMode) &&
                Hook(mapOpenHook, map, "OpenMap", 0, MapOpen) && Hook(mapDeactivateHook, map, "Deactivate", 0, MapDeactivate);
            if (!created)
                return false;
            for (SafetyHookInline* hook : { &setResolutionHook, &uiPositionerHook, &mapOpenHook, &mapDeactivateHook, &cameraRenderingHook })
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

    std::optional<int> VirtualKey(std::string name)
    {
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (name.size() == 1 && std::isalnum(static_cast<unsigned char>(name[0])))
            return name[0];
        if (name.size() >= 2 && name[0] == 'F')
        {
            const int number = std::atoi(name.c_str() + 1);
            if (number >= 1 && number <= 24)
                return VK_F1 + number - 1;
        }
        static const std::pair<const char*, int> named[] = { { "HOME", VK_HOME }, { "END", VK_END }, { "INSERT", VK_INSERT },
            { "DELETE", VK_DELETE }, { "PAGEUP", VK_PRIOR }, { "PAGEDOWN", VK_NEXT }, { "TAB", VK_TAB }, { "BACKSPACE", VK_BACK },
            { "PAUSE", VK_PAUSE }, { "SCROLLLOCK", VK_SCROLL } };
        for (const auto& [text, vk] : named)
            if (name == text)
                return vk;
        return std::nullopt;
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
        inipp::get_value(ini.sections["Zoom"], "Ratio", Config::zoom);
        inipp::get_value(ini.sections["Zoom"], "StartZoomed", Config::startZoomed);
        std::string key;
        inipp::get_value(ini.sections["Zoom"], "ToggleKey", key);
        if (!(Config::fov >= 1.0f && Config::fov <= 2.0f) || !(Config::zoom >= 0.5f && Config::zoom <= 1.0f))
        {
            SPDLOG_ERROR("Invalid [View] FOV {} (allowed 1.0 to 2.0) or [Zoom] Ratio {} (allowed 0.5 to 1.0).", Config::fov, Config::zoom);
            return false;
        }
        if (!key.empty())
        {
            const auto vk = VirtualKey(key);
            if (!vk)
            {
                SPDLOG_ERROR("Unknown [Zoom] ToggleKey {}.", key);
                return false;
            }
            Config::toggleKey = *vk;
        }
        Game::Zoom::active = Config::startZoomed;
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
        SPDLOG_INFO("Enabled={}, Resolution={}x{}, FOV={}, Zoom Ratio={}, StartZoomed={}, ToggleKey={}", Config::enabled, Config::width,
            Config::height, Config::fov, Config::zoom, Config::startZoomed, key.empty() ? "F9" : key);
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
            if (!mono && (mono = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !Mono::Load(mono))
                return false;
            if (mono && Mono::api.get_root_domain() && Mono::FindImage("Assembly-CSharp") && Mono::FindImage("UnityEngine.CoreModule"))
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
