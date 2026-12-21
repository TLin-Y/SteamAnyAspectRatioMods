#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;
    std::wstring iniPath;

    namespace settings
    {
        bool enabled = true;
        bool borderless = true;
        bool skipIntro = true;
        bool keepScenery = false;
    }

    namespace screen
    {
        constexpr float WideAspect = 16.0f / 9.0f;
        std::atomic<int> width{ 1280 }, height{ 800 };
        std::atomic<bool> pastBoot{ false };
        std::atomic<bool> hudEdges{ true };

        float Aspect() { return static_cast<float>(width) / static_cast<float>(height); }

        void Resolve(int w, int h)
        {
            if (w <= 0 || h <= 0)
            {
                DEVMODEW mode{};
                mode.dmSize = sizeof(mode);
                EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode);
                w = static_cast<int>(mode.dmPelsWidth);
                h = static_cast<int>(mode.dmPelsHeight);
            }
            width = w;
            height = h;
        }
    }

    namespace mono
    {
        constexpr int Void = 0x01;
        constexpr int Boolean = 0x02;
        constexpr int Int32 = 0x08;
        constexpr int Single = 0x0C;
        constexpr int ValueType = 0x11;
        constexpr int Class = 0x12;
        constexpr std::uint32_t StaticFlag = 0x10;

        struct Api
        {
            void* (*get_root_domain)();
            void* (*thread_attach)(void*);
            void* (*image_loaded)(const char*);
            void* (*class_from_name)(void*, const char*, const char*);
            void* (*class_get_nested_types)(void*, void**);
            const char* (*class_get_name)(void*);
            void* (*class_get_method_from_name)(void*, const char*, int);
            void* (*class_get_methods)(void*, void**);
            const char* (*method_get_name)(void*);
            std::uint32_t (*method_get_flags)(void*, std::uint32_t*);
            void* (*method_signature)(void*);
            void* (*signature_get_return_type)(void*);
            void* (*signature_get_params)(void*, void**);
            int (*type_get_type)(void*);
            void* (*compile_method)(void*);
            void* (*runtime_invoke)(void*, void*, void**, void**);
            void* (*class_get_field_from_name)(void*, const char*);
            void* (*class_get_parent)(void*);
            std::uint32_t (*field_get_offset)(void*);
        } api{};

        template <typename T>
        bool Bind(HMODULE module, const char* name, T& function)
        {
            function = reinterpret_cast<T>(GetProcAddress(module, name));
            if (!function)
                SPDLOG_ERROR("Mono export {} not found.", name);
            return function != nullptr;
        }

        bool BindAll(HMODULE m)
        {
            return Bind(m, "mono_get_root_domain", api.get_root_domain) &
                Bind(m, "mono_thread_attach", api.thread_attach) &
                Bind(m, "mono_image_loaded", api.image_loaded) &
                Bind(m, "mono_class_from_name", api.class_from_name) &
                Bind(m, "mono_class_get_nested_types", api.class_get_nested_types) &
                Bind(m, "mono_class_get_name", api.class_get_name) &
                Bind(m, "mono_class_get_method_from_name", api.class_get_method_from_name) &
                Bind(m, "mono_class_get_methods", api.class_get_methods) &
                Bind(m, "mono_method_get_name", api.method_get_name) &
                Bind(m, "mono_method_get_flags", api.method_get_flags) &
                Bind(m, "mono_method_signature", api.method_signature) &
                Bind(m, "mono_signature_get_return_type", api.signature_get_return_type) &
                Bind(m, "mono_signature_get_params", api.signature_get_params) &
                Bind(m, "mono_type_get_type", api.type_get_type) &
                Bind(m, "mono_compile_method", api.compile_method) &
                Bind(m, "mono_runtime_invoke", api.runtime_invoke) &
                Bind(m, "mono_class_get_field_from_name", api.class_get_field_from_name) &
                Bind(m, "mono_class_get_parent", api.class_get_parent) &
                Bind(m, "mono_field_get_offset", api.field_get_offset);
        }

        void* NestedClass(void* owner, const char* name)
        {
            void* iterator = nullptr;
            while (void* nested = owner ? api.class_get_nested_types(owner, &iterator) : nullptr)
                if (const char* n = api.class_get_name(nested); n && std::strcmp(n, name) == 0)
                    return nested;
            return nullptr;
        }

        bool HasSignature(void* method, bool isStatic, int returnType, std::initializer_list<int> parameters)
        {
            std::uint32_t implementationFlags = 0;
            if (((api.method_get_flags(method, &implementationFlags) & StaticFlag) != 0) != isStatic)
                return false;
            void* signature = api.method_signature(method);
            if (!signature || api.type_get_type(api.signature_get_return_type(signature)) != returnType)
                return false;
            void* iterator = nullptr;
            for (int expected : parameters)
            {
                void* type = api.signature_get_params(signature, &iterator);
                if (!type || api.type_get_type(type) != expected)
                    return false;
            }
            return api.signature_get_params(signature, &iterator) == nullptr;
        }

        void* FindMethod(void* owner, const char* name, bool isStatic, int returnType, std::initializer_list<int> parameters)
        {
            void* iterator = nullptr;
            while (void* method = owner ? api.class_get_methods(owner, &iterator) : nullptr)
                if (std::strcmp(api.method_get_name(method), name) == 0 && HasSignature(method, isStatic, returnType, parameters))
                    return method;
            SPDLOG_ERROR("Method {} not found.", name);
            return nullptr;
        }

        void* Compile(void* method, const char* label)
        {
            void* code = method ? api.compile_method(method) : nullptr;
            if (!code)
                SPDLOG_ERROR("{} not compiled.", label);
            return code;
        }

        int FieldOffset(void* owner, const char* name)
        {
            void* field = owner ? api.class_get_field_from_name(owner, name) : nullptr;
            if (!field)
                SPDLOG_ERROR("Field {} not found.", name);
            return field ? static_cast<int>(api.field_get_offset(field)) : -1;
        }
    }

    template <typename Hook, typename Callback>
    bool Install(Hook& hook, void* target, Callback callback, const char* label)
    {
        if (!target)
        {
            SPDLOG_ERROR("Cannot hook {}: not found.", label);
            return false;
        }
        auto result = Hook::create(target, callback);
        if (!result)
        {
            SPDLOG_ERROR("Cannot hook {}.", label);
            return false;
        }
        hook = std::move(*result);
        SPDLOG_INFO("{} hooked.", label);
        return true;
    }

    namespace native
    {
        using Pattern = std::vector<int>;
        constexpr int any = -1;
        constexpr std::size_t NearSpace = 0x10000;

        std::uint8_t* base = nullptr;
        std::vector<std::span<std::uint8_t>> code;

        HMODULE Preload()
        {
            wchar_t exe[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            const std::filesystem::path exePath(exe);
            const auto plugin = exePath.parent_path() / (exePath.stem().wstring() + L"_Data") / L"Plugins" / L"x86_64" / L"GameNative.dll";
            const HMODULE module = LoadLibraryW(plugin.c_str());
            if (module && !safetyhook::Allocator::global()->allocate_near({ reinterpret_cast<std::uint8_t*>(module) }, NearSpace))
                SPDLOG_ERROR("No hook space near GameNative.");
            return module;
        }

        bool Load()
        {
            if (base)
                return true;
            base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(L"GameNative.dll"));
            if (!base)
                return false;
            const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
                if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
                    code.push_back({ base + section.VirtualAddress, section.Misc.VirtualSize });
            return true;
        }

        std::uint8_t* FindOne(const Pattern& pattern, const char* name)
        {
            const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == any || wanted == actual; };
            std::vector<std::uint8_t*> found;
            for (const auto area : code)
            {
                const auto next = [&](auto from) { return std::search(from, area.end(), pattern.begin(), pattern.end(), isSame); };
                for (auto match = next(area.begin()); match != area.end(); match = next(match + 1))
                    found.push_back(&*match);
            }
            if (found.size() != 1)
            {
                SPDLOG_ERROR("{} found {} times.", name, found.size());
                return nullptr;
            }
            return found.front();
        }

        template <class T = std::uint8_t>
        T* RipTarget(std::uint8_t* instructionEnd)
        {
            std::int32_t displacement = 0;
            std::memcpy(&displacement, instructionEnd - sizeof(displacement), sizeof(displacement));
            return reinterpret_cast<T*>(instructionEnd + displacement);
        }

        std::size_t Offset(const void* address)
        {
            return static_cast<const std::uint8_t*>(address) - base;
        }
    }

    namespace intro
    {
        constexpr std::uint8_t Title = 1;
        constexpr std::uint8_t Opening = 5;
        constexpr std::uint8_t Logos = 24;
        constexpr std::uint8_t ContentCheck = 27;
        constexpr std::uint8_t AutosaveNotice = 28;

        SafetyHookMid modeHook;
        std::uint8_t* startAtMenu = nullptr;
        bool booting = true;

        void NextMode(SafetyHookContext& ctx)
        {
            std::uint8_t mode = static_cast<std::uint8_t>(ctx.rax);
            if (booting && settings::skipIntro)
            {
                if (mode == Logos)
                    mode = ContentCheck;
                else if (mode == AutosaveNotice || mode == Opening)
                    mode = Title;
                if (mode == Title)
                    *startAtMenu = 1;
                ctx.rax = mode;
            }
            if (mode == Title || mode == Opening)
                screen::pastBoot = true;
            if (mode == Title)
                booting = false;
        }

        bool Install()
        {
            using native::any;
            const native::Pattern nextMode{
                0x0F, 0xB6, 0x05, any, any, any, any, 0x88, 0x05, any, any, any, any, 0x84, 0xC0, 0x0F, 0x84, any, any, any, any, 0x3C, 0x1D, 0x0F, 0x83,
            };
            const native::Pattern titleStart{
                0x0F, 0xB6, 0x05, any, any, any, any, 0x33, 0xC9, 0x88, 0x05, any, any, any, any, 0xC6, 0x05, any, any, any, any, 0x00,
                0xC6, 0x05, any, any, any, any, 0x00, 0xC6, 0x05,
            };
            constexpr std::size_t loadEnd = 7;
            auto* next = native::FindOne(nextMode, "Boot sequence");
            auto* title = native::FindOne(titleStart, "Title start");
            if (!next || !title)
                return false;
            startAtMenu = native::RipTarget(title + loadEnd);
            return ::Install(modeHook, next + loadEnd, NextMode, "Boot sequence");
        }
    }

    namespace image
    {
        constexpr int FramesBetweenChecks = 15;

        struct Effect
        {
            const wchar_t* key;
            const char* field;
            std::atomic<bool> wanted{ true };
            bool switchedOff = false;
            int offset = -1;
        };

        Effect effects[]{
            { L"Bloom", "m_bloom" },
            { L"DepthOfField", "m_dof" },
            { L"ScreenLight", "m_screenLight" },
            { L"Outline", "m_legacyOutline" },
        };
        void* getManager = nullptr;
        int activeOffset = -1;
        int framesLeft = 0;

        void Apply()
        {
            if (!getManager || --framesLeft > 0)
                return;
            framesLeft = FramesBetweenChecks;
            void* exception = nullptr;
            auto* manager = static_cast<std::uint8_t*>(mono::api.runtime_invoke(getManager, nullptr, nullptr, &exception));
            if (!manager || exception)
                return;
            for (auto& effect : effects)
            {
                auto* component = *reinterpret_cast<std::uint8_t**>(manager + effect.offset);
                if (!component || (effect.wanted && !effect.switchedOff))
                    continue;
                component[activeOffset] = effect.wanted;
                effect.switchedOff = !effect.wanted;
            }
        }

        void Find(void* game)
        {
            void* manager = mono::api.class_from_name(game, "Noble", "PostProcessManager");
            void* core = mono::api.image_loaded("Unity.RenderPipelines.Core.Runtime");
            void* component = core ? mono::api.class_from_name(core, "UnityEngine.Rendering", "VolumeComponent") : nullptr;
            void* getter = manager ? mono::api.class_get_method_from_name(mono::api.class_get_parent(manager), "GetSingletonInstance", 0) : nullptr;
            activeOffset = mono::FieldOffset(component, "active");
            bool found = getter && activeOffset >= 0;
            for (auto& effect : effects)
                found &= (effect.offset = mono::FieldOffset(manager, effect.field)) >= 0;
            getManager = found ? getter : nullptr;
            SPDLOG_INFO("Image effects {}.", found ? "found" : "not found");
        }
    }

    namespace view
    {
        SafetyHookInline aspectHook, fovHook, rectHook, closestHook, applyHook, updateHook;
        void* screenSetResolution = nullptr;
        void (*lateInstall)() = nullptr;
        std::atomic<bool> pending{ false };

        int Mode() { return settings::borderless ? 1 : 3; }

        std::uint64_t PackPoint(int x, int y)
        {
            return static_cast<std::uint32_t>(x) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 32);
        }

        void SetAspect(void* self, float)
        {
            aspectHook.unsafe_call<void>(self, screen::Aspect());
        }

        void SetFov(void* self, float fov)
        {
            const float aspect = screen::Aspect();
            if (aspect < screen::WideAspect)
            {
                constexpr float Rad = std::numbers::pi_v<float> / 180.0f;
                fov = 2.0f * std::atan(std::tan(fov * Rad / 2.0f) * screen::WideAspect / aspect) / Rad;
            }
            fovHook.unsafe_call<void>(self, fov);
        }

        void SetRect(void* self, float* rect)
        {
            rect[0] = 0.0f;
            rect[1] = 0.0f;
            rect[2] = 1.0f;
            rect[3] = 1.0f;
            rectHook.unsafe_call<void>(self, rect);
        }

        std::uint64_t Closest(void* self, std::uint64_t point)
        {
            closestHook.unsafe_call<std::uint64_t>(self, point);
            return PackPoint(screen::width, screen::height);
        }

        void Apply(void* self, std::uint64_t, int)
        {
            applyHook.unsafe_call<void>(self, PackPoint(screen::width, screen::height), Mode());
        }

        void Update(void* self)
        {
            updateHook.unsafe_call<void>(self);
            image::Apply();
            if (lateInstall)
            {
                lateInstall();
                lateInstall = nullptr;
            }
            if (!pending.exchange(false) || !screenSetResolution)
                return;
            int w = screen::width, h = screen::height, mode = Mode();
            void* args[3]{ &w, &h, &mode };
            void* exception = nullptr;
            mono::api.runtime_invoke(screenSetResolution, nullptr, args, &exception);
            aspectHook.unsafe_call<void>(self, screen::Aspect());
            SPDLOG_INFO("Resolution reloaded: {}x{}.", w, h);
        }
    }

    namespace ortho
    {
        constexpr float ModelTop = 240.0f;

        SafetyHookInline orthoHook, moviePassHook, uiOrthoHook;
        thread_local int inMoviePass = 0;
        thread_local int inUiOrtho = 0;

        void MoviePass(void* self, void* context, void* data)
        {
            ++inMoviePass;
            moviePassHook.unsafe_call<void>(self, context, data);
            --inMoviePass;
        }

        void UiOrtho(void* self, std::uint64_t force)
        {
            ++inUiOrtho;
            uiOrthoHook.unsafe_call<void>(self, force);
            --inUiOrtho;
        }

        void* Ortho(void* result, float left, float right, float bottom, float top, float zNear, float zFar)
        {
            const float a = screen::Aspect();
            float k = 1.0f;
            if (inUiOrtho && top == ModelTop && a < screen::WideAspect)
                k *= screen::WideAspect / a;
            if (inMoviePass)
                k *= (std::max)(a / screen::WideAspect, screen::WideAspect / a);
            return orthoHook.unsafe_call<void*>(result, left * k, right * k, bottom * k, top * k, zNear, zFar);
        }
    }

    namespace hud
    {
        constexpr int HudLayer = 8;
        constexpr int FieldLayer = 7;
        constexpr float Edge = 0.499f;
        constexpr float StatusBand = 0.2f;
        constexpr float LayoutWidth = 1280.0f;
        constexpr float LayoutHeight = 720.0f;
        constexpr float HintBand = 108.0f;

        SafetyHookInline positionHook, meshHook, statusHook, resultHook, popupHook, tintHook;
        SafetyHookMid hintHook, compassEnter, compassLeave;
        void (*flushBatch)() = nullptr;
        int matrixOffset = -1;

        thread_local int edged = 0;
        thread_local float band = StatusBand;
        thread_local bool upward = true;
        thread_local bool inTint = false;
        thread_local bool inCompass = false;
        thread_local bool fullScreen = false;
        thread_local bool coverScreen = false;
        thread_local int vertex = 0;
        thread_local int groupSize = 4;
        thread_local std::vector<std::int8_t> groupEdge;

        struct Bounds
        {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        };

        Bounds Measure(void* self, int count, const float* pos)
        {
            const auto* m = reinterpret_cast<const float*>(static_cast<std::uint8_t*>(self) + matrixOffset);
            Bounds b;
            for (int i = 0; i < count; ++i)
            {
                const float x = pos[i * 3], y = pos[i * 3 + 1], z = pos[i * 3 + 2];
                float w = m[3] * x + m[7] * y + m[11] * z + m[15];
                if (w == 0.0f)
                    w = 1.0f;
                const float sx = (m[0] * x + m[4] * y + m[8] * z + m[12]) / w;
                const float sy = (m[1] * x + m[5] * y + m[9] * z + m[13]) / w;
                b.x0 = (std::min)(b.x0, sx);
                b.x1 = (std::max)(b.x1, sx);
                b.y0 = (std::min)(b.y0, sy);
                b.y1 = (std::max)(b.y1, sy);
            }
            return b;
        }

        void Flush()
        {
            if (flushBatch)
                flushBatch();
        }

        template <SafetyHookInline& Hook, float Band, bool Upward>
        std::uint64_t Edged(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d)
        {
            Flush();
            ++edged;
            const float savedBand = band;
            const bool savedUpward = upward;
            band = Band;
            upward = Upward;
            const auto r = Hook.unsafe_call<std::uint64_t>(a, b, c, d);
            Flush();
            band = savedBand;
            upward = savedUpward;
            --edged;
            return r;
        }

        std::uint64_t Popup(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d)
        {
            Flush();
            const int saved = edged;
            edged = 0;
            const auto r = popupHook.unsafe_call<std::uint64_t>(a, b, c, d);
            Flush();
            edged = saved;
            return r;
        }

        std::uint64_t Tint(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t d)
        {
            Flush();
            inTint = true;
            const auto r = tintHook.unsafe_call<std::uint64_t>(a, b, c, d);
            Flush();
            inTint = false;
            return r;
        }

        void CompassEnter(SafetyHookContext&)
        {
            if (inCompass)
                return;
            Flush();
            inCompass = true;
            ++edged;
        }

        void CompassLeave(SafetyHookContext&)
        {
            if (!inCompass)
                return;
            Flush();
            inCompass = false;
            --edged;
        }

        void Hint(SafetyHookContext& ctx)
        {
            const float a = screen::Aspect();
            if (edged || !screen::hudEdges || a >= screen::WideAspect - 0.01f)
                return;
            const float shift = (LayoutWidth / a - LayoutHeight) / 2.0f;
            float& y = ctx.xmm1.f32[0];
            if (y > LayoutHeight / 2.0f + HintBand)
                y += shift;
            else if (y < LayoutHeight / 2.0f - HintBand)
                y -= shift;
        }

        void Mesh(void* self, int count, float* pos, int a3, void* a4, int a5, void* a6, int a7, void* a8, int a9, void* a10, int texture,
            int layer, int a13, int a14, std::uint32_t a15, int a16, int a17)
        {
            Bounds b;
            const bool measured = pos && count > 0 && matrixOffset > 0;
            if (measured)
                b = Measure(self, count, pos);
            const bool touchesEdge = b.x0 <= -Edge || b.x1 >= Edge || b.y0 <= -Edge || b.y1 >= Edge;
            const bool frame = count == 4 && b.x0 <= -Edge && b.x1 >= Edge && b.y0 <= -Edge && b.y1 >= Edge;
            fullScreen = (frame || (inTint && touchesEdge)) && texture < 0;
            coverScreen = frame && texture >= 0 && screen::pastBoot;
            vertex = 0;
            groupEdge.clear();
            if (edged && screen::hudEdges && measured && !frame && (layer == HudLayer || layer == FieldLayer))
            {
                groupSize = count % 4 == 0 ? 4 : count;
                groupEdge.assign((count + groupSize - 1) / groupSize, 0);
                for (std::size_t g = 0; g < groupEdge.size(); ++g)
                {
                    const int n = (std::min)(groupSize, count - static_cast<int>(g) * groupSize);
                    const Bounds gb = Measure(self, n, pos + g * groupSize * 3);
                    const float cy = (gb.y0 + gb.y1) / 2.0f;
                    groupEdge[g] = static_cast<std::int8_t>(cy > band ? 1 : (upward && cy < -band ? -1 : 0));
                }
            }
            meshHook.unsafe_call<void>(self, count, pos, a3, a4, a5, a6, a7, a8, a9, a10, texture, layer, a13, a14, a15, a16, a17);
            fullScreen = false;
            coverScreen = false;
            groupEdge.clear();
        }

        std::uint64_t Position(void* self, std::uint64_t position, float w, float h, void* matrix, std::uint64_t capture)
        {
            std::uint64_t r = positionHook.unsafe_call<std::uint64_t>(self, position, w, h, matrix, capture);
            const int index = vertex++;
            if ((capture & 0xFF) || h <= 0.0f)
                return r;
            const float a = w / h;
            if (std::abs(a - screen::WideAspect) < 0.01f)
                return r;
            const float k = (std::min)(a / screen::WideAspect, screen::WideAspect / a);
            float xy[2];
            std::memcpy(xy, &r, sizeof(xy));
            if (coverScreen)
            {
                xy[0] /= k;
                xy[1] /= k;
            }
            else
            {
                if (fullScreen)
                {
                    const float coverW = a < screen::WideAspect ? h * screen::WideAspect : w;
                    const float coverH = a < screen::WideAspect ? h : w / screen::WideAspect;
                    xy[0] *= w / coverW / k;
                    xy[1] *= h / coverH / k;
                }
                xy[0] *= k;
                xy[1] *= k;
                const std::size_t g = static_cast<std::size_t>(index / groupSize);
                if (a < screen::WideAspect && g < groupEdge.size())
                    xy[1] += groupEdge[g] * (h - w / screen::WideAspect) / 2.0f;
            }
            std::memcpy(&r, xy, sizeof(xy));
            return r;
        }
    }

    namespace world
    {
        constexpr std::size_t ProjectionOffset = 0x6CE0;

        constexpr float QuarterTurn = 1.5707963f;
        constexpr float GameHalfView = QuarterTurn / 2.0f;
        constexpr float WidestHalfView = 1.45f;
        constexpr float BodyMargin = 0.17f;

        SafetyHookMid frustumHook, markerHook;
        SafetyHookMid characterRightHook, characterLeftHook, objectRightHook, objectLeftHook;
        std::uint8_t** renderState = nullptr;
        float halfView = GameHalfView;
        SafetyHookMid sectionHook;
        std::uintptr_t sectionKept = 0;

        void Frustum(SafetyHookContext& ctx)
        {
            const float a = screen::Aspect();
            if (std::abs(a - screen::WideAspect) < 0.01f)
                return;
            if (a < screen::WideAspect)
                ctx.xmm1.f32[0] = 2.0f * std::atan(std::tan(ctx.xmm1.f32[0] / 2.0f) * screen::WideAspect / a);
            else
                halfView = std::clamp(std::atan(std::tan(ctx.xmm1.f32[0] / 2.0f) * a) + BodyMargin, GameHalfView, WidestHalfView);
            ctx.xmm2.f32[0] = a;
        }

        void HideSection(SafetyHookContext& ctx)
        {
            if (screen::Aspect() > screen::WideAspect + 0.01f)
                ctx.rip = sectionKept;
        }

        void ViewEdge(SafetyHookContext& ctx)
        {
            ctx.xmm2.f32[0] = std::copysign(QuarterTurn - halfView, ctx.xmm2.f32[0]);
        }

        void Marker(SafetyHookContext& ctx)
        {
            const std::uint8_t* state = *renderState;
            if (!state)
                return;
            const auto* m = reinterpret_cast<const float*>(state + ProjectionOffset);
            if (m[0] == 0.0f)
                return;
            const float stateAspect = m[5] / m[0];
            auto* v = reinterpret_cast<float*>(ctx.rdi);
            if (stateAspect > screen::WideAspect + 0.01f)
                v[0] *= stateAspect / screen::WideAspect;
            else if (stateAspect < screen::WideAspect - 0.01f)
                v[1] *= screen::WideAspect / stateAspect;
        }
    }

    namespace patterns
    {
        using native::any;

        const native::Pattern hudRoot{
            0x48, 0x8B, 0x0D, any, any, any, any, 0x40, 0x88, 0xB9, 0x4A, 0x08, 0x00, 0x00, 0x40, 0x38, 0x79, 0x56, 0x74, any,
            0xE8, any, any, any, any, 0x48, 0x8B, 0x0D, any, any, any, any, 0xF3, 0x48, 0x0F, 0x2C, 0x81, 0xA8, 0x00, 0x00, 0x00,
            0x85, 0xC0, 0x75, any, 0xE8, any, any, any, any, 0x48, 0x8B, 0x0D, any, any, any, any,
        };
        constexpr std::size_t statusCallEnd = 25;
        constexpr std::size_t resultCallEnd = 50;

        const native::Pattern tutorialCall{
            0x48, 0x8B, 0xBC, 0x24, 0x50, 0x01, 0x00, 0x00, 0x74, any, 0xE8, any, any, any, any, 0x66, 0x83, 0x3D, any, any, any, any, 0x00,
        };
        constexpr std::size_t tutorialCallEnd = 15;

        const native::Pattern tintCall{
            0x48, 0x89, 0x1D, any, any, any, any, 0xC7, 0x05, any, any, any, any, 0x09, 0x08, 0x00, 0x04, 0xC7, 0x05, any, any, any, any,
            0x00, 0x11, 0x00, 0x00, 0xE8, any, any, any, any, 0x33, 0xC9,
        };
        constexpr std::size_t tintCallEnd = 32;

        const native::Pattern compassCall{
            0xF3, 0x0F, 0x11, 0x7E, 0xFC, 0xF3, 0x0F, 0x11, 0x26, 0x89, 0x46, 0x04, 0xC7, 0x46, 0x08, 0x00, 0x00, 0x80, 0x3F,
            0xC7, 0x46, 0x0C, 0x00, 0x00, 0x80, 0x3F, 0xE8, any, any, any, any,
        };
        constexpr std::size_t compassCallStart = 26;
        constexpr std::size_t compassCallEnd = 31;

        const native::Pattern hint{
            0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x57, 0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x15, any, any, any, any,
            0x49, 0x8B, 0xF9, 0x0F, 0x29, 0x70, 0xE8, 0x0F, 0x28, 0xF2,
        };

        const native::Pattern flush{
            0x4C, 0x8B, 0xDC, 0x48, 0x81, 0xEC, 0xF8, 0x00, 0x00, 0x00, 0x0F, 0xB7, 0x05, any, any, any, any, 0x66, 0x85, 0xC0,
            0x0F, 0x84, any, any, any, any, 0x0F, 0xB6, 0x0D, any, any, any, any,
        };

        const native::Pattern frustum{
            0xF3, 0x0F, 0x10, 0x87, 0x8C, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x8F, 0xF0, 0x00, 0x00, 0x00, 0xF3, 0x0F, 0x10, 0x9F, 0x88, 0x00, 0x00, 0x00,
            0xF3, 0x0F, 0x10, 0x15, any, any, any, any, 0xF3, 0x0F, 0x10, 0x0D, any, any, any, any,
        };

        const native::Pattern characterView{
            0xE8, any, any, any, any, 0xF3, 0x0F, 0x10, 0x15, any, any, any, any, 0x48, 0x8D, 0x54, 0x24, 0x34, 0x48, 0x8D, 0x0D, any, any, any, any,
            0xE8, any, any, any, any, 0x33, 0xED, 0x39, 0x2D,
        };
        const native::Pattern objectView{
            0xE8, any, any, any, any, 0xF3, 0x0F, 0x10, 0x15, any, any, any, any, 0x48, 0x8D, 0x54, 0x24, 0x2C, 0x48, 0x8D, 0x0D, any, any, any, any,
            0xE8, any, any, any, any, 0x44, 0x39, 0x35,
        };
        constexpr std::size_t secondEdge = 25;

        const native::Pattern sectionHide{
            0xF7, 0x43, 0x10, 0x00, 0x20, 0x00, 0x00, 0x75, any, 0x83, 0x4B, 0x0C, 0x40, 0x48, 0x8B, 0x4B, 0x30, 0x48, 0x85, 0xC9, 0x74, any,
            0xF6, 0x43, 0x0C, 0x02, 0x74, any, 0x83, 0xBB, 0xD0, 0x00, 0x00, 0x00, 0x01,
        };
        constexpr std::size_t sectionHideStart = 9;

        const native::Pattern marker{
            0x49, 0x81, 0xC0, 0xA0, 0x6C, 0x00, 0x00, 0xF3, 0x0F, 0x5E, 0xF1, 0xF3, 0x44, 0x0F, 0x58, 0xC0, 0xF3, 0x44, 0x0F, 0x5E, 0xC1,
            0xE8, any, any, any, any, 0x4C, 0x8D, 0x44, 0x24, 0x40, 0x48, 0x8B, 0xCF, 0xE8, any, any, any, any,
            0x80, 0xBC, 0x24, 0x00, 0x01, 0x00, 0x00, 0x00,
        };
        constexpr std::size_t markerHookAt = 39;

        const native::Pattern renderState{
            0x4C, 0x8B, 0x05, any, any, any, any, 0x48, 0x8D, 0x4C, 0x24, 0x28, 0x48, 0x8B, 0xD3, 0xF3, 0x41, 0x0F, 0x10, 0x80, 0xFC, 0x6C, 0x00, 0x00,
        };
        constexpr std::size_t renderStateLoadEnd = 7;
    }

    void InstallNative()
    {
        if (!native::Load())
        {
            SPDLOG_ERROR("GameNative.dll not loaded.");
            return;
        }
        if (auto* p = native::FindOne(patterns::frustum, "Culling frustum"))
            Install(world::frustumHook, p + patterns::frustum.size(), world::Frustum, "Culling frustum");
        if (auto* p = native::FindOne(patterns::characterView, "Character view"))
        {
            Install(world::characterRightHook, p, world::ViewEdge, "Character view right");
            Install(world::characterLeftHook, p + patterns::secondEdge, world::ViewEdge, "Character view left");
        }
        if (auto* p = native::FindOne(patterns::objectView, "Object view"))
        {
            Install(world::objectRightHook, p, world::ViewEdge, "Object view right");
            Install(world::objectLeftHook, p + patterns::secondEdge, world::ViewEdge, "Object view left");
        }
        if (auto* p = settings::keepScenery ? native::FindOne(patterns::sectionHide, "Map section") : nullptr)
        {
            auto* hide = p + patterns::sectionHideStart;
            world::sectionKept = reinterpret_cast<std::uintptr_t>(hide + hide[-1]);
            Install(world::sectionHook, hide, world::HideSection, "Map section");
        }
        auto* state = native::FindOne(patterns::renderState, "Render state");
        auto* marker = native::FindOne(patterns::marker, "World to screen");
        if (state && marker)
        {
            world::renderState = native::RipTarget<std::uint8_t*>(state + patterns::renderStateLoadEnd);
            Install(world::markerHook, marker + patterns::markerHookAt, world::Marker, "World to screen");
        }
        auto* flush = native::FindOne(patterns::flush, "Sprite flush");
        auto* root = native::FindOne(patterns::hudRoot, "Battle HUD");
        auto* tutorial = native::FindOne(patterns::tutorialCall, "Result tutorial");
        auto* tint = native::FindOne(patterns::tintCall, "Screen tint");
        auto* compass = native::FindOne(patterns::compassCall, "Compass");
        auto* hint = native::FindOne(patterns::hint, "Button hint");
        if (!flush || !root || !tutorial || !tint || !compass || !hint)
        {
            SPDLOG_ERROR("HUD layout not recognised.");
            return;
        }
        hud::flushBatch = reinterpret_cast<void (*)()>(flush);
        bool ok = Install(hud::tintHook, native::RipTarget(tint + patterns::tintCallEnd), hud::Tint, "Screen tint");
        ok &= Install(hud::statusHook, native::RipTarget(root + patterns::statusCallEnd), hud::Edged<hud::statusHook, hud::StatusBand, false>, "Party status");
        ok &= Install(hud::resultHook, native::RipTarget(root + patterns::resultCallEnd), hud::Edged<hud::resultHook, 0.0f, true>, "Battle result");
        ok &= Install(hud::popupHook, native::RipTarget(tutorial + patterns::tutorialCallEnd), hud::Popup, "Result tutorial");
        ok &= Install(hud::compassEnter, compass + patterns::compassCallStart, hud::CompassEnter, "Compass enter");
        ok &= Install(hud::compassLeave, compass + patterns::compassCallEnd, hud::CompassLeave, "Compass leave");
        ok &= Install(hud::hintHook, hint, hud::Hint, "Button hint");
        SPDLOG_INFO("HUD edges {} at GameNative+0x{:X}.", ok ? "ready" : "incomplete", native::Offset(root));
    }

    bool InstallHooks()
    {
        if (native::Preload() && native::Load())
            intro::Install();
        HMODULE runtime = nullptr;
        void* game = nullptr;
        for (int i = 0; i < 12000 && !game; ++i, Sleep(10))
        {
            if (!runtime && (runtime = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !mono::BindAll(runtime))
                return false;
            if (runtime && mono::api.get_root_domain())
                game = mono::api.image_loaded("Assembly-CSharp");
        }
        if (!game)
        {
            SPDLOG_ERROR("Game assemblies not loaded.");
            return false;
        }
        mono::api.thread_attach(mono::api.get_root_domain());
        void* camera = mono::api.class_from_name(game, "Noble", "CameraManager");
        void* quality = mono::api.class_from_name(game, "Noble", "NobleQualitySettings");
        void* resolutions = mono::NestedClass(mono::api.class_from_name(game, "", "NobleQualitySettingsParam"), "ScreenResolution");
        void* primitives = mono::api.class_from_name(game, "Noble", "PrimitiveManager");
        void* moviePass = mono::api.class_from_name(game, "", "NobleMovieRendererPass");
        void* core = mono::api.image_loaded("UnityEngine.CoreModule");
        void* matrix = core ? mono::api.class_from_name(core, "UnityEngine", "Matrix4x4") : nullptr;
        void* unityScreen = core ? mono::api.class_from_name(core, "UnityEngine", "Screen") : nullptr;

        bool ok = Install(view::aspectHook, mono::Compile(mono::FindMethod(camera, "SetCameraAspect", false, mono::Void, { mono::Single }), "SetCameraAspect"), view::SetAspect, "Camera aspect");
        ok &= Install(view::fovHook, mono::Compile(mono::FindMethod(camera, "SetCameraFOV", false, mono::Void, { mono::Single }), "SetCameraFOV"), view::SetFov, "Camera FOV");
        ok &= Install(view::rectHook, mono::Compile(mono::FindMethod(camera, "SetCameraViewportRect", false, mono::Void, { mono::ValueType }), "SetCameraViewportRect"), view::SetRect, "Camera viewport");
        ok &= Install(view::closestHook, mono::Compile(mono::FindMethod(resolutions, "FindClosestResolution", false, mono::ValueType, { mono::ValueType }), "FindClosestResolution"), view::Closest, "Resolution list");
        ok &= Install(view::applyHook, mono::Compile(mono::FindMethod(quality, "ApplyScreenResolution", false, mono::Void, { mono::ValueType, mono::ValueType }), "ApplyScreenResolution"), view::Apply, "Resolution apply");
        ok &= Install(view::updateHook, mono::Compile(mono::FindMethod(camera, "OnPostNativeGameUpdate", false, mono::Void, {}), "OnPostNativeGameUpdate"), view::Update, "Camera update");
        view::screenSetResolution = mono::FindMethod(unityScreen, "SetResolution", true, mono::Void, { mono::Int32, mono::Int32, mono::ValueType });
        view::lateInstall = InstallNative;

        ok &= Install(ortho::orthoHook, mono::Compile(mono::FindMethod(matrix, "Ortho", true, mono::ValueType,
            { mono::Single, mono::Single, mono::Single, mono::Single, mono::Single, mono::Single }), "Ortho"), ortho::Ortho, "Ortho");
        ok &= Install(ortho::moviePassHook, mono::Compile(moviePass ? mono::api.class_get_method_from_name(moviePass, "Execute", 2) : nullptr, "Movie pass"), ortho::MoviePass, "Movie pass");
        ok &= Install(ortho::uiOrthoHook, mono::Compile(mono::FindMethod(primitives, "CalcUIOrthoMatrix", false, mono::Void, { mono::Boolean }), "CalcUIOrthoMatrix"), ortho::UiOrtho, "UI ortho");

        image::Find(game);

        hud::matrixOffset = mono::FieldOffset(primitives, "m_ScreenMatrix");
        ok &= Install(hud::positionHook, mono::Compile(mono::FindMethod(primitives, "GetScreenPositionForUnity", false, mono::ValueType,
            { mono::ValueType, mono::Single, mono::Single, mono::ValueType, mono::Boolean }), "GetScreenPositionForUnity"), hud::Position, "UI position");
        ok &= Install(hud::meshHook, mono::Compile(primitives ? mono::api.class_get_method_from_name(primitives, "SetMeshCreate", 17) : nullptr, "SetMeshCreate"), hud::Mesh, "UI mesh");

        return ok;
    }

    bool ReadBool(const wchar_t* section, const wchar_t* key, bool fallback)
    {
        wchar_t value[16]{};
        GetPrivateProfileStringW(section, key, fallback ? L"true" : L"false", value, 16, iniPath.c_str());
        return _wcsicmp(value, L"true") == 0 || _wcsicmp(value, L"1") == 0;
    }

    void ReadImage()
    {
        for (auto& effect : image::effects)
            effect.wanted = ReadBool(L"Image", effect.key, true);
    }

    void ReadResolution()
    {
        screen::Resolve(GetPrivateProfileIntW(L"Resolution", L"Width", 1280, iniPath.c_str()), GetPrivateProfileIntW(L"Resolution", L"Height", 800, iniPath.c_str()));
    }

    DWORD WINAPI WatchIni(void*)
    {
        FILETIME last{};
        for (;; Sleep(1000))
        {
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            if (!GetFileAttributesExW(iniPath.c_str(), GetFileExInfoStandard, &attributes))
                continue;
            const bool first = last.dwLowDateTime == 0 && last.dwHighDateTime == 0;
            if (CompareFileTime(&attributes.ftLastWriteTime, &last) == 0)
                continue;
            last = attributes.ftLastWriteTime;
            if (first)
                continue;
            screen::hudEdges = ReadBool(L"HUD", L"Edges", true);
            const int oldWidth = screen::width, oldHeight = screen::height;
            ReadResolution();
            ReadImage();
            if (screen::width != oldWidth || screen::height != oldHeight)
                view::pending = true;
        }
    }

    DWORD WINAPI Main(void*)
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(thisModule, path, MAX_PATH);
        const auto directory = std::filesystem::path(path).parent_path();
        auto logger = spdlog::basic_logger_mt(sFixName, (directory / (sFixName + ".log")).string(), true);
        spdlog::set_default_logger(logger);
        spdlog::set_pattern("[%H:%M:%S.%e] %v");
        spdlog::flush_on(spdlog::level::info);
        iniPath = (directory / (sFixName + ".ini")).wstring();
        settings::enabled = ReadBool(L"AspectRatio", L"Enabled", true);
        settings::borderless = ReadBool(L"Display", L"Borderless", true);
        settings::skipIntro = ReadBool(L"Intro", L"Skip", true);
        settings::keepScenery = ReadBool(L"Experimental", L"KeepScenery", false);
        screen::hudEdges = ReadBool(L"HUD", L"Edges", true);
        ReadResolution();
        ReadImage();
        SPDLOG_INFO("{} v{}: enabled {}, {}x{}, borderless {}, skip intro {}, HUD edges {}, keep scenery {}.", sFixName, sFixVersion, settings::enabled, screen::width.load(),
            screen::height.load(), settings::borderless, settings::skipIntro, screen::hudEdges.load(), settings::keepScenery);
        if (!settings::enabled)
            return 0;
        SPDLOG_INFO("Hooks {}.", InstallHooks() ? "installed" : "incomplete");
        if (HANDLE watcher = CreateThread(nullptr, 0, WatchIni, nullptr, 0, nullptr))
            CloseHandle(watcher);
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (_wcsicmp(std::filesystem::path(exe).filename().c_str(), L"Tales of Graces f Remastered.exe") != 0)
            return TRUE;
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
