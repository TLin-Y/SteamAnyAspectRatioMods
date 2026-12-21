#include "stdafx.h"
#include "version.h"
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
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
        int width = 1280;
        int height = 800;
        bool borderless = true;
        bool extendField = true;
        bool extendWorldMap = true;
        bool fillBattle = true;
        bool hudEdges = true;
        bool skipIntro = true;
    }

    namespace screen
    {
        constexpr float DesignWidth = 1920.0f;
        constexpr float DesignHeight = 1080.0f;
        constexpr float CentreX = 960.0f;
        constexpr float CentreY = 544.0f;
        constexpr float WideAspect = 16.0f / 9.0f;

        std::atomic<int> width{ 1280 }, height{ 800 };

        float Aspect() { return static_cast<float>(width) / static_cast<float>(height); }
        float ScaleX() { return (std::max)(1.0f, Aspect() / WideAspect); }
        float ScaleY() { return (std::max)(1.0f, WideAspect / Aspect()); }

        bool IsDesignBox(int w, int h)
        {
            const int sw = width, sh = height;
            if (sw * 9 <= sh * 16)
                return w == sw && std::abs(h - sw * 9 / 16) <= 1;
            return h == sh && std::abs(w - sh * 16 / 9) <= 1;
        }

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

        void* CompileByName(void* owner, const char* name, int parameterCount)
        {
            return Compile(owner ? api.class_get_method_from_name(owner, name, parameterCount) : nullptr, name);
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
        SPDLOG_INFO("{} hooked at {}.", label, target);
        return true;
    }

    namespace native
    {
        std::uintptr_t base = 0;
        std::uint8_t* code = nullptr;
        std::size_t codeSize = 0;

        HMODULE Preload()
        {
            constexpr std::size_t HookSpace = 0x10000;
            wchar_t exe[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            const std::filesystem::path exePath(exe);
            const auto plugin = exePath.parent_path() / (exePath.stem().wstring() + L"_Data") / L"Plugins" / L"x86_64" / L"GameNative.dll";
            const HMODULE module = LoadLibraryExW(plugin.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (!module)
                SPDLOG_ERROR("GameNative.dll not loaded early, error {}.", GetLastError());
            else if (!safetyhook::Allocator::global()->allocate_near({ reinterpret_cast<std::uint8_t*>(module) }, HookSpace))
                SPDLOG_ERROR("No hook space near GameNative.");
            return module;
        }

        bool Load()
        {
            HMODULE module = GetModuleHandleW(L"GameNative.dll");
            if (!module)
                return false;
            base = reinterpret_cast<std::uintptr_t>(module);
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                if (std::memcmp(section->Name, ".text", 5) == 0)
                {
                    code = reinterpret_cast<std::uint8_t*>(base + section->VirtualAddress);
                    codeSize = section->Misc.VirtualSize;
                }
            return code != nullptr;
        }

        std::uint8_t* Find(const char* label, const char* pattern)
        {
            std::vector<int> bytes;
            for (const char* p = pattern; *p;)
            {
                if (*p == ' ')
                    ++p;
                else if (*p == '?')
                {
                    bytes.push_back(-1);
                    p += 2;
                }
                else
                {
                    bytes.push_back(static_cast<int>(std::strtoul(std::string(p, 2).c_str(), nullptr, 16)));
                    p += 2;
                }
            }
            std::uint8_t* found = nullptr;
            int matches = 0;
            for (std::size_t i = 0; code && i + bytes.size() <= codeSize; ++i)
            {
                std::size_t j = 0;
                while (j < bytes.size() && (bytes[j] < 0 || code[i + j] == bytes[j]))
                    ++j;
                if (j == bytes.size())
                {
                    found = code + i;
                    ++matches;
                }
            }
            if (matches != 1)
            {
                SPDLOG_ERROR("Pattern {} matched {} times.", label, matches);
                return nullptr;
            }
            SPDLOG_INFO("Pattern {} at GameNative+{:X}.", label, reinterpret_cast<std::uintptr_t>(found) - base);
            return found;
        }

        std::uint8_t* RipTarget(std::uint8_t* displacement)
        {
            return displacement + 4 + *reinterpret_cast<std::int32_t*>(displacement);
        }

        template <typename T>
        void Write(void* at, T value)
        {
            DWORD old = 0;
            VirtualProtect(at, sizeof(T), PAGE_EXECUTE_READWRITE, &old);
            std::memcpy(at, &value, sizeof(T));
            VirtualProtect(at, sizeof(T), old, &old);
        }
    }

    namespace field
    {
        constexpr int CellPixels = 16;
        constexpr int DesignPerPixel = 6;
        constexpr int PoolNodes = 16384;
        constexpr int NodeSize = 0x20;

        SafetyHookInline builderHook, layerOriginHook;
        SafetyHookMid cellDrawHook;
        std::uint8_t* rowLimitA = nullptr;
        std::uint8_t* rowLimitB = nullptr;
        std::uint8_t* columnLimitA = nullptr;
        std::uint8_t* columnLimitB = nullptr;
        std::uint8_t rowStockA = 0, rowStockB = 0, columnStock = 0;
        std::uint8_t* pool = nullptr;
        std::atomic<int> extraX{ 0 }, extraY{ 0 };
        std::atomic<DWORD> lastBuild{ 0 };
        thread_local int inBuilder = 0;

        bool Active() { return GetTickCount() - lastBuild < 300; }

        void BuildCells(void*, std::uint32_t layer)
        {
            lastBuild = GetTickCount();
            ++inBuilder;
            builderHook.unsafe_call<void>(pool, layer);
            --inBuilder;
        }

        void LayerOrigin(std::int16_t* x, std::int16_t* y, int layer)
        {
            layerOriginHook.unsafe_call<void>(x, y, layer);
            if (inBuilder)
            {
                *x = static_cast<std::int16_t>(*x - extraX);
                *y = static_cast<std::int16_t>(*y - extraY);
            }
        }

        void OnCellDraw(SafetyHookContext& ctx)
        {
            ctx.rcx = static_cast<std::uint32_t>(static_cast<int>(ctx.rcx) - extraX);
            ctx.rdx = static_cast<std::uint32_t>(static_cast<int>(ctx.rdx) - extraY);
        }

        void ApplyMargins()
        {
            if (!pool)
                return;
            const float kx = screen::ScaleX(), ky = screen::ScaleY();
            extraX = static_cast<int>(std::ceil((screen::DesignWidth * kx - screen::DesignWidth) / 2.0f / DesignPerPixel));
            extraY = static_cast<int>(std::ceil((screen::DesignHeight * ky - screen::DesignHeight) / 2.0f / DesignPerPixel));
            const int extraColumns = (extraX + CellPixels - 1) / CellPixels * 2;
            const int extraRows = (extraY + CellPixels - 1) / CellPixels * 2;
            native::Write<std::uint8_t>(columnLimitA, static_cast<std::uint8_t>(columnStock + extraColumns));
            native::Write<std::uint8_t>(columnLimitB, static_cast<std::uint8_t>(columnStock + extraColumns));
            native::Write<std::uint8_t>(rowLimitA, static_cast<std::uint8_t>(rowStockA + extraRows));
            native::Write<std::uint8_t>(rowLimitB, static_cast<std::uint8_t>(rowStockB + extraRows));
            SPDLOG_INFO("Field margins {}x{} PS1 pixels, +{} columns, +{} rows.", extraX.load(), extraY.load(), extraColumns, extraRows);
        }

        void Install()
        {
            auto* clip = native::Find("field clip", "41 BA 10 00 00 00 41 8B CA 85 FF 79 ?? 44 8D 57 10 41 F6 C6 01 74 ?? 3D 0D 01 00 00 74 ?? 3D 3B 01 00 00 74 ?? 8B EF F7 DD 33 FF 85 DB 79 ?? 8D 4A 10");
            auto* cellDraw = native::Find("cell draw", "48 89 5C 24 20 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 50 44 8B F9 45 33 ED 41 0F B7 48 04");
            auto* origin = native::Find("layer origin", "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 0F B6 35 ?? ?? ?? ?? 48 8B DA 49 63 C0 48 8B F9");
            auto* builder = native::Find("cell builder", "66 89 54 24 10 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 38 44 0F B7 E2 48 8B D9 33 D2");
            auto* rowsA = native::Find("row limit A", "B8 00 04 00 00 8B F9 66 85 05 ?? ?? ?? ?? 74 ?? 83 FD 0C EB ??");
            auto* rowsB = native::Find("row limit B", "83 FD 0F 0F 8F ?? ?? ?? ?? 66 45 85 ED");
            auto* columnsA = native::Find("column limit A", "0F 49 F9 49 8B CE 83 FF 14 0F 8F");
            auto* columnsB = native::Find("column limit B", "83 FF 14 0F 8E ?? ?? ?? ?? 8B 6C 24 24 45 8B D6");
            if (!clip || !cellDraw || !origin || !builder || !rowsA || !rowsB || !columnsA || !columnsB)
            {
                SPDLOG_ERROR("Field extension off.");
                return;
            }
            rowLimitA = rowsA + 18;
            rowLimitB = rowsB + 2;
            columnLimitA = columnsA + 8;
            columnLimitB = columnsB + 2;
            rowStockA = *rowLimitA;
            rowStockB = *rowLimitB;
            columnStock = *columnLimitA;
            pool = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, NodeSize * PoolNodes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            if (!pool ||
                !::Install(layerOriginHook, origin, LayerOrigin, "layer origin") ||
                !::Install(cellDrawHook, cellDraw, OnCellDraw, "cell draw") ||
                !::Install(builderHook, builder, BuildCells, "cell builder"))
            {
                layerOriginHook = {};
                cellDrawHook = {};
                builderHook = {};
                pool = nullptr;
                SPDLOG_ERROR("Field extension off.");
                return;
            }
            native::Write<std::uint8_t>(clip + 11, 0xEB);
            native::Write<std::uint8_t>(clip + 45, 0xEB);
            ApplyMargins();
        }
    }

    namespace worldmap
    {
        constexpr float PspAspect = 480.0f / 272.0f;
        constexpr float StockTan = 0.22169466f;

        float* aspect = nullptr;
        float* halfTan = nullptr;

        void Apply()
        {
            if (!aspect)
                return;
            native::Write<float>(aspect, PspAspect * screen::ScaleX());
            native::Write<float>(halfTan, StockTan * screen::ScaleY());
        }

        void Install()
        {
            auto* tanSite = native::Find("frustum height", "0F 28 DC F3 0F 11 64 24 28 F3 0F 59 1D ?? ?? ?? ?? 48 8B CF");
            auto* aspectSite = native::Find("frustum width", "0F 28 D1 F3 0F 11 4C 24 24 F3 0F 59 15 ?? ?? ?? ??");
            if (!tanSite || !aspectSite)
            {
                SPDLOG_ERROR("World map extension off.");
                return;
            }
            auto* t = reinterpret_cast<float*>(native::RipTarget(tanSite + 13));
            auto* a = reinterpret_cast<float*>(native::RipTarget(aspectSite + 13));
            if (std::fabs(*a - PspAspect) > 1e-5f || std::fabs(*t - StockTan) > 1e-6f)
            {
                SPDLOG_ERROR("World map frustum values differ ({} {}); extension off.", *a, *t);
                return;
            }
            aspect = a;
            halfTan = t;
            Apply();
        }
    }

    namespace battle
    {
        SafetyHookMid stageHook;
        std::atomic<DWORD> lastStage{ 0 };

        bool Active() { return !field::Active() && GetTickCount() - lastStage < 300; }

        void OnStage(SafetyHookContext&)
        {
            lastStage = GetTickCount();
        }

        void Install()
        {
            if (auto* site = native::Find("battle stage", "48 0F BF 05 ?? ?? ?? ?? 49 8B 8C C6 ?? ?? ?? ?? 48 85 C9 74 ?? 80 3D ?? ?? ?? ?? 00 75 ?? FF D1"))
                ::Install(stageHook, site + 8, OnStage, "battle stage");
        }
    }

    namespace movies
    {
        constexpr std::uint32_t Black = 0xFF000000;

        SafetyHookMid openHook;
        void (*setBackground)(std::uint32_t) = nullptr;
        std::uint8_t* logoBackground = nullptr;

        void OnOpen(SafetyHookContext&)
        {
            setBackground(Black);
        }

        void Install()
        {
            logoBackground = native::Find("logo background", "B9 FF FF FF FF 48 89 05 ?? ?? ?? ?? 89 05 ?? ?? ?? ?? 66 89 05 ?? ?? ?? ?? 66 89 05 ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 02 E8");
            auto* open = native::Find("movie open", "48 83 EC 38 44 8B C2 83 F9 10 77 ?? 48 63 C1 4C 8D 15");
            if (!logoBackground || !open)
            {
                SPDLOG_ERROR("Movie functions not recognised.");
                return;
            }
            setBackground = reinterpret_cast<void (*)(std::uint32_t)>(native::RipTarget(logoBackground + 40));
            ::Install(openHook, open, OnOpen, "Movie background");
        }
    }

    namespace intro
    {
        constexpr int AfterLogos = 5;
        constexpr int NextLogo = 0;
        constexpr int NoticeFinished = 5;
        constexpr int TitleMode = 7;
        constexpr int TitleWithoutAnimation = 0xF4241;
        constexpr std::uintptr_t LogosShown = 2;
        constexpr std::uintptr_t StartButton = 8;

        SafetyHookMid logosHook, logoDrawHook, logoBackgroundHook, noticeHook, movieHook, titleHook, pressHook;
        int* logo = nullptr;
        int* logoPhase = nullptr;
        std::uintptr_t logosReturn = 0, noticeReturn = 0;
        bool booting = true;
        bool openingMenu = false;

        void SkipLogos(SafetyHookContext& ctx)
        {
            if (!booting)
                return;
            *logo = AfterLogos;
            *logoPhase = NextLogo;
            ctx.rip = logosReturn;
        }

        void DarkenBackground(SafetyHookContext& ctx)
        {
            if (booting)
                ctx.rcx = movies::Black;
        }

        void HideLogos(SafetyHookContext& ctx)
        {
            if (booting && ctx.rcx == LogosShown)
                ctx.rcx = NextLogo;
        }

        void SkipNotice(SafetyHookContext& ctx)
        {
            if (booting)
                ctx.rax = NoticeFinished;
        }

        void SkipMovie(SafetyHookContext& ctx)
        {
            if (!booting)
                return;
            ctx.rax = TitleMode;
            ctx.rip = noticeReturn;
        }

        void StartTitle(SafetyHookContext& ctx)
        {
            if (!std::exchange(booting, false))
                return;
            ctx.rax = TitleWithoutAnimation;
            openingMenu = true;
        }

        void OpenMenu(SafetyHookContext& ctx)
        {
            if (std::exchange(openingMenu, false))
                ctx.rsi |= StartButton;
        }

        void Install()
        {
            auto* state = native::Find("logo state", "41 BB FF 00 00 00 66 44 39 1D ?? ?? ?? ?? 44 8B 0D ?? ?? ?? ??");
            auto* logos = native::Find("logos loaded", "C7 05 ?? ?? ?? ?? 02 00 00 00 EB ?? 41 83 F9 04 7E ?? B8 07 00 00 00 66 89 05 ?? ?? ?? ?? B8 1E 00 00 00");
            auto* notice = native::Find("notice loaded", "B8 04 00 00 00 89 05 ?? ?? ?? ?? 33 C9 E8 ?? ?? ?? ?? B1 01 E8");
            auto* movie = native::Find("notice end", "C6 05 ?? ?? ?? ?? 01 B8 07 00 00 00 66 89 05 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 06 00 00 00 33 C0");
            auto* title = native::Find("title start", "2D 40 42 0F 00 74 ?? 83 E8 01 74 ?? 83 F8 01 75 ?? E8");
            auto* draw = native::Find("logo drawing", "8B 0D ?? ?? ?? ?? 83 E9 01 0F 84 ?? ?? ?? ?? 83 E9 01 0F 84 ?? ?? ?? ?? 83 F9 01 0F 85 ?? ?? ?? ?? 48 8B 0D");
            auto* press = native::Find("title press", "40 F6 C6 08 0F 84 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? F6 40 0C 02");
            if (!state || !logos || !draw || !movies::logoBackground || !notice || !movie || !title || !press)
            {
                SPDLOG_ERROR("Boot sequence not recognised.");
                return;
            }
            logosReturn = reinterpret_cast<std::uintptr_t>(logos + 10);
            logoPhase = reinterpret_cast<int*>(native::RipTarget(logos + 2) + 4);
            logo = reinterpret_cast<int*>(native::RipTarget(state + 17));
            noticeReturn = reinterpret_cast<std::uintptr_t>(movie + 31);
            ::Install(logosHook, logos, SkipLogos, "Logos");
            ::Install(logoDrawHook, draw + 6, HideLogos, "Logo drawing");
            ::Install(logoBackgroundHook, movies::logoBackground + 5, DarkenBackground, "Logo background");
            ::Install(noticeHook, notice + 5, SkipNotice, "Autosave notice");
            ::Install(movieHook, movie, SkipMovie, "Opening movie");
            ::Install(titleHook, title, StartTitle, "Title animation");
            ::Install(pressHook, press, OpenMenu, "Title menu");
        }
    }

    namespace window
    {
        constexpr int UnityBorderless = 1;
        constexpr int UnityWindowed = 3;

        SafetyHookInline resolutionHook, closestHook, aspectHook;
        void* cameraGetMain = nullptr;
        void* cameraSetRect = nullptr;
        void* cameraSetBackground = nullptr;
        void* screenSetResolution = nullptr;
        thread_local int forcing = 0;
        std::atomic<bool> pending{ false };

        int Mode() { return settings::borderless ? UnityBorderless : UnityWindowed; }

        std::uint64_t PackPoint(int x, int y)
        {
            return static_cast<std::uint32_t>(x) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 32);
        }

        void FullCamera()
        {
            void* exception = nullptr;
            void* camera = mono::api.runtime_invoke(cameraGetMain, nullptr, nullptr, &exception);
            if (!camera || exception)
                return;
            float rect[4]{ 0.0f, 0.0f, 1.0f, 1.0f };
            void* rectArgs[1]{ rect };
            mono::api.runtime_invoke(cameraSetRect, camera, rectArgs, &exception);
            float black[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
            void* colourArgs[1]{ black };
            if (cameraSetBackground)
                mono::api.runtime_invoke(cameraSetBackground, camera, colourArgs, &exception);
        }

        void SetScreenResolution(void* self, std::uint64_t requested, int mode)
        {
            ++forcing;
            resolutionHook.call<void>(self, PackPoint(screen::width, screen::height), Mode());
            --forcing;
            FullCamera();
            SPDLOG_INFO("Game resolution {}x{} mode {} -> {}x{} mode {}.", static_cast<int>(requested & 0xFFFFFFFF),
                static_cast<int>(requested >> 32), mode, screen::width.load(), screen::height.load(), Mode());
        }

        std::uint64_t FindClosestResolution(void* self, std::uint64_t point)
        {
            return forcing > 0 ? point : closestHook.call<std::uint64_t>(self, point);
        }

        void SetCameraAspect(void* self, float)
        {
            aspectHook.call<void>(self, screen::Aspect());
        }

        void ApplyPending()
        {
            if (!pending.exchange(false) || !screenSetResolution)
                return;
            int w = screen::width, h = screen::height, mode = Mode();
            void* args[3]{ &w, &h, &mode };
            void* exception = nullptr;
            mono::api.runtime_invoke(screenSetResolution, nullptr, args, &exception);
            FullCamera();
            field::ApplyMargins();
            worldmap::Apply();
            SPDLOG_INFO("Resolution reloaded: {}x{}.", w, h);
        }
    }

    namespace render
    {
        constexpr int VertexStride = 48;
        constexpr int CopyDrawer = 2;
        constexpr float SkyDepth = -8192.0f;
        constexpr float HudNear = 500.0f;
        constexpr float HudFar = 4000.0f;

        SafetyHookInline applyHook, allocateHook;
        void* (*getState)(void*, int) = nullptr;
        void* (*getStaticState)(int) = nullptr;
        void* (*getVertexBuffer)(void*) = nullptr;
        void* drawerManager = nullptr;
        void* graphicsFunctions = nullptr;
        int usedVertexOffset = -1;
        int offDrawer = -1, offProjection = -1, offScissor = -1, offViewport = -1, offTexture = -1, offCopyTexture = -1, offMovie = -1;
        std::vector<int> copyTextures;
        bool allocateTried = false;

        struct Box
        {
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z = 0.0f;
        };

        float* Vertex(std::uint8_t* base, int first, int i)
        {
            return reinterpret_cast<float*>(base + static_cast<std::size_t>(first + i) * VertexStride);
        }

        Box Bounds(std::uint8_t* base, int first, int count)
        {
            Box box;
            for (int i = 0; i < count; ++i)
            {
                const float* v = Vertex(base, first, i);
                box.x0 = (std::min)(box.x0, v[0]);
                box.x1 = (std::max)(box.x1, v[0]);
                box.y0 = (std::min)(box.y0, v[1]);
                box.y1 = (std::max)(box.y1, v[1]);
                box.z = v[2];
            }
            return box;
        }

        void FillBattleBackground(std::uint8_t* base, int first, int count, const Box& box, float top, float bottom)
        {
            const bool fillTop = box.y1 > 1000.0f && box.y1 < top - 1.0f;
            const bool fillBottom = box.y0 < 88.0f && box.y0 > bottom + 1.0f;
            for (int i = 0; i < count && (fillTop || fillBottom); ++i)
            {
                float* v = Vertex(base, first, i);
                if (fillTop && std::fabs(v[1] - box.y1) < 0.5f)
                    v[1] = top;
                if (fillBottom && std::fabs(v[1] - box.y0) < 0.5f)
                    v[1] = bottom;
            }
        }

        void WidenSky(std::uint8_t* base, int first, int count, const Box& box, float kx, float bottom)
        {
            const float left = screen::CentreX - screen::CentreX * kx - 8.0f;
            const float right = screen::CentreX + screen::CentreX * kx + 8.0f;
            for (int i = 0; i < count; ++i)
            {
                float* v = Vertex(base, first, i);
                if (std::fabs(v[0] - box.x0) < 0.5f)
                    v[0] = (std::min)(v[0], left);
                else if (std::fabs(v[0] - box.x1) < 0.5f)
                    v[0] = (std::max)(v[0], right);
                if (std::fabs(v[1] - box.y0) < 0.5f)
                    v[1] = bottom - 8.0f;
            }
        }

        void MoveHudToEdge(std::uint8_t* base, int first, int count, const Box& box, float extra)
        {
            const float dy = box.y1 < 300.0f ? -extra : extra;
            for (int i = 0; i < count; ++i)
                Vertex(base, first, i)[1] += dy;
        }

        void CoverScreen(std::uint8_t* base, int first, const Box& box, float kx, float ky)
        {
            if (std::fabs(box.x0) >= 2.0f || std::fabs(box.x1 - screen::DesignWidth) >= 2.0f ||
                std::fabs(box.y0) >= 10.0f || std::fabs(box.y1 - 1085.0f) >= 10.0f)
                return;
            for (int i = 0; i < 4; ++i)
            {
                float* v = Vertex(base, first, i);
                v[0] = (v[0] - screen::CentreX) * kx + screen::CentreX;
                v[1] = (v[1] - screen::CentreY) * ky + screen::CentreY;
            }
        }

        void* AllocateDrawer(void* self, int stateId, int vertexCount, int indexCount, int topology)
        {
            auto* state = static_cast<std::uint8_t*>(getStaticState(stateId));
            auto* base = static_cast<std::uint8_t*>(getVertexBuffer(self));
            if (state && base && vertexCount >= 4 && !state[offMovie])
            {
                const int first = *reinterpret_cast<int*>(static_cast<std::uint8_t*>(self) + usedVertexOffset);
                const int texture = *reinterpret_cast<const int*>(state + offTexture);
                const float kx = screen::ScaleX(), ky = screen::ScaleY();
                const float top = screen::CentreY + screen::CentreY * ky, bottom = screen::CentreY - screen::CentreY * ky;
                const Box box = Bounds(base, first, vertexCount);
                const bool inBattle = battle::Active();
                if (settings::fillBattle && inBattle && ky > 1.0f && box.z == 0.0f && texture >= 0 && box.x1 - box.x0 >= 1900.0f)
                    FillBattleBackground(base, first, vertexCount, box, top, bottom);
                if (worldmap::aspect && kx > 1.0f && box.z == SkyDepth && texture < 0 && box.x1 - box.x0 >= 1900.0f)
                    WidenSky(base, first, vertexCount, box, kx, bottom);
                if (settings::hudEdges && inBattle && ky > 1.0f && box.z >= HudNear && box.z < HudFar && (box.y1 < 300.0f || box.y0 > 788.0f))
                    MoveHudToEdge(base, first, vertexCount, box, screen::CentreY * ky - screen::CentreY);
                if (vertexCount == 4 && (texture < 0 || std::find(copyTextures.begin(), copyTextures.end(), texture) != copyTextures.end()))
                    CoverScreen(base, first, Bounds(base, first, 4), kx, ky);
            }
            return allocateHook.unsafe_call<void*>(self, stateId, vertexCount, indexCount, topology);
        }

        void InstallAllocate()
        {
            if (allocateTried)
                return;
            allocateTried = true;
            getStaticState = reinterpret_cast<void* (*)(int)>(mono::CompileByName(graphicsFunctions, "GetGraphicsState", 1));
            getVertexBuffer = reinterpret_cast<void* (*)(void*)>(mono::CompileByName(drawerManager, "GetVertexBuffer", 0));
            usedVertexOffset = mono::FieldOffset(drawerManager, "usedVertexCount");
            if (getStaticState && getVertexBuffer && usedVertexOffset > 0)
                ::Install(allocateHook, mono::CompileByName(drawerManager, "AllocatePrimitiveDrawer", 4), AllocateDrawer, "AllocatePrimitiveDrawer");
        }

        void InstallNative()
        {
            static bool tried = false;
            if (tried || !native::Load())
                return;
            tried = true;
            const DWORD start = GetTickCount();
            if (settings::extendField)
                field::Install();
            if (settings::extendWorldMap)
                worldmap::Install();
            if (settings::fillBattle || settings::hudEdges)
                battle::Install();
            SPDLOG_INFO("GameNative sites done in {} ms.", GetTickCount() - start);
        }

        void CentreMovie(int* rect)
        {
            const int sw = screen::width, sh = screen::height;
            rect[2] = std::min(sw, sh * 16 / 9);
            rect[3] = std::min(sh, sw * 9 / 16);
            rect[0] = (sw - rect[2]) / 2;
            rect[1] = (sh - rect[3]) / 2;
        }

        void FixState(std::uint8_t* s)
        {
            if (s[offMovie])
            {
                CentreMovie(reinterpret_cast<int*>(s + offViewport));
                CentreMovie(reinterpret_cast<int*>(s + offScissor + 4));
                return;
            }
            if (*reinterpret_cast<const int*>(s + offDrawer) == CopyDrawer)
            {
                const int handle = *reinterpret_cast<const int*>(s + offCopyTexture);
                if (handle >= 0 && std::find(copyTextures.begin(), copyTextures.end(), handle) == copyTextures.end())
                    copyTextures.push_back(handle);
            }
            const int sw = screen::width, sh = screen::height;
            const float kx = screen::ScaleX(), ky = screen::ScaleY();
            auto* p = reinterpret_cast<float*>(s + offProjection);
            auto* viewport = reinterpret_cast<int*>(s + offViewport);
            if (p[3] == 0.0f && p[7] == 0.0f && p[11] == 0.0f && p[15] == 1.0f &&
                std::fabs(p[0] * screen::DesignWidth - 2.0f) < 0.01f && std::fabs(std::fabs(p[5]) * screen::DesignHeight - 2.0f) < 0.01f)
            {
                p[0] /= kx;
                p[12] /= kx;
                p[5] /= ky;
                p[13] /= ky;
            }
            if (p[15] == 0.0f && std::fabs(std::fabs(p[11]) - 1.0f) < 0.001f && p[0] != 0.0f &&
                (screen::IsDesignBox(viewport[2], viewport[3]) || (viewport[2] == sw && viewport[3] == sh)))
            {
                const float ratio = std::fabs(p[5] / p[0]);
                if (ratio > 1.70f && ratio < 1.80f)
                {
                    p[0] /= kx;
                    p[8] /= kx;
                    p[5] /= ky;
                    p[9] /= ky;
                }
            }
            if (screen::IsDesignBox(viewport[2], viewport[3]))
            {
                viewport[0] = 0;
                viewport[1] = 0;
                viewport[2] = sw;
                viewport[3] = sh;
            }
            auto* scissor = s + offScissor;
            auto* rect = reinterpret_cast<int*>(scissor + 4);
            if (scissor[0] && screen::IsDesignBox(rect[2], rect[3]))
            {
                rect[0] = 0;
                rect[1] = 0;
                rect[2] = sw;
                rect[3] = sh;
            }
        }

        bool ApplyGlobalState(void* self, void* stateManager, int id, void* commandBuffer, void* renderingData)
        {
            InstallNative();
            InstallAllocate();
            window::ApplyPending();
            if (id != -1)
                if (auto* s = static_cast<std::uint8_t*>(getState(stateManager, id)))
                    FixState(s);
            return applyHook.unsafe_call<bool>(self, stateManager, id, commandBuffer, renderingData);
        }

        bool Install(void* game)
        {
            void* globalManager = mono::api.class_from_name(game, "", "UgxGraphicsGlobalStateManager");
            void* stateManager = mono::api.class_from_name(game, "", "UgxGraphicsStateManager");
            void* stateClass = mono::api.class_from_name(game, "", "UgxGraphicsState");
            graphicsFunctions = mono::api.class_from_name(game, "", "UgxGraphicsFunctions");
            drawerManager = mono::api.class_from_name(game, "", "UgxPrimitiveDrawerManager");
            auto offset = [&](const char* name) {
                const int o = mono::FieldOffset(stateClass, name);
                return o < 0 ? -1 : o - 16;
            };
            offDrawer = offset("drawer_type");
            offProjection = offset("projection_matrix");
            offScissor = offset("scissor_state");
            offViewport = offset("viewport_rect");
            offTexture = offset("tex0_state");
            offCopyTexture = offset("copy_texture_handle");
            offMovie = offset("is_movie_enable");
            getState = reinterpret_cast<void* (*)(void*, int)>(mono::CompileByName(stateManager, "GetGraphicsState", 1));
            if (offDrawer < 0 || offProjection < 0 || offScissor < 0 || offViewport < 0 || offTexture < 0 || offCopyTexture < 0 || offMovie < 0 ||
                !getState || !graphicsFunctions || !drawerManager)
                return false;
            return ::Install(applyHook, mono::CompileByName(globalManager, "ApplyGraphicsGlobalState", 4), ApplyGlobalState,
                "ApplyGraphicsGlobalState");
        }
    }

    bool InstallHooks()
    {
        if (native::Preload() && native::Load())
        {
            movies::Install();
            if (settings::skipIntro)
                intro::Install();
        }
        HMODULE runtime = nullptr;
        void* game = nullptr;
        for (int i = 0; i < 12000 && !game; ++i, Sleep(10))
        {
            if (!runtime && (runtime = GetModuleHandleW(L"mono-2.0-bdwgc.dll")) && !mono::BindAll(runtime))
                return false;
            if (runtime && mono::api.get_root_domain())
                game = mono::api.image_loaded("Assembly-CSharp");
        }
        void* core = nullptr;
        for (int i = 0; i < 3000 && game && !(core = mono::api.image_loaded("UnityEngine.CoreModule")); ++i)
            Sleep(10);
        if (!game || !core)
        {
            SPDLOG_ERROR("Game assemblies not loaded.");
            return false;
        }
        mono::api.thread_attach(mono::api.get_root_domain());
        void* quality = mono::api.class_from_name(game, "", "UgxQualityManager");
        void* resolutions = mono::NestedClass(quality, "UgxQualityScreenResolution");
        void* camera = mono::api.class_from_name(core, "UnityEngine", "Camera");
        void* unityScreen = mono::api.class_from_name(core, "UnityEngine", "Screen");
        void* setResolution = mono::Compile(mono::FindMethod(quality, "SetScreenResolution", false, mono::Void, { mono::ValueType, mono::ValueType }), "SetScreenResolution");
        void* closest = mono::Compile(mono::FindMethod(resolutions, "FindClosestResolution", false, mono::ValueType, { mono::ValueType }), "FindClosestResolution");
        void* aspect = mono::Compile(mono::FindMethod(quality, "SetCameraAspect", false, mono::Void, { mono::Single }), "SetCameraAspect");
        window::cameraGetMain = mono::FindMethod(camera, "get_main", true, mono::Class, {});
        window::cameraSetRect = mono::FindMethod(camera, "set_rect", false, mono::Void, { mono::ValueType });
        window::cameraSetBackground = mono::FindMethod(camera, "set_backgroundColor", false, mono::Void, { mono::ValueType });
        window::screenSetResolution = mono::FindMethod(unityScreen, "SetResolution", true, mono::Void, { mono::Int32, mono::Int32, mono::ValueType });
        if (!setResolution || !closest || !aspect || !window::cameraGetMain || !window::cameraSetRect || !render::Install(game))
        {
            SPDLOG_ERROR("Unsupported game version.");
            return false;
        }
        return Install(window::closestHook, closest, window::FindClosestResolution, "FindClosestResolution") &&
            Install(window::aspectHook, aspect, window::SetCameraAspect, "SetCameraAspect") &&
            Install(window::resolutionHook, setResolution, window::SetScreenResolution, "SetScreenResolution");
    }

    bool ReadBool(const wchar_t* section, const wchar_t* key, bool fallback)
    {
        wchar_t value[16]{};
        GetPrivateProfileStringW(section, key, fallback ? L"true" : L"false", value, 16, iniPath.c_str());
        return _wcsicmp(value, L"true") == 0 || _wcsicmp(value, L"1") == 0;
    }

    void ReadResolution()
    {
        screen::Resolve(GetPrivateProfileIntW(L"Resolution", L"Width", 1280, iniPath.c_str()),
            GetPrivateProfileIntW(L"Resolution", L"Height", 800, iniPath.c_str()));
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
            const int oldWidth = screen::width, oldHeight = screen::height;
            ReadResolution();
            if (screen::width != oldWidth || screen::height != oldHeight)
                window::pending = true;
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
        settings::extendField = ReadBool(L"Field", L"Extend", true);
        settings::extendWorldMap = ReadBool(L"WorldMap", L"Extend", true);
        settings::fillBattle = ReadBool(L"Battle", L"FillBackground", true);
        settings::hudEdges = ReadBool(L"HUD", L"Edges", true);
        settings::skipIntro = ReadBool(L"Intro", L"Skip", true);
        ReadResolution();
        SPDLOG_INFO("{} v{}: enabled {}, {}x{}, borderless {}, field {}, world map {}, battle fill {}, HUD edges {}, skip intro {}.",
            sFixName, sFixVersion, settings::enabled, screen::width.load(), screen::height.load(), settings::borderless,
            settings::extendField, settings::extendWorldMap, settings::fillBattle, settings::hudEdges, settings::skipIntro);
        if (!settings::enabled)
            return 0;
        SPDLOG_INFO("Hooks {}.", InstallHooks() ? "installed" : "FAILED");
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
        if (_wcsicmp(std::filesystem::path(exe).filename().c_str(), L"Tales of Eternia Remastered.exe") != 0)
            return TRUE;
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
