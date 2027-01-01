#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <cwctype>
#include <unordered_map>
#include <unordered_set>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;

    namespace Config
    {
        int width = 0;
        int height = 0;
        bool enabled = true;
        bool borderless = true;
        double fov = 1.0;
        bool hideShading = true;
        bool hudScreenEdge = true;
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
            Class* (*object_get_class)(Object*);
            void* (*method_desc_new)(const char*, int);
            Method* (*method_desc_search_in_class)(void*, Class*);
            void (*method_desc_free)(void*);
        } api{};

        Object* Invoke(Method* method, void* self, void** args = nullptr)
        {
            Object* exception = nullptr;
            Object* result = api.runtime_invoke(method, self, args, &exception);
            return exception ? nullptr : result;
        }

        template <typename T>
        std::optional<T> InvokeValue(Method* method, void* self, void** args = nullptr)
        {
            Object* boxed = method ? Invoke(method, self, args) : nullptr;
            if (!boxed)
                return std::nullopt;
            T value{};
            std::memcpy(&value, api.object_unbox(boxed), sizeof(T));
            return value;
        }

        bool Load(HMODULE module)
        {
            bool ok = true;
            auto bind = [&](auto& slot, const char* name) {
                slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(GetProcAddress(module, name));
                if (!slot)
                {
                    spdlog::error("Mono export missing: {}", name);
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
            bind(api.object_get_class, "mono_object_get_class");
            bind(api.method_desc_new, "mono_method_desc_new");
            bind(api.method_desc_search_in_class, "mono_method_desc_search_in_class");
            bind(api.method_desc_free, "mono_method_desc_free");
            return ok;
        }

        Image* FindImage(const char* name)
        {
            struct Search { const char* name; Image* found; } search{ name, nullptr };
            api.assembly_foreach([](Assembly* assembly, void* data) {
                auto* s = static_cast<Search*>(data);
                Image* image = api.assembly_get_image(assembly);
                const char* imageName = image ? api.image_get_name(image) : nullptr;
                if (!s->found && imageName && std::strcmp(imageName, s->name) == 0)
                    s->found = image;
            }, &search);
            return search.found;
        }

        Method* FindExact(Class* cls, const char* signature)
        {
            void* desc = cls ? api.method_desc_new(signature, 1) : nullptr;
            if (!desc)
                return nullptr;
            Method* method = api.method_desc_search_in_class(desc, cls);
            api.method_desc_free(desc);
            return method;
        }

        Method* FindMethod(Class* cls, const char* name, int argc)
        {
            for (Class* current = cls; current; current = api.class_get_parent(current))
                if (Method* method = api.class_get_method_from_name(current, name, argc))
                    return method;
            return nullptr;
        }

        void* Code(Class* cls, const char* name, int argc)
        {
            Method* method = FindMethod(cls, name, argc);
            return method ? api.compile_method(method) : nullptr;
        }

        std::optional<std::uint32_t> FieldOffset(Class* cls, const char* name)
        {
            Field* field = cls ? api.class_get_field_from_name(cls, name) : nullptr;
            if (!field)
                return std::nullopt;
            return api.field_get_offset(field);
        }

        template <typename T>
        T& At(Object* object, std::uint32_t offset)
        {
            return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
        }
    }

    namespace Game
    {
        using IntGetter = int (*)();
        IntGetter screenWidth = nullptr;
        IntGetter screenHeight = nullptr;

        struct Vector3
        {
            float x, y, z;
        };

        struct Size
        {
            int width, height;

            bool operator==(const Size&) const = default;
            double Aspect() const { return static_cast<double>(width) / height; }
        };

        struct
        {
            std::uint32_t nativeWidth, nativeHeight, ppu;
        } fit{};
        struct
        {
            std::uint32_t width, height, initialized;
        } camera{};
        struct
        {
            Mono::Method *mapInstance, *mapWidth, *mapHeight, *tintInstance, *transform, *setLocalScale;
            std::uint32_t tintMapImage;
        } scene{};

        SafetyHookInline preRenderHook;
        SafetyHookInline cameraInitHook;

        struct ViewState
        {
            Size stock, written;
        };
        std::unordered_map<Mono::Object*, ViewState> views;
        std::unordered_map<Mono::Object*, Vector3> stretchedImages;
        Size lastStock{ 640, 360 };
        int lastPpu = 32;

        double TargetAspect()
        {
            if (Config::width > 0 && Config::height > 0)
                return static_cast<double>(Config::width) / Config::height;
            const int w = screenWidth(), h = screenHeight();
            return h > 0 ? static_cast<double>(w) / h : 16.0 / 9.0;
        }

        std::optional<Size> MapTiles()
        {
            Mono::Object* map = Mono::Invoke(scene.mapInstance, nullptr);
            if (!map)
                return std::nullopt;
            const auto width = Mono::InvokeValue<int>(scene.mapWidth, map);
            const auto height = Mono::InvokeValue<int>(scene.mapHeight, map);
            if (!width || !height)
                return std::nullopt;
            return Size{ *width, *height };
        }

        Size ViewFor(Size stock, int ppu)
        {
            if (!Config::enabled)
                return stock;
            const double aspect = TargetAspect();
            const auto even = [](double v) { return static_cast<int>(std::lround(v / 2.0)) * 2; };
            const bool wider = aspect >= stock.Aspect();
            const double height = wider ? stock.height * Config::fov : stock.width * Config::fov / aspect;
            const auto tiles = MapTiles();
            const int maxWidth = tiles ? std::max(stock.width, tiles->width * ppu) : INT_MAX;
            const int maxHeight = tiles ? std::max(stock.height, tiles->height * ppu) : INT_MAX;
            Size view{ std::clamp(even(height * aspect), stock.width, maxWidth), std::clamp(even(height), stock.height, maxHeight) };
            constexpr Size freezeFrameSpecialCase{ 640, 480 };
            if (view == freezeFrameSpecialCase)
                view.width += 2;
            return view;
        }

        void StretchImage(Mono::Object* image, Vector3 scale)
        {
            if (!image)
                return;
            auto [it, inserted] = stretchedImages.try_emplace(image, Vector3{});
            if (!inserted && it->second.x == scale.x && it->second.y == scale.y)
                return;
            void* args[] = { &scale };
            if (Mono::Object* transform = Mono::Invoke(scene.transform, image))
                Mono::Invoke(scene.setLocalScale, transform, args);
            it->second = scale;
        }

        void StretchOverlays(Size stock, Size view)
        {
            const Vector3 scale{ static_cast<float>(view.width) / stock.width, static_cast<float>(view.height) / stock.height, 1.0f };
            if (Mono::Object* tint = Mono::Invoke(scene.tintInstance, nullptr))
                StretchImage(Mono::At<Mono::Object*>(tint, scene.tintMapImage), scale);
        }
        namespace Pictures
        {
            struct Vector2
            {
                float x, y;
            };

            struct Vector2Int
            {
                int x, y;
            };

            struct Applied
            {
                Vector3 scale;
                Vector2 position;
            };

            struct
            {
                Mono::Method *instance, *activePool, *rectTransform, *getLocalScale, *setLocalScale, *getPosition, *setPosition, *getAnchorMin, *getSizeDelta, *getPivot, *getEnabled, *setEnabled, *getParent, *getRect;
                Mono::Method *letterboxerInstance;
                std::uint32_t image, name, contentResolution;
            } api{};

            const std::unordered_set<std::wstring> overlayNames = {
                L"black", L"blackout", L"whiteout", L"red", L"lanternfilter_down", L"lanternfilter_left", L"lanternfilter_right",
                L"lanternfilter_up", L"mpuzzle-tut-2scope", L"mpuzzle-tut-3scope", L"mpuzzle-tut-mainscope" };

            const std::unordered_set<std::wstring> edgeShadeNames = {
                L"gradient 2 way vert", L"0_title_block", L"0_title_block_thin", L"0_title_block_thickextra", L"0_title_block extra up", L"0_title_block extra down", L"block_bigger(bottom)",
                L"block_bigger(top)", L"60block" };

            std::unordered_map<Mono::Object*, Applied> applied;

            void Hide(Mono::Object* element)
            {
                Mono::Object* image = Mono::At<Mono::Object*>(element, api.image);
                if (!image || !Mono::InvokeValue<bool>(api.getEnabled, image).value_or(false))
                    return;
                bool off = false;
                void* args[] = { &off };
                Mono::Invoke(api.setEnabled, image, args);
            }

            std::wstring BaseName(Mono::Object* string)
            {
                if (!string)
                    return {};
                const auto* bytes = static_cast<const std::uint8_t*>(string);
                const int length = *reinterpret_cast<const std::int32_t*>(bytes + 0x10);
                std::wstring text(reinterpret_cast<const wchar_t*>(bytes + 0x14), static_cast<std::size_t>(std::max(length, 0)));
                const auto slash = text.find_last_of(L"/\\");
                if (slash != std::wstring::npos)
                    text = text.substr(slash + 1);
                std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
                return text;
            }

            bool Same(const Applied& a, const Vector3& scale, const Vector2& position)
            {
                return std::abs(a.scale.x - scale.x) < 1e-4f && std::abs(a.scale.y - scale.y) < 1e-4f
                    && std::abs(a.position.x - position.x) < 1e-3f && std::abs(a.position.y - position.y) < 1e-3f;
            }

            struct Axis
            {
                float position, scale;
            };

            Axis Cover(float position, float scale, float size, float pivot, float centre, float half, float factor)
            {
                if (factor <= 1.001f)
                    return { position, scale };
                if (size <= 0.0f)
                    return { centre + (position - centre) * factor, scale * factor };
                const float start = position - pivot * size * scale;
                const float end = start + size * scale;
                const float wideStart = std::min(centre + (start - centre) * factor, centre - half * factor);
                const float wideEnd = std::max(centre + (end - centre) * factor, centre + half * factor);
                const float wideScale = (wideEnd - wideStart) / size;
                return { wideStart + pivot * size * wideScale, wideScale };
            }

            void Stretch(Mono::Object* element, Vector2 factor, Vector2Int content)
            {
                Mono::Object* image = Mono::At<Mono::Object*>(element, api.image);
                Mono::Object* rect = image ? Mono::Invoke(api.rectTransform, image) : nullptr;
                const auto scale = rect ? Mono::InvokeValue<Vector3>(api.getLocalScale, rect) : std::nullopt;
                const auto position = rect ? Mono::InvokeValue<Vector2>(api.getPosition, rect) : std::nullopt;
                const auto anchor = rect ? Mono::InvokeValue<Vector2>(api.getAnchorMin, rect) : std::nullopt;
                if (!scale || !position || !anchor)
                    return;
                auto found = applied.find(element);
                if (found != applied.end() && Same(found->second, *scale, *position))
                    return;
                struct Rect { float x, y, width, height; };
                Mono::Object* parent = Mono::Invoke(api.getParent, rect);
                const auto area = parent ? Mono::InvokeValue<Rect>(api.getRect, parent) : std::nullopt;
                if (area && area->width > 0.0f && area->height > 0.0f)
                    content = { static_cast<int>(area->width), static_cast<int>(area->height) };
                const auto size = Mono::InvokeValue<Vector2>(api.getSizeDelta, rect).value_or(Vector2{});
                const auto pivot = Mono::InvokeValue<Vector2>(api.getPivot, rect).value_or(Vector2{ 0.5f, 0.5f });
                const auto x = Cover(position->x, scale->x, size.x, pivot.x, content.x * (0.5f - anchor->x), content.x * 0.5f, factor.x);
                const auto y = Cover(position->y, scale->y, size.y, pivot.y, content.y * (0.5f - anchor->y), content.y * 0.5f, factor.y);
                Vector3 wideScale{ x.scale, y.scale, scale->z };
                Vector2 widePosition{ x.position, y.position };
                void* scaleArgs[] = { &wideScale };
                void* positionArgs[] = { &widePosition };
                Mono::Invoke(api.setLocalScale, rect, scaleArgs);
                Mono::Invoke(api.setPosition, rect, positionArgs);
                applied[element] = { wideScale, widePosition };
            }

            bool BottomHud(const std::wstring& name)
            {
                return name.starts_with(L"memcol_") || name.starts_with(L"time zone");
            }

            void MoveToBottom(Mono::Object* element, float factor)
            {
                Mono::Object* image = Mono::At<Mono::Object*>(element, api.image);
                Mono::Object* rect = image ? Mono::Invoke(api.rectTransform, image) : nullptr;
                const auto scale = rect ? Mono::InvokeValue<Vector3>(api.getLocalScale, rect) : std::nullopt;
                const auto position = rect ? Mono::InvokeValue<Vector2>(api.getPosition, rect) : std::nullopt;
                if (!scale || !position)
                    return;
                auto found = applied.find(element);
                if (found != applied.end() && Same(found->second, *scale, *position))
                    return;
                struct Rect { float x, y, width, height; };
                Mono::Object* parent = Mono::Invoke(api.getParent, rect);
                const auto area = parent ? Mono::InvokeValue<Rect>(api.getRect, parent) : std::nullopt;
                if (!area)
                    return;
                Vector2 moved{ position->x, position->y - (area->height - area->height / factor) / 2.0f };
                void* args[] = { &moved };
                Mono::Invoke(api.setPosition, rect, args);
                applied[element] = { *scale, moved };
            }

            void Update(Vector2 factor)
            {
                if (factor.x <= 1.001f && factor.y <= 1.001f)
                    return;
                Mono::Object* ui = Mono::Invoke(api.instance, nullptr);
                Mono::Object* pool = ui ? Mono::Invoke(api.activePool, ui) : nullptr;
                Mono::Object* letterboxer = Mono::Invoke(api.letterboxerInstance, nullptr);
                if (!pool || !letterboxer)
                    return;
                const auto content = Mono::At<Vector2Int>(letterboxer, api.contentResolution);
                Mono::Class* listClass = Mono::api.object_get_class(pool);
                static Mono::Method* count = nullptr;
                static Mono::Method* item = nullptr;
                if (!count)
                {
                    count = Mono::FindMethod(listClass, "get_Count", 0);
                    item = Mono::FindMethod(listClass, "get_Item", 1);
                }
                const int total = Mono::InvokeValue<int>(count, pool).value_or(0);
                for (int i = 0; i < total; ++i)
                {
                    void* args[] = { &i };
                    Mono::Object* element = Mono::Invoke(item, pool, args);
                    if (!element)
                        continue;
                    const std::wstring name = BaseName(Mono::At<Mono::Object*>(element, api.name));
                    if (Config::hideShading && edgeShadeNames.contains(name))
                        Hide(element);
                    else if (overlayNames.contains(name))
                        Stretch(element, factor, content);
                    else if (Config::hudScreenEdge && BottomHud(name) && factor.y > 1.001f)
                        MoveToBottom(element, factor.y);
                    else
                        applied.erase(element);
                }
            }

            bool Resolve(Mono::Image* game, Mono::Image* core, Mono::Image* ui)
            {
                Mono::Class* pictureClass = Mono::api.class_from_name(game, "", "PictureUI");
                Mono::Class* elementClass = Mono::api.class_from_name(game, "", "PictureUI/PictureElement");
                Mono::Class* letterboxerClass = Mono::api.class_from_name(game, "", "ScaledCanvasLetterboxer");
                Mono::Class* graphicClass = Mono::api.class_from_name(ui, "UnityEngine.UI", "Graphic");
                Mono::Class* transformClass = Mono::api.class_from_name(core, "UnityEngine", "Transform");
                Mono::Class* rectClass = Mono::api.class_from_name(core, "UnityEngine", "RectTransform");
                const auto image = Mono::FieldOffset(elementClass, "image");
                const auto name = Mono::FieldOffset(elementClass, "pictureGraphicCacheKey");
                const auto content = Mono::FieldOffset(letterboxerClass, "contentReferenceResolution");
                api = { Mono::FindMethod(pictureClass, "get_Instance", 0), Mono::FindMethod(pictureClass, "get_activePool", 0),
                    Mono::FindMethod(graphicClass, "get_rectTransform", 0), Mono::FindMethod(transformClass, "get_localScale", 0),
                    Mono::FindMethod(transformClass, "set_localScale", 1), Mono::FindMethod(rectClass, "get_anchoredPosition", 0),
                    Mono::FindMethod(rectClass, "set_anchoredPosition", 1), Mono::FindMethod(rectClass, "get_anchorMin", 0), Mono::FindMethod(rectClass, "get_sizeDelta", 0), Mono::FindMethod(rectClass, "get_pivot", 0), Mono::FindMethod(graphicClass, "get_enabled", 0), Mono::FindMethod(graphicClass, "set_enabled", 1), Mono::FindMethod(transformClass, "get_parent", 0), Mono::FindMethod(rectClass, "get_rect", 0),
                    Mono::FindMethod(letterboxerClass, "get_Instance", 0), image.value_or(0), name.value_or(0), content.value_or(0) };
                return image && name && content && api.instance && api.activePool && api.rectTransform && api.getLocalScale && api.setLocalScale
                    && api.getPosition && api.setPosition && api.getAnchorMin && api.getSizeDelta && api.getPivot && api.getEnabled && api.setEnabled && api.getParent && api.getRect && api.letterboxerInstance;
            }
        }

        namespace OverlayFit
        {
            using V2 = Pictures::Vector2;

            Mono::Method *name, *childCount, *child, *parent, *getSizeDelta, *setSizeDelta;
            std::uint32_t contentView = 0;
            int frame = 0;

            const std::unordered_set<std::wstring> fullScreenLayers = {
                L"screenflash", L"screenfade", L"alphagraphicfader", L"blackbackground", L"pausemenubackground", L"optionsmenubackground",
                L"savemenubackground", L"debugmenubackground", L"nameinputmenubackground", L"sigmundcorpbackground" };

            struct Layer
            {
                V2 stock, applied;
            };
            std::unordered_map<Mono::Object*, Layer> layers;

            bool Resolve(Mono::Image* game, Mono::Image* core)
            {
                Mono::Class* object = Mono::api.class_from_name(core, "UnityEngine", "Object");
                Mono::Class* transform = Mono::api.class_from_name(core, "UnityEngine", "Transform");
                Mono::Class* rect = Mono::api.class_from_name(core, "UnityEngine", "RectTransform");
                name = Mono::FindMethod(object, "get_name", 0);
                childCount = Mono::FindMethod(transform, "get_childCount", 0);
                child = Mono::FindMethod(transform, "GetChild", 1);
                parent = Mono::FindMethod(transform, "get_parent", 0);
                getSizeDelta = Mono::FindMethod(rect, "get_sizeDelta", 0);
                setSizeDelta = Mono::FindMethod(rect, "set_sizeDelta", 1);
                contentView = Mono::FieldOffset(Mono::api.class_from_name(game, "", "ScaledCanvasLetterboxer"), "contentView").value_or(0);
                return name && childCount && child && parent && getSizeDelta && setSizeDelta && contentView;
            }

            void Fit(Mono::Object* transform, V2 extra, int depth)
            {
                const int count = Mono::InvokeValue<int>(childCount, transform).value_or(0);
                for (int i = 0; i < count; ++i)
                {
                    void* args[] = { &i };
                    Mono::Object* item = Mono::Invoke(child, transform, args);
                    if (!item)
                        continue;
                    if (fullScreenLayers.contains(Pictures::BaseName(Mono::Invoke(name, item))))
                    {
                        const auto size = Mono::InvokeValue<V2>(getSizeDelta, item);
                        if (!size)
                            continue;
                        auto [it, inserted] = layers.try_emplace(item, Layer{ *size, *size });
                        if (!inserted && (std::abs(size->x - it->second.applied.x) > 0.5f || std::abs(size->y - it->second.applied.y) > 0.5f))
                            it->second.stock = *size;
                        V2 wanted{ it->second.stock.x + extra.x, it->second.stock.y + extra.y };
                        if (std::abs(size->x - wanted.x) > 0.5f || std::abs(size->y - wanted.y) > 0.5f)
                        {
                            void* sizeArgs[] = { &wanted };
                            Mono::Invoke(setSizeDelta, item, sizeArgs);
                        }
                        it->second.applied = wanted;
                    }
                    else if (depth < 2)
                        Fit(item, extra, depth + 1);
                }
            }

            void Update()
            {
                if (!Config::enabled || ++frame % 30 != 0)
                    return;
                Mono::Object* letterboxer = Mono::Invoke(Pictures::api.letterboxerInstance, nullptr);
                Mono::Object* content = letterboxer ? Mono::At<Mono::Object*>(letterboxer, contentView) : nullptr;
                Mono::Object* canvas = content ? Mono::Invoke(parent, content) : nullptr;
                const auto contentSize = content ? Mono::InvokeValue<V2>(getSizeDelta, content) : std::nullopt;
                const auto canvasSize = canvas ? Mono::InvokeValue<V2>(getSizeDelta, canvas) : std::nullopt;
                if (!contentSize || !canvasSize)
                    return;
                const V2 gap{ std::max(0.0f, canvasSize->x - contentSize->x), std::max(0.0f, canvasSize->y - contentSize->y) };
                if (gap.x < 0.5f && gap.y < 0.5f)
                    return;
                const V2 extra{ gap.x + 2.0f, gap.y + 2.0f };
                Fit(content, extra, 0);
            }
        }

        namespace Display
        {
            Mono::Method *setResolution, *getMode;
            int frame = 0;
            struct State { int width, height, mode; } seen{ -1, -1, -1 };

            bool Resolve(Mono::Class* screen)
            {
                setResolution = Mono::FindExact(screen, ":SetResolution(int,int,UnityEngine.FullScreenMode)");
                getMode = Mono::FindMethod(screen, "get_fullScreenMode", 0);
                return setResolution && getMode;
            }

            void Update()
            {
                if (!setResolution || Config::width <= 0 || Config::height <= 0 || ++frame % 30 != 1)
                    return;
                constexpr int fullScreenWindow = 1, windowed = 3;
                const int mode = Config::borderless ? fullScreenWindow : windowed;
                const State now{ screenWidth(), screenHeight(), Mono::InvokeValue<int>(getMode, nullptr).value_or(-1) };
                const bool changed = now.width != seen.width || now.height != seen.height || now.mode != seen.mode;
                seen = now;
                if (!changed || (now.width == Config::width && now.height == Config::height && now.mode == mode))
                    return;
                spdlog::info("Screen {}x{} mode {}, setting {}x{} mode {}", now.width, now.height, now.mode, Config::width, Config::height, mode);
                int width = Config::width, height = Config::height, wanted = mode;
                void* args[] = { &width, &height, &wanted };
                Mono::Invoke(setResolution, nullptr, args);
            }
        }

        void PreRender(Mono::Object* self)
        {
            Display::Update();            OverlayFit::Update();
            int& width = Mono::At<int>(self, fit.nativeWidth);
            int& height = Mono::At<int>(self, fit.nativeHeight);
            const int ppu = std::max(1, Mono::At<int>(self, fit.ppu));
            const Size current{ width, height };
            auto [it, inserted] = views.try_emplace(self, ViewState{ current, current });
            if (!inserted && !(current == it->second.written))
                it->second.stock = current;
            const Size stock = it->second.stock;
            const Size view = ViewFor(stock, ppu);
            lastStock = stock;
            lastPpu = ppu;
            if (inserted || !(view == it->second.written))
                spdlog::info("Map view {}: stock {}x{}, now {}x{}, screen {}x{}", self, stock.width, stock.height, view.width, view.height,
                    screenWidth(), screenHeight());
            width = view.width;
            height = view.height;
            it->second.written = view;
            StretchOverlays(stock, view);
            Pictures::Update({ static_cast<float>(view.width) / stock.width, static_cast<float>(view.height) / stock.height });
            preRenderHook.call(self);
        }

        void CameraInit(Mono::Object* self)
        {
            if (!Mono::At<bool>(self, camera.initialized))
            {
                int& tilesWide = Mono::At<int>(self, camera.width);
                int& tilesHigh = Mono::At<int>(self, camera.height);
                const Size view = ViewFor(lastStock, lastPpu);
                const int wide = std::max(tilesWide, (view.width + lastPpu - 1) / lastPpu);
                const int high = std::max(tilesHigh, (view.height + lastPpu - 1) / lastPpu);
                spdlog::info("Camera {}: stock {}x{} tiles, now {}x{}", self, tilesWide, tilesHigh, wide, high);
                tilesWide = wide;
                tilesHigh = high;
            }
            cameraInitHook.call(self);
        }

        bool Install()
        {
            Mono::Image* game = Mono::FindImage("Assembly-CSharp");
            Mono::Image* core = Mono::FindImage("UnityEngine.CoreModule");
            Mono::Class* fitClass = Mono::api.class_from_name(game, "", "PixelPerfectFitToScreen");
            Mono::Class* cameraClass = Mono::api.class_from_name(game, "", "CameraController");
            Mono::Class* mapClass = Mono::api.class_from_name(game, "", "MapHandler");
            Mono::Class* tintClass = Mono::api.class_from_name(game, "", "ScreenTintController");
            Mono::Class* screenClass = Mono::api.class_from_name(core, "UnityEngine", "Screen");
            Mono::Class* componentClass = Mono::api.class_from_name(core, "UnityEngine", "Component");
            Mono::Class* transformClass = Mono::api.class_from_name(core, "UnityEngine", "Transform");
            const auto nativeWidth = Mono::FieldOffset(fitClass, "nativePixelResWidth");
            const auto nativeHeight = Mono::FieldOffset(fitClass, "nativePixelResHeight");
            const auto ppu = Mono::FieldOffset(fitClass, "PPU");
            const auto camWidth = Mono::FieldOffset(cameraClass, "camWidth");
            const auto camHeight = Mono::FieldOffset(cameraClass, "camHeight");
            const auto camInitialized = Mono::FieldOffset(cameraClass, "hasInitialized");
            const auto tintMapImage = Mono::FieldOffset(tintClass, "mapImage");
            scene = { Mono::FindMethod(mapClass, "get_Instance", 0), Mono::FindMethod(mapClass, "get_width", 0), Mono::FindMethod(mapClass, "get_height", 0),
                Mono::FindMethod(tintClass, "get_Instance", 0), Mono::FindMethod(componentClass, "get_transform", 0),
                Mono::FindMethod(transformClass, "set_localScale", 1), tintMapImage.value_or(0) };
            screenWidth = reinterpret_cast<IntGetter>(Mono::Code(screenClass, "get_width", 0));
            screenHeight = reinterpret_cast<IntGetter>(Mono::Code(screenClass, "get_height", 0));
            void* preRender = Mono::Code(fitClass, "OnPreRender", 0);
            void* cameraInit = Mono::Code(cameraClass, "Initialize", 0);
            if (!nativeWidth || !nativeHeight || !ppu || !camWidth || !camHeight || !camInitialized || !tintMapImage || !scene.mapInstance
                || !scene.mapWidth || !scene.mapHeight || !scene.tintInstance || !scene.transform || !scene.setLocalScale || !screenWidth || !screenHeight
                || !preRender || !cameraInit)
            {
                spdlog::error("Unsupported game version: classes, fields or methods not found");
                return false;
            }
            if (!Display::Resolve(screenClass))
                spdlog::warn("Screen.SetResolution not found, resolution not forced");
            if (!OverlayFit::Resolve(game, core))
                spdlog::warn("Overlay layers: members not found, fades stay 16:9");
            if (!Pictures::Resolve(game, core, Mono::FindImage("UnityEngine.UI")))
                spdlog::warn("Picture overlays: classes or members not found, pictures stay 16:9");
            fit = { *nativeWidth, *nativeHeight, *ppu };
            camera = { *camWidth, *camHeight, *camInitialized };
            preRenderHook = safetyhook::create_inline(preRender, reinterpret_cast<void*>(&PreRender), safetyhook::InlineHook::StartDisabled);
            cameraInitHook = safetyhook::create_inline(cameraInit, reinterpret_cast<void*>(&CameraInit), safetyhook::InlineHook::StartDisabled);
            if (!preRenderHook.enable() || !cameraInitHook.enable())
            {
                spdlog::error("Hooks could not be enabled");
                return false;
            }
            spdlog::info("Hooks installed: map view {}, camera {}", static_cast<bool>(preRenderHook), static_cast<bool>(cameraInitHook));
            return preRenderHook && cameraInitHook;
        }
    }

    void ReadConfig(const std::filesystem::path& directory)
    {
        constexpr auto sharedIni = "ToTheMoon_ARFix.ini";
        std::ifstream file(directory / sharedIni);
        if (!file)
            file.open(directory.parent_path() / sharedIni);
        if (!file)
        {
            spdlog::warn("{} not found, using defaults", sharedIni);
            return;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", Config::enabled);
        inipp::get_value(ini.sections["Resolution"], "Width", Config::width);
        inipp::get_value(ini.sections["Resolution"], "Height", Config::height);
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
        }
        inipp::get_value(ini.sections["Resolution"], "Borderless", Config::borderless);
        inipp::get_value(ini.sections["View"], "FOV", Config::fov);
        inipp::get_value(ini.sections["View"], "HideShading", Config::hideShading);
        inipp::get_value(ini.sections["HUD"], "ScreenEdge", Config::hudScreenEdge);
        Config::fov = std::clamp(Config::fov, 1.0, 2.0);
    }

    DWORD WINAPI Main(void*)
    {
        wchar_t modulePath[MAX_PATH]{};
        GetModuleFileNameW(thisModule, modulePath, MAX_PATH);
        const auto directory = std::filesystem::path(modulePath).parent_path();
        spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, (directory / (sFixName + ".log")).string(), true));
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S] [%l] %v");
        spdlog::flush_on(spdlog::level::info);
        spdlog::info("{} v{}", sFixName, sFixVersion);
        ReadConfig(directory);
        spdlog::info("Config: enabled {}, {}x{} borderless {}, FOV {}, hide shading {}, HUD at screen edge {}", Config::enabled, Config::width, Config::height,
            Config::borderless, Config::fov, Config::hideShading, Config::hudScreenEdge);

        HMODULE mono = nullptr;
        Mono::Domain* domain = nullptr;
        for (int attempt = 0; attempt < 600 && !domain; ++attempt)
        {
            if (!mono && (mono = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !Mono::Load(mono))
                return 1;
            if (mono && Mono::api.get_root_domain() && Mono::FindImage("Assembly-CSharp") && Mono::FindImage("UnityEngine.CoreModule"))
                domain = Mono::api.get_root_domain();
            else
                Sleep(50);
        }
        if (!domain)
        {
            spdlog::error("Game scripts not loaded after 30 seconds, no hooks installed");
            return 1;
        }
        Mono::Thread* thread = Mono::api.thread_attach(domain);
        Game::Install();
        Mono::api.thread_detach(thread);
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        wchar_t host[MAX_PATH]{};
        GetModuleFileNameW(nullptr, host, MAX_PATH);
        if (!std::filesystem::path(host).filename().wstring().starts_with(L"To the Moon"))
            return TRUE;
        thisModule = module;
        DisableThreadLibraryCalls(module);
        if (const HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
