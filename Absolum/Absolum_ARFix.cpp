#include "stdafx.h"
#include "helper.hpp"
#include "version.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <Zydis/Zydis.h>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;

    constexpr float stockAspect = 16.0f / 9.0f;
    constexpr float canvasWidth = 1920.0f;
    constexpr float canvasHeight = 1080.0f;
    constexpr float parkedMargin = 100.0f;

    namespace Config
    {
        bool enabled = true;
        bool keepWidth = true;
        bool hideParkedHud = true;
    }

    namespace Image
    {
        std::uint8_t* base = nullptr;
        std::uint8_t* end = nullptr;

        void Init()
        {
            base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            end = base + nt->OptionalHeader.SizeOfImage;
        }

        bool Contains(const void* p, std::size_t size = 1)
        {
            const auto* b = static_cast<const std::uint8_t*>(p);
            return b >= base && b + size <= end;
        }

        std::uintptr_t Rva(const void* p)
        {
            return static_cast<const std::uint8_t*>(p) - base;
        }

        template<typename F>
        void ForEachSection(F&& f)
        {
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
                f(*section);
        }

        struct Range
        {
            std::uint8_t* begin = nullptr;
            std::uint8_t* end = nullptr;

            bool Contains(std::uintptr_t p) const
            {
                return p >= reinterpret_cast<std::uintptr_t>(begin) && p < reinterpret_cast<std::uintptr_t>(end);
            }
        };

        std::optional<Range> FunctionAt(const std::uint8_t* code)
        {
            DWORD64 imageBase = 0;
            const auto* entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(code), &imageBase, nullptr);
            if (!entry)
                return std::nullopt;
            return Range{reinterpret_cast<std::uint8_t*>(imageBase + entry->BeginAddress), reinterpret_cast<std::uint8_t*>(imageBase + entry->EndAddress)};
        }

        std::optional<Range> FunctionStartingAt(std::uint8_t* start)
        {
            const auto function = FunctionAt(start);
            if (!function || function->begin != start)
                return std::nullopt;
            return function;
        }
    }

    namespace Code
    {
        ZydisDecoder decoder;

        void Init()
        {
            ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
        }

        bool IsInstructionStart(const std::uint8_t* address)
        {
            const auto function = Image::FunctionAt(address);
            if (!function)
                return false;
            const std::uint8_t* p = function->begin;
            ZydisDecodedInstruction instruction;
            while (p < address)
            {
                if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, nullptr, p, function->end - p, &instruction)))
                    return false;
                p += instruction.length;
            }
            return p == address;
        }

        std::uint8_t* CallTarget(std::uint8_t* call)
        {
            return call + 5 + *reinterpret_cast<std::int32_t*>(call + 1);
        }

        template<typename F>
        void ForEachCallTo(std::uint8_t* from, std::uint8_t* to, std::uint8_t* callee, F&& f)
        {
            for (auto* p = from; p + 5 <= to; ++p)
                if (*p == 0xE8 && CallTarget(p) == callee && IsInstructionStart(p))
                    f(p);
        }

        std::vector<std::uint8_t*> CallsTo(std::uint8_t* callee)
        {
            std::vector<std::uint8_t*> calls;
            Image::ForEachSection([&](const IMAGE_SECTION_HEADER& section) {
                if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE))
                    return;
                auto* begin = Image::base + section.VirtualAddress;
                ForEachCallTo(begin, begin + section.Misc.VirtualSize, callee, [&](std::uint8_t* call) { calls.push_back(call); });
            });
            return calls;
        }

        std::vector<std::uint8_t*> CallsIn(std::uint8_t* function, std::uint8_t* callee)
        {
            std::vector<std::uint8_t*> calls;
            if (const auto body = Image::FunctionStartingAt(function))
                ForEachCallTo(body->begin, body->end, callee, [&](std::uint8_t* call) { calls.push_back(call); });
            return calls;
        }

        std::uint8_t* FollowUnboxingStub(std::uint8_t* code)
        {
            static constexpr std::uint8_t addRcx8Jmp[] = {0x48, 0x83, 0xC1, 0x08, 0xE9};
            if (std::memcmp(code, addRcx8Jmp, sizeof(addRcx8Jmp)) != 0)
                return code;
            auto* target = code + 9 + *reinterpret_cast<std::int32_t*>(code + 5);
            return Image::Contains(target) ? target : code;
        }

        std::uint8_t* Find(std::uint8_t* from, std::size_t length, std::initializer_list<std::uint8_t> bytes)
        {
            const std::vector<std::uint8_t> needle(bytes);
            auto* hit = std::search(from, from + length, needle.begin(), needle.end());
            return hit == from + length ? nullptr : hit;
        }
    }

    namespace NativeAot
    {
        constexpr std::uint32_t InvokeMap = 306;
        constexpr std::uint32_t CommonFixupsTable = 308;
        constexpr std::uint32_t EmbeddedMetadata = 313;
        constexpr std::uint32_t MetadataSignature = 0xDEADDFFD;
        constexpr std::uint32_t IsGenericMethod = 0x2;
        constexpr std::uint32_t HasMetadataHandle = 0x4;
        constexpr std::uint32_t HasEntrypoint = 0x20;

        struct Blob
        {
            const std::uint8_t* data = nullptr;
            std::uint32_t size = 0;

            std::uint32_t Byte(std::uint32_t at) const
            {
                if (at >= size)
                    throw std::runtime_error("read past the end of a NativeAOT table");
                return data[at];
            }

            std::uint32_t Unsigned(std::uint32_t& at) const
            {
                const std::uint32_t b = Byte(at);
                std::uint32_t value;
                if (!(b & 1))
                    value = b >> 1, at += 1;
                else if (!(b & 2))
                    value = (b >> 2) | (Byte(at + 1) << 6), at += 2;
                else if (!(b & 4))
                    value = (b >> 3) | (Byte(at + 1) << 5) | (Byte(at + 2) << 13), at += 3;
                else if (!(b & 8))
                    value = (b >> 4) | (Byte(at + 1) << 4) | (Byte(at + 2) << 12) | (Byte(at + 3) << 20), at += 4;
                else
                    value = Byte(at + 1) | (Byte(at + 2) << 8) | (Byte(at + 3) << 16) | (Byte(at + 4) << 24), at += 5;
                return value;
            }

            std::int32_t Signed(std::uint32_t& at) const
            {
                const std::uint32_t b = Byte(at);
                auto high = [](std::uint32_t x, int shift) { return static_cast<std::int32_t>(static_cast<std::int8_t>(x)) * (1 << shift); };
                std::int32_t value;
                if (!(b & 1))
                    value = static_cast<std::int8_t>(b) >> 1, at += 1;
                else if (!(b & 2))
                    value = static_cast<std::int32_t>(b >> 2) | high(Byte(at + 1), 6), at += 2;
                else if (!(b & 4))
                    value = static_cast<std::int32_t>((b >> 3) | (Byte(at + 1) << 5)) | high(Byte(at + 2), 13), at += 3;
                else if (!(b & 8))
                    value = static_cast<std::int32_t>((b >> 4) | (Byte(at + 1) << 4) | (Byte(at + 2) << 12)) | high(Byte(at + 3), 20), at += 4;
                else
                    value = static_cast<std::int32_t>(Unsigned(at));
                return value;
            }

            void Skip(std::uint32_t& at, int count) const
            {
                while (count--)
                    Unsigned(at);
            }

            std::vector<std::uint32_t> Handles(std::uint32_t& at) const
            {
                std::vector<std::uint32_t> handles(Unsigned(at));
                for (auto& handle : handles)
                    handle = Unsigned(at) & 0xFFFFFF;
                return handles;
            }

            std::string_view String(std::uint32_t handle) const
            {
                if (!handle)
                    return {};
                std::uint32_t at = handle & 0xFFFFFF;
                const std::uint32_t length = Unsigned(at);
                if (at + length > size)
                    throw std::runtime_error("NativeAOT metadata string out of range");
                return {reinterpret_cast<const char*>(data + at), length};
            }
        };

        struct Module
        {
            Blob invokeMap;
            Blob metadata;
            const std::int32_t* fixups = nullptr;
            std::uint32_t fixupCount = 0;
        };

        std::optional<Module> ReadHeader(const std::uint8_t* header)
        {
            const auto count = *reinterpret_cast<const std::uint16_t*>(header + 12);
            const auto entrySize = header[14];
            if (entrySize != 24 || count == 0 || count > 200 || !Image::Contains(header + 16, std::size_t(count) * 24))
                return std::nullopt;
            Module module;
            for (int i = 0; i < count; ++i)
            {
                const auto* entry = header + 16 + i * 24;
                const auto id = *reinterpret_cast<const std::uint32_t*>(entry);
                const auto* start = *reinterpret_cast<const std::uint8_t* const*>(entry + 8);
                const auto* stop = *reinterpret_cast<const std::uint8_t* const*>(entry + 16);
                if (stop < start || !Image::Contains(start, stop - start))
                    continue;
                const auto size = static_cast<std::uint32_t>(stop - start);
                if (id == InvokeMap)
                    module.invokeMap = {start, size};
                else if (id == EmbeddedMetadata)
                    module.metadata = {start, size};
                else if (id == CommonFixupsTable)
                    module.fixups = reinterpret_cast<const std::int32_t*>(start), module.fixupCount = size / 4;
            }
            if (!module.invokeMap.size || module.metadata.size < 4 || !module.fixupCount
                || *reinterpret_cast<const std::uint32_t*>(module.metadata.data) != MetadataSignature)
                return std::nullopt;
            return module;
        }

        std::optional<Module> FindModule()
        {
            std::optional<Module> found;
            Image::ForEachSection([&](const IMAGE_SECTION_HEADER& section) {
                if (found || std::memcmp(section.Name, ".rdata", 6) != 0)
                    return;
                const auto* p = Image::base + section.VirtualAddress;
                const auto* last = p + section.Misc.VirtualSize - 16;
                for (; p < last && !found; p += 4)
                    if (std::memcmp(p, "RTR", 4) == 0)
                        found = ReadHeader(p);
            });
            return found;
        }

        struct Method
        {
            std::string_view nameSpace;
            std::string_view type;
            std::string_view name;
        };

        class Methods
        {
        public:
            explicit Methods(const Module& module) : module(module), md(module.metadata) {}

            std::vector<std::vector<std::uint8_t*>> Resolve(const std::vector<Method>& wanted) const
            {
                std::unordered_map<std::uint32_t, std::size_t> owner;
                std::uint32_t at = 4;
                for (const auto scope : md.Handles(at))
                    for (std::size_t i = 0; i < wanted.size(); ++i)
                        for (const auto handle : Find(RootNamespace(scope), wanted[i]))
                            owner[handle] = i;
                std::vector<std::vector<std::uint8_t*>> code(wanted.size());
                ForEachEntryPoint([&](std::uint32_t handle, std::uint8_t* entry) {
                    if (const auto it = owner.find(handle); it != owner.end())
                        code[it->second].push_back(Code::FollowUnboxingStub(entry));
                });
                return code;
            }

        private:
            const Module& module;
            const Blob& md;

            struct Namespace
            {
                std::string_view name;
                std::vector<std::uint32_t> types;
                std::vector<std::uint32_t> children;
            };

            std::uint32_t RootNamespace(std::uint32_t scope) const
            {
                std::uint32_t at = scope;
                md.Skip(at, 7);
                at += md.Unsigned(at);
                md.Skip(at, 1);
                return md.Unsigned(at);
            }

            Namespace ReadNamespace(std::uint32_t handle) const
            {
                std::uint32_t at = handle & 0xFFFFFF;
                md.Skip(at, 1);
                Namespace ns{md.String(md.Unsigned(at))};
                ns.types = md.Handles(at);
                md.Handles(at);
                ns.children = md.Handles(at);
                return ns;
            }

            std::optional<Namespace> Descend(Namespace ns, std::string_view path) const
            {
                while (!path.empty())
                {
                    const auto dot = path.find('.');
                    const auto part = path.substr(0, dot);
                    path = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
                    const auto child = std::find_if(ns.children.begin(), ns.children.end(), [&](std::uint32_t h) { return ReadNamespace(h).name == part; });
                    if (child == ns.children.end())
                        return std::nullopt;
                    ns = ReadNamespace(*child);
                }
                return ns;
            }

            std::vector<std::uint32_t> Find(std::uint32_t root, const Method& wanted) const
            {
                std::vector<std::uint32_t> found;
                const auto ns = Descend(ReadNamespace(root), wanted.nameSpace);
                if (!ns)
                    return found;
                for (const auto type : ns->types)
                {
                    std::uint32_t at = type;
                    md.Skip(at, 3);
                    if (md.String(md.Unsigned(at)) != wanted.type)
                        continue;
                    md.Skip(at, 3);
                    md.Handles(at);
                    for (const auto method : md.Handles(at))
                    {
                        std::uint32_t m = method;
                        md.Skip(m, 2);
                        if (md.String(md.Unsigned(m)) == wanted.name)
                            found.push_back(method);
                    }
                }
                return found;
            }

            template<typename F>
            void ForEachEntryPoint(F&& f) const
            {
                const Blob& map = module.invokeMap;
                const std::uint32_t header = map.Byte(0);
                const std::uint32_t buckets = 1u << (header >> 2);
                const std::uint32_t indexSize = 1u << (header & 3);
                if (indexSize > 4)
                    throw std::runtime_error("unknown NativeAOT invoke map layout");
                auto bucketStart = [&](std::uint32_t i) {
                    std::uint32_t offset = 0;
                    for (std::uint32_t k = 0; k < indexSize; ++k)
                        offset |= map.Byte(1 + i * indexSize + k) << (8 * k);
                    return 1 + offset;
                };
                for (std::uint32_t bucket = 0; bucket < buckets; ++bucket)
                {
                    const std::uint32_t stop = bucketStart(bucket + 1);
                    for (std::uint32_t at = bucketStart(bucket); at < stop;)
                    {
                        ++at;
                        const std::uint32_t self = at;
                        std::uint32_t entry = self + map.Signed(at);
                        const auto flags = map.Unsigned(entry);
                        if (!(flags & HasMetadataHandle) || !(flags & HasEntrypoint) || (flags & IsGenericMethod))
                            continue;
                        const auto handle = map.Unsigned(entry) & 0xFFFFFF;
                        map.Unsigned(entry);
                        const auto fixup = map.Unsigned(entry);
                        if (fixup >= module.fixupCount)
                            throw std::runtime_error("NativeAOT entry point index out of range");
                        const auto* cell = module.fixups + fixup;
                        auto* code = const_cast<std::uint8_t*>(reinterpret_cast<const std::uint8_t*>(cell)) + *cell;
                        if (Image::Contains(code))
                            f(handle, code);
                    }
                }
            }
        };
    }

    namespace Game
    {
        enum Id
        {
            GameViewCtor,
            GameViewBegin,
            GameViewMainBounds,
            GameViewSetupMainTarget,
            GameViewViewProjection,
            GameViewWorldToScreen,
            SetRenderTarget,
            CurrentRenderRect,
            BoundsForAspectRatio,
            GuiContextCtor,
            GuiNodeDraw,
            Count
        };

        const NativeAot::Method methods[Count] = {
            {"GuardCrushGames.TheGame", "GameView", ".ctor"},
            {"GuardCrushGames.TheGame", "GameView", "begin"},
            {"GuardCrushGames.TheGame", "GameView", "get_main_bounds"},
            {"GuardCrushGames.TheGame", "GameView", "setup_mainRenderTarget"},
            {"GuardCrushGames.TheGame", "GameView", "get_view_projection"},
            {"GuardCrushGames.TheGame", "GameView", "world_position_to_screen_position"},
            {"GuardCrushGames.CommonLib", "xna", "set_render_target"},
            {"GuardCrushGames.CommonLib", "xna", "get_CurrentRenderRect"},
            {"GuardCrushGames.CommonLib", "math", "get_bounds_for_aspect_ratio"},
            {"GuardCrushGames.TheGame", "GuiDrawingContext_s", ".ctor"},
            {"GuardCrushGames.TheGame", "GuiNodeInstance", "draw"},
        };

        std::uint8_t* code[Count]{};
        std::vector<std::uint8_t*> guiContextCtors;

        bool Calls(std::uint8_t* caller, std::uint8_t* callee)
        {
            return !Code::CallsIn(caller, callee).empty();
        }

        std::uint8_t* InnermostOverload(const std::vector<std::uint8_t*>& overloads)
        {
            if (overloads.size() != 2)
                return nullptr;
            if (Calls(overloads[0], overloads[1]) && !Calls(overloads[1], overloads[0]))
                return overloads[1];
            if (Calls(overloads[1], overloads[0]) && !Calls(overloads[0], overloads[1]))
                return overloads[0];
            return nullptr;
        }

        bool Resolve()
        {
            const auto module = NativeAot::FindModule();
            if (!module)
            {
                SPDLOG_ERROR("NativeAOT module header not found.");
                return false;
            }
            std::vector<std::vector<std::uint8_t*>> found;
            try
            {
                found = NativeAot::Methods(*module).Resolve({std::begin(methods), std::end(methods)});
            }
            catch (const std::exception& e)
            {
                SPDLOG_ERROR("Reading NativeAOT metadata failed: {}.", e.what());
                return false;
            }
            for (int i = 0; i < Count; ++i)
            {
                const auto& m = methods[i];
                if (i == GuiContextCtor)
                {
                    code[i] = InnermostOverload(found[i]);
                    guiContextCtors = found[i];
                }
                else if (found[i].size() == 1)
                    code[i] = found[i].front();
                if (code[i] && !Image::FunctionStartingAt(code[i]))
                    code[i] = nullptr;
                if (code[i])
                    SPDLOG_INFO("{}.{}::{} at Absolum.exe+{:x}.", m.nameSpace, m.type, m.name, Image::Rva(code[i]));
                else
                    SPDLOG_ERROR("{}.{}::{} not found ({} candidates).", m.nameSpace, m.type, m.name, found[i].size());
            }
            return std::all_of(std::begin(code), std::end(code), [](auto* c) { return c != nullptr; });
        }
    }

    namespace Screen
    {
        struct Rect
        {
            std::int32_t x, y, w, h;
        };

        Rect target{0, 0, 1920, 1080};
        float aspect = stockAspect;
        std::uintptr_t gameView = 0;
        bool menuFrame = true;
        bool drawingToBackBuffer = false;

        Rect CanvasBox(const Rect& r)
        {
            Rect box = r;
            if (r.w * 9 > r.h * 16)
            {
                box.w = (r.h * 16 + 4) / 9;
                box.x += (r.w - box.w) / 2;
            }
            else if (r.w * 9 < r.h * 16)
            {
                box.h = (r.w * 9 + 8) / 16;
                box.y += (r.h - box.h) / 2;
            }
            return box;
        }

        float CanvasScale(const Rect& box)
        {
            return static_cast<float>(box.h) / canvasHeight;
        }

        std::uint64_t PackSize(std::int32_t w, std::int32_t h)
        {
            return static_cast<std::uint32_t>(w) | (static_cast<std::uint64_t>(static_cast<std::uint32_t>(h)) << 32);
        }
    }

    namespace Hooks
    {
        std::vector<SafetyHookMid> installed;

        bool Add(std::uint8_t* at, safetyhook::MidHookFn fn, std::string_view what)
        {
            if (!at)
                return false;
            auto hook = safetyhook::create_mid(at, fn);
            if (!hook)
            {
                SPDLOG_ERROR("Hook '{}' at Absolum.exe+{:x} failed.", what, Image::Rva(at));
                return false;
            }
            installed.push_back(std::move(hook));
            return true;
        }

        std::array<float, 2> Floats(std::uint64_t packed)
        {
            std::array<float, 2> f;
            std::memcpy(f.data(), &packed, sizeof(f));
            return f;
        }

        std::uint64_t Pack(float x, float y)
        {
            const float f[2] = {x, y};
            std::uint64_t packed;
            std::memcpy(&packed, f, sizeof(packed));
            return packed;
        }
    }

    namespace AspectLock
    {
        void OnGameViewCreated(SafetyHookContext& ctx)
        {
            ctx.rdx = 0;
        }

        void Install()
        {
            Hooks::Add(Game::code[Game::GameViewCtor], OnGameViewCreated, "GameView 16:9 lock");
        }
    }

    namespace Frames
    {
        void OnMenuFrame(SafetyHookContext&)
        {
            Screen::menuFrame = true;
        }

        void OnGameplayFrame(SafetyHookContext& ctx)
        {
            Screen::menuFrame = false;
            Screen::gameView = ctx.rcx;
        }

        void OnMenuMainBounds(SafetyHookContext& ctx)
        {
            const Screen::Rect size{0, 0, static_cast<std::int32_t>(ctx.rax & 0xFFFFFFFF), static_cast<std::int32_t>(ctx.rax >> 32)};
            if (size.w <= 0 || size.h <= 0)
                return;
            const auto box = Screen::CanvasBox(size);
            ctx.rax = Screen::PackSize(box.w, box.h);
        }

        void Install()
        {
            using namespace Game;
            Hooks::Add(code[GameViewSetupMainTarget], OnMenuFrame, "menu frame");
            Hooks::Add(code[GameViewBegin], OnGameplayFrame, "gameplay frame");
            const auto boundsCalls = Code::CallsIn(code[GameViewSetupMainTarget], code[GameViewMainBounds]);
            if (boundsCalls.size() == 1)
                Hooks::Add(boundsCalls.front() + 5, OnMenuMainBounds, "menu render size");
            else
                SPDLOG_ERROR("setup_mainRenderTarget: expected one get_main_bounds call, found {}.", boundsCalls.size());
        }
    }

    namespace RenderRect
    {
        Image::Range setRenderTarget;

        void OnSetRenderTarget(SafetyHookContext& ctx)
        {
            Screen::drawingToBackBuffer = ctx.rcx == 0;
        }

        void OnFit(SafetyHookContext& ctx)
        {
            if (!setRenderTarget.Contains(*reinterpret_cast<std::uintptr_t*>(ctx.rsp)))
                return;
            const auto size = Hooks::Floats(ctx.rdx);
            if (!(size[0] > 0.0f && size[1] > 0.0f))
                return;
            Screen::target = {0, 0, static_cast<std::int32_t>(size[0]), static_cast<std::int32_t>(size[1])};
            if (Screen::drawingToBackBuffer)
                Screen::aspect = size[0] / size[1];
            if (Screen::drawingToBackBuffer && Screen::menuFrame)
                return;
            ctx.xmm2.f32[0] = size[0] / size[1];
        }

        void Install()
        {
            setRenderTarget = *Image::FunctionStartingAt(Game::code[Game::SetRenderTarget]);
            Hooks::Add(Game::code[Game::SetRenderTarget], OnSetRenderTarget, "render target");
            Hooks::Add(Game::code[Game::BoundsForAspectRatio], OnFit, "render rect fit");
        }
    }

    namespace View
    {
        std::ptrdiff_t viewProjectionOffset = 0;

        void OnViewProjection(SafetyHookContext& ctx)
        {
            if (!viewProjectionOffset && Screen::gameView)
            {
                const auto offset = static_cast<std::ptrdiff_t>(ctx.rcx - Screen::gameView);
                if (offset > 0 && offset < 0x2000)
                    viewProjectionOffset = offset;
            }
            if (!Config::keepWidth)
                return;
            const float aspect = *reinterpret_cast<float*>(ctx.rsp + 0x28);
            const float fov = ctx.xmm3.f32[0];
            if (aspect > 0.1f && aspect < stockAspect && fov > 0.0f && fov < 3.1f)
                ctx.xmm3.f32[0] = 2.0f * std::atan(std::tan(fov * 0.5f) * stockAspect / aspect);
        }

        void Install()
        {
            Hooks::Add(Game::code[Game::GameViewViewProjection], OnViewProjection, "camera projection");
        }
    }

    namespace Gui
    {
        void OnCanvasRect(SafetyHookContext& ctx)
        {
            auto& rect = *reinterpret_cast<Screen::Rect*>(ctx.rax);
            if (rect.w <= 0 || rect.h <= 0)
                return;
            const auto box = Screen::CanvasBox(rect);
            rect = {0, 0, box.w, box.h};
        }

        void OnContextCreated(SafetyHookContext& ctx)
        {
            const auto box = Screen::CanvasBox(Screen::target);
            const auto origin = Hooks::Floats(ctx.rdx);
            ctx.rdx = Hooks::Pack(origin[0] + box.x, origin[1] + box.y);
        }

        struct Context
        {
            float x, y;
            float scaleX, scaleY;
            std::uint32_t color;
        };

        void OnNodePlaced(SafetyHookContext& ctx)
        {
            if (!Config::hideParkedHud || Screen::menuFrame || Screen::aspect >= stockAspect)
                return;
            const auto box = Screen::CanvasBox(Screen::target);
            const float y = (Hooks::Floats(ctx.rcx)[1] - box.y) / Screen::CanvasScale(box);
            if (y < -parkedMargin || y > canvasHeight + parkedMargin)
                reinterpret_cast<Context*>(ctx.rsi)->color = 0;
        }

        std::uint8_t* NodeOriginStore()
        {
            auto* draw = Game::code[Game::GuiNodeDraw];
            auto* contextInRsi = Code::Find(draw, 0x40, {0x48, 0x8B, 0xF2});
            auto* store = contextInRsi ? Code::Find(contextInRsi, 0x200, {0x48, 0x89, 0x0E}) : nullptr;
            return store && Code::IsInstructionStart(store) ? store : nullptr;
        }

        void Install()
        {
            using namespace Game;
            for (auto* call : Code::CallsTo(code[CurrentRenderRect]))
            {
                const auto function = Image::FunctionAt(call);
                const auto reads = Code::CallsIn(function->begin, code[CurrentRenderRect]);
                const auto next = std::upper_bound(reads.begin(), reads.end(), call);
                auto* limit = next == reads.end() ? function->end : *next;
                const bool feedsCanvas = std::any_of(guiContextCtors.begin(), guiContextCtors.end(), [&](std::uint8_t* ctor) {
                    const auto ctorCalls = Code::CallsIn(function->begin, ctor);
                    return std::any_of(ctorCalls.begin(), ctorCalls.end(), [&](std::uint8_t* c) { return c > call && c < limit; });
                });
                if (feedsCanvas)
                    Hooks::Add(call + 5, OnCanvasRect, "GUI canvas");
            }
            Hooks::Add(code[GuiContextCtor], OnContextCreated, "GUI origin");
            if (auto* store = NodeOriginStore())
                Hooks::Add(store, OnNodePlaced, "GUI node origin");
            else
                SPDLOG_ERROR("GuiNodeInstance::draw: node origin store not found.");
        }
    }

    namespace Markers
    {
        struct Point
        {
            std::uintptr_t view = 0;
            float x = 0.0f, y = 0.0f;
        } point;

        void OnProject(SafetyHookContext& ctx)
        {
            const auto* fix = reinterpret_cast<const std::int32_t*>(ctx.rdx);
            point = {ctx.rcx, fix[0] / 65536.0f, (fix[1] - fix[2]) / 65536.0f};
        }

        void OnProjected(SafetyHookContext& ctx)
        {
            const auto& t = Screen::target;
            if (Screen::menuFrame || !View::viewProjectionOffset || point.view != Screen::gameView || t.w <= 0 || t.h <= 0)
                return;
            const auto* m = reinterpret_cast<const float*>(point.view + View::viewProjectionOffset);
            const float clipX = point.x * m[0] + point.y * m[4] + m[12];
            const float clipY = point.x * m[1] + point.y * m[5] + m[13];
            const float clipW = point.x * m[3] + point.y * m[7] + m[15];
            if (!(clipW > 1e-4f))
                return;
            const auto box = Screen::CanvasBox(t);
            const float scale = Screen::CanvasScale(box);
            const float screenX = (clipX / clipW + 1.0f) * 0.5f * t.w;
            const float screenY = (1.0f - clipY / clipW) * 0.5f * t.h;
            ctx.rax = Hooks::Pack((screenX - box.x) / scale, (screenY - box.y) / scale);
        }

        void Install()
        {
            auto* project = Game::code[Game::GameViewWorldToScreen];
            Hooks::Add(project, OnProject, "world marker input");
            for (auto* call : Code::CallsTo(project))
                Hooks::Add(call + 5, OnProjected, "world marker");
        }
    }

    void LoadConfig(const std::filesystem::path& folder)
    {
        std::ifstream file(folder / "Absolum_ARFix.ini");
        if (!file)
        {
            SPDLOG_WARN("Absolum_ARFix.ini not found; using defaults.");
            return;
        }
        inipp::Ini<char> ini;
        ini.parse(file);
        ini.strip_trailing_comments();
        inipp::get_value(ini.sections["AspectRatio"], "Enabled", Config::enabled);
        inipp::get_value(ini.sections["View"], "KeepWidth", Config::keepWidth);
        inipp::get_value(ini.sections["HUD"], "HideParked", Config::hideParkedHud);
        SPDLOG_INFO("AspectRatio {}, KeepWidth {}, HideParked {}.", Config::enabled, Config::keepWidth, Config::hideParkedHud);
    }

    void Initialize()
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(thisModule, path, MAX_PATH);
        const auto folder = std::filesystem::path(path).parent_path();
        try
        {
            auto logger = spdlog::basic_logger_mt(sFixName, (folder / (std::string(sFixName) + ".log")).string(), true);
            spdlog::set_default_logger(logger);
            spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
            spdlog::flush_on(spdlog::level::info);
        }
        catch (const std::exception&)
        {
        }
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        LoadConfig(folder);
        if (!Config::enabled)
            return;
        Image::Init();
        Code::Init();
        if (!Game::Resolve())
        {
            SPDLOG_ERROR("Game code not recognised; the fix is inactive.");
            return;
        }
        AspectLock::Install();
        Frames::Install();
        View::Install();
        RenderRect::Install();
        Gui::Install();
        Markers::Install();
        SPDLOG_INFO("{} hooks installed.", Hooks::installed.size());
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        Initialize();
    }
    return TRUE;
}
