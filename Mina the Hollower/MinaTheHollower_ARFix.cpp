#include "stdafx.h"
#include "helper.hpp"
#include "version.h"

#include <algorithm>
#include <array>
#include <utility>
#include <cmath>
#include <cstring>
#include <optional>
#include <inipp/inipp.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/rotating_file_sink.h>

namespace
{
    HMODULE thisModule = nullptr;

    namespace Config
    {
        bool enabled = true;
        int width = 0;
        int height = 0;
        float fov = 1.0f;
        bool hudAtScreenEdge = true;
        bool hideHudBar = true;
        bool showOutsideRoom = true;
    }

    namespace LiveConfig
    {
        constexpr int framesBetweenChecks = 60;
        std::filesystem::path path;
        std::filesystem::file_time_type lastWrite{};
        int framesUntilCheck = framesBetweenChecks;

        float ClampFov(float fov)
        {
            return (fov >= 1.0f && fov <= 4.0f) ? fov : 1.0f;
        }

        void Poll()
        {
            if (--framesUntilCheck > 0)
                return;
            framesUntilCheck = framesBetweenChecks;
            std::error_code error;
            const auto written = std::filesystem::last_write_time(path, error);
            if (error || written == lastWrite)
                return;
            lastWrite = written;
            std::ifstream file(path);
            inipp::Ini<char> ini;
            ini.parse(file);
            ini.strip_trailing_comments();
            float fov = Config::fov;
            inipp::get_value(ini.sections["View"], "FOV", fov);
            fov = ClampFov(fov);
            if (fov != Config::fov)
            {
                Config::fov = fov;
                SPDLOG_INFO("FOV changed to {}.", fov);
            }
        }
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

        std::uint8_t* RipTarget(std::uint8_t* displacement, int bytesAfterDisplacement = 0)
        {
            return displacement + 4 + bytesAfterDisplacement + *reinterpret_cast<std::int32_t*>(displacement);
        }

        std::optional<std::uint8_t*> FindUnique(const char* pattern)
        {
            const auto hits = Memory::PatternScanAll(base, pattern);
            if (hits.size() != 1)
                return std::nullopt;
            return hits.front();
        }

        std::uint8_t* FunctionStart(std::uint8_t* inside)
        {
            DWORD64 imageBase = 0;
            auto* entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(inside), &imageBase, nullptr);
            for (int depth = 0; entry && depth < 8; ++depth)
            {
                const auto* unwind = reinterpret_cast<const std::uint8_t*>(imageBase + entry->UnwindData);
                if (!((unwind[0] >> 3) & UNW_FLAG_CHAININFO))
                    return reinterpret_cast<std::uint8_t*>(imageBase + entry->BeginAddress);
                const int codeSlots = (unwind[2] + 1) & ~1;
                entry = reinterpret_cast<PRUNTIME_FUNCTION>(const_cast<std::uint8_t*>(unwind) + 4 + codeSlots * 2);
            }
            return nullptr;
        }

        std::uint8_t* FirstReferenceTo(const char* text)
        {
            const std::size_t length = std::strlen(text) + 1;
            std::uint8_t* found = nullptr;
            for (auto* p = base + 1; p + length < end; ++p)
                if (p[-1] == 0 && std::memcmp(p, text, length) == 0)
                {
                    found = p;
                    break;
                }
            if (!found)
                return nullptr;
            for (auto* p = base; p + 7 < end; ++p)
                if ((p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 0x05 && RipTarget(p + 3) == found)
                    return p;
            return nullptr;
        }

        template<typename T>
        T* DataSectionSlack()
        {
            const auto* nt = reinterpret_cast<PIMAGE_NT_HEADERS>(base + reinterpret_cast<PIMAGE_DOS_HEADER>(base)->e_lfanew);
            const auto* section = IMAGE_FIRST_SECTION(nt);
            for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
            {
                if (std::memcmp(section->Name, ".data", 6) != 0)
                    continue;
                const auto used = reinterpret_cast<std::uintptr_t>(base) + section->VirtualAddress + section->Misc.VirtualSize;
                const auto slot = (used + 63) & ~std::uintptr_t(63);
                const auto pageEnd = (used + 0xFFF) & ~std::uintptr_t(0xFFF);
                if (slot + sizeof(T) <= pageEnd)
                    return new (reinterpret_cast<void*>(slot)) T{};
            }
            return nullptr;
        }
    }

    bool Guarded(bool (*install)())
    {
        __try
        {
            return install();
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    namespace Canvas
    {
        constexpr int designWidth = 256;
        constexpr int designHeight = 144;
        constexpr const char* sizeBlock = "\x90\x90\x90\x90\x90\x90\x90\x90\x90\x90\x90";
        constexpr std::size_t sizeBlockLength = 11;

        struct Layout
        {
            int scale;
            int viewWidth;
            int viewHeight;
            int targetWidth;
            int targetHeight;
        };

        struct SharedCells
        {
            float height = designHeight;
            float negativeHeight = -designHeight;
            float menuSlide = 0.0f;
            int roomWidth = Canvas::designWidth;
            int roomHeight = Canvas::designHeight;
            float viewHeight = designHeight;
        };

        int* viewWidth = nullptr;
        int* viewHeight = nullptr;
        float* unitsPerPixel = nullptr;
        std::uint8_t** window = nullptr;
        std::int32_t createWidthField = 0;
        std::int32_t createHeightField = 0;
        std::int32_t checkWidthField = 0;
        std::int32_t checkHeightField = 0;
        int* pixelScaleLimit = nullptr;
        SharedCells* heights = nullptr;
        safetyhook::MidHook createHook;
        safetyhook::MidHook checkHook;

        Layout Compute(int width, int height)
        {
            width = std::max(width, 1);
            height = std::max(height, 1);
            const double aspect = static_cast<double>(width) / height;
            const double designAspect = static_cast<double>(designWidth) / designHeight;
            const double baseW = aspect >= designAspect ? designHeight * aspect : designWidth;
            const double baseH = aspect >= designAspect ? designHeight : designWidth / aspect;
            const int viewW = std::max(designWidth, static_cast<int>(std::lround(baseW * Config::fov)));
            const int viewH = std::max(designHeight, static_cast<int>(std::lround(baseH * Config::fov)));
            int scale = std::max(1, std::min(width / viewW, height / viewH));
            if (*pixelScaleLimit > 0 && *pixelScaleLimit < scale)
                scale = *pixelScaleLimit;
            return { scale, viewW, viewH, viewW * scale, viewH * scale };
        }

        int WindowField(std::int32_t offset)
        {
            return *reinterpret_cast<int*>(*window + offset);
        }

        void OnCreate(safetyhook::Context& ctx)
        {
            const Layout layout = Compute(WindowField(createWidthField), WindowField(createHeightField));
            *viewWidth = layout.viewWidth;
            *viewHeight = layout.viewHeight;
            if (heights)
                heights->viewHeight = static_cast<float>(layout.viewHeight);
            ctx.rdi = static_cast<std::uint32_t>(layout.targetWidth);
            ctx.rsi = static_cast<std::uint32_t>(layout.targetHeight);

            static int loggedWidth = 0, loggedHeight = 0;
            if (layout.targetWidth != loggedWidth || layout.targetHeight != loggedHeight)
            {
                loggedWidth = layout.targetWidth;
                loggedHeight = layout.targetHeight;
                SPDLOG_INFO("Canvas {}x{} at {}x scale.", layout.viewWidth, layout.viewHeight, layout.scale);
            }
        }

        void OnCheck(safetyhook::Context& ctx)
        {
            LiveConfig::Poll();
            const Layout layout = Compute(WindowField(checkWidthField), WindowField(checkHeightField));
            ctx.rax = static_cast<std::uint32_t>(layout.targetWidth);
            ctx.rcx = static_cast<std::uint32_t>(layout.targetHeight);
        }

        bool Install()
        {
            const auto defaults = Image::FindUnique(
                "C7 05 ?? ?? ?? ?? CD CC CC 3D C7 05 ?? ?? ?? ?? 00 01 00 00 C7 05 ?? ?? ?? ?? 90 00 00 00");
            const auto createFit = Image::FindUnique(
                "48 8B 0D ?? ?? ?? ?? B8 39 8E E3 38 F7 A1 ?? ?? ?? ?? 44 8B 81 ?? ?? ?? ?? 8B 05 ?? ?? ?? ?? C1 EA 05 41 C1 E8 08");
            const auto createSize = Image::FindUnique("8B FA 8D 34 D2 C1 E7 08 C1 E6 04");
            const auto checkFit = Image::FindUnique(
                "48 8B 0D ?? ?? ?? ?? B8 39 8E E3 38 F7 61 ?? 44 8B 41 ?? B8 01 00 00 00 C1 EA 05 41 C1 E8 08");
            const auto checkSize = Image::FindUnique("8B C2 8D 0C D2 C1 E0 08 C1 E1 04");
            if (!defaults || !createFit || !createSize || !checkFit || !checkSize)
            {
                SPDLOG_ERROR("Canvas: game code not found (defaults {}, create {}/{}, check {}/{}).", defaults.has_value(),
                    createFit.has_value(), createSize.has_value(), checkFit.has_value(), checkSize.has_value());
                return false;
            }
            const bool nearby = *createSize > *createFit && *createSize - *createFit < 0x80 && *checkSize > *checkFit
                && *checkSize - *checkFit < 0x80;
            const auto windowSlot = Image::RipTarget(*createFit + 3);
            if (!nearby || windowSlot != Image::RipTarget(*checkFit + 3))
            {
                SPDLOG_ERROR("Canvas: unexpected code layout.");
                return false;
            }

            unitsPerPixel = reinterpret_cast<float*>(Image::RipTarget(*defaults + 2, 4));
            viewWidth = reinterpret_cast<int*>(Image::RipTarget(*defaults + 12, 4));
            viewHeight = reinterpret_cast<int*>(Image::RipTarget(*defaults + 22, 4));
            window = reinterpret_cast<std::uint8_t**>(windowSlot);
            createHeightField = *reinterpret_cast<std::int32_t*>(*createFit + 14);
            createWidthField = *reinterpret_cast<std::int32_t*>(*createFit + 21);
            checkHeightField = *reinterpret_cast<std::int8_t*>(*checkFit + 14);
            checkWidthField = *reinterpret_cast<std::int8_t*>(*checkFit + 18);
            pixelScaleLimit = reinterpret_cast<int*>(Image::RipTarget(*createFit + 27));
            if (!Image::Contains(unitsPerPixel, 4) || !Image::Contains(viewWidth, 4) || !Image::Contains(viewHeight, 4)
                || !Image::Contains(window, 8) || !Image::Contains(pixelScaleLimit, 4))
            {
                SPDLOG_ERROR("Canvas: globals outside the game image.");
                return false;
            }
            heights = Image::DataSectionSlack<SharedCells>();

            std::uint8_t createOriginal[sizeBlockLength], checkOriginal[sizeBlockLength];
            std::memcpy(createOriginal, *createSize, sizeBlockLength);
            std::memcpy(checkOriginal, *checkSize, sizeBlockLength);
            Memory::PatchBytes(*createSize, sizeBlock, sizeBlockLength);
            Memory::PatchBytes(*checkSize, sizeBlock, sizeBlockLength);
            createHook = safetyhook::create_mid(*createSize, OnCreate);
            checkHook = safetyhook::create_mid(*checkSize, OnCheck);
            if (!createHook || !checkHook)
            {
                createHook = {};
                checkHook = {};
                Memory::PatchBytes(*createSize, reinterpret_cast<const char*>(createOriginal), sizeBlockLength);
                Memory::PatchBytes(*checkSize, reinterpret_cast<const char*>(checkOriginal), sizeBlockLength);
                SPDLOG_ERROR("Canvas: hook failed.");
                return false;
            }
            SPDLOG_INFO("Canvas: on (window object +{:X}/+{:X}).", createWidthField, createHeightField);
            return true;
        }
    }

    namespace Hud
    {
        struct Anchor
        {
            const char* name;
            const char* pattern;
            int offset;
            float designValue;
        };

        constexpr Anchor anchors[] = {
            { "experience", "44 0F 28 CF F3 0F 59 3D ?? ?? ?? ??", 4, 144.0f },
            { "money", "45 0F 28 D1 F3 44 0F 59 0D ?? ?? ?? ??", 4, 144.0f },
            { "money counter", "44 0F 28 C6 F3 0F 59 35 ?? ?? ?? ?? 48 85 FF 44 0F B6 8C 24 D8 00 00 00", 4, 144.0f },
            { "secret counter", "45 0F 28 DA F3 44 0F 59 1D ?? ?? ?? ?? F3 44 0F 59 15 ?? ?? ?? ??", 4, 144.0f },
            { "equipment", "0F 57 F6 48 8B E9 33 FF F3 0F 59 15 ?? ?? ?? ??", 8, 144.0f },
            { "health bar", "44 0F 28 D6 F3 0F 59 35 ?? ?? ?? ??", 4, -144.0f },
        };
        constexpr int unitsPerPixelSearchWindow = 48;
        constexpr std::size_t healthBarAnchor = std::size(anchors) - 1;
        constexpr std::size_t equipmentAnchor = std::size(anchors) - 2;
        constexpr std::size_t maxBuilders = std::size(anchors);
        constexpr const char* menuSlidePattern = "F3 44 0F 10 05 ?? ?? ?? ?? 89 B8 ?? ?? ?? ?? F3 41 0F 59 C0 F3 0F 5C C6 F3 0F 59 C7";
        constexpr float designMenuSlide = -128.0f;

        std::uint8_t* hudCodeBegin = nullptr;
        std::uint8_t* hudCodeEnd = nullptr;
        std::uint8_t* pauseMenu = nullptr;
        std::uint8_t* builders[maxBuilders]{};
        safetyhook::MidHook builderHooks[maxBuilders];

        enum class Anchoring { Design, ScreenBottom, ScreenTop };

        void UseHeight(Anchoring anchoring)
        {
            const int extra = *Canvas::viewHeight - Canvas::designHeight;
            const int height = anchoring == Anchoring::ScreenBottom ? Canvas::designHeight + extra
                : anchoring == Anchoring::ScreenTop ? Canvas::designHeight - extra : Canvas::designHeight;
            Canvas::heights->height = static_cast<float>(height);
            Canvas::heights->negativeHeight = -static_cast<float>(height);
        }

        template<std::size_t Index>
        void OnBuilderEntry(safetyhook::Context& ctx)
        {
            const auto* caller = *reinterpret_cast<std::uint8_t**>(ctx.rsp);
            const bool fromPlayerHud = builders[Index] == hudCodeBegin || (caller >= hudCodeBegin && caller < hudCodeEnd);
            const bool fromPauseMenu = pauseMenu && Image::FunctionStart(const_cast<std::uint8_t*>(caller)) == pauseMenu;
            UseHeight(fromPlayerHud ? Anchoring::ScreenBottom : fromPauseMenu ? Anchoring::ScreenTop : Anchoring::Design);
            if (builders[Index] == hudCodeBegin)
                Canvas::heights->menuSlide = designMenuSlide - static_cast<float>(*Canvas::viewHeight - Canvas::designHeight);
        }

        template<std::size_t... Index>
        constexpr auto MakeEntryCallbacks(std::index_sequence<Index...>)
        {
            return std::array<void (*)(safetyhook::Context&), sizeof...(Index)>{ &OnBuilderEntry<Index>... };
        }

        constexpr auto entryCallbacks = MakeEntryCallbacks(std::make_index_sequence<maxBuilders>{});

        std::uint8_t* FloatOperand(std::uint8_t* instruction)
        {
            const int displacementAt = (instruction[0] == 0xF3 && (instruction[1] & 0xF0) == 0x40) ? 5 : 4;
            return instruction + displacementAt;
        }

        bool LoadsUnitsPerPixelBefore(std::uint8_t* instruction)
        {
            for (auto* p = instruction - unitsPerPixelSearchWindow; p < instruction; ++p)
                if (Image::RipTarget(p) == reinterpret_cast<std::uint8_t*>(Canvas::unitsPerPixel))
                    return true;
            return false;
        }

        std::uint8_t* Locate(const Anchor& anchor)
        {
            const auto hit = Image::FindUnique(anchor.pattern);
            if (!hit)
                return nullptr;
            auto* instruction = *hit + anchor.offset;
            auto* constant = Image::RipTarget(FloatOperand(instruction));
            if (!Image::Contains(constant, 4) || *reinterpret_cast<float*>(constant) != anchor.designValue
                || !LoadsUnitsPerPixelBefore(instruction))
                return nullptr;
            return instruction;
        }

        void Redirect(const Anchor& anchor, std::uint8_t* instruction)
        {
            auto* displacement = FloatOperand(instruction);
            const float* cell = anchor.designValue == designMenuSlide ? &Canvas::heights->menuSlide
                : anchor.designValue > 0 ? &Canvas::heights->height : &Canvas::heights->negativeHeight;
            const auto relative = reinterpret_cast<const std::uint8_t*>(cell) - (displacement + 4);
            Memory::Write<std::int32_t>(displacement, static_cast<std::int32_t>(relative));
        }

        std::uint8_t* TryLocate(const Anchor& anchor)
        {
            __try
            {
                return Locate(anchor);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return nullptr;
            }
        }

        bool Install()
        {
            if (!Canvas::heights)
            {
                SPDLOG_ERROR("HUD edge: no room for the height value.");
                return false;
            }
            std::uint8_t* sites[std::size(anchors)]{};
            for (std::size_t i = 0; i < std::size(anchors); ++i)
                sites[i] = TryLocate(anchors[i]);
            auto* menuSlide = TryLocate({ "menu slide", menuSlidePattern, 0, designMenuSlide });
            if (!sites[healthBarAnchor] || !sites[equipmentAnchor] || !menuSlide)
            {
                SPDLOG_WARN("HUD edge: player HUD code not found, HUD stays in the 16:9 area.");
                return false;
            }
            hudCodeBegin = Image::FunctionStart(sites[healthBarAnchor]);
            hudCodeEnd = Image::FunctionStart(sites[equipmentAnchor]);
            if (auto* pauseMenuAsset = Image::FirstReferenceTo("UI/HUD/pauseMenu.anb.yc"))
                pauseMenu = Image::FunctionStart(pauseMenuAsset);
            if (!pauseMenu)
                SPDLOG_WARN("HUD edge: pause menu not found, its counters keep the 16:9 layout.");
            if (!hudCodeBegin || !hudCodeEnd || hudCodeEnd <= hudCodeBegin)
            {
                SPDLOG_WARN("HUD edge: player HUD code layout not recognised, HUD stays in the 16:9 area.");
                return false;
            }

            std::size_t hooked = 0;
            int moved = 0;
            for (std::size_t i = 0; i < std::size(anchors); ++i)
            {
                if (!sites[i])
                {
                    SPDLOG_WARN("HUD edge: {} not found, stays in the 16:9 area.", anchors[i].name);
                    continue;
                }
                auto* builder = Image::FunctionStart(sites[i]);
                if (!builder)
                {
                    SPDLOG_WARN("HUD edge: {} builder not found, stays in the 16:9 area.", anchors[i].name);
                    continue;
                }
                const auto known = std::find(std::begin(builders), std::begin(builders) + hooked, builder);
                if (known == std::begin(builders) + hooked)
                {
                    builders[hooked] = builder;
                    builderHooks[hooked] = safetyhook::create_mid(builder, entryCallbacks[hooked]);
                    if (!builderHooks[hooked])
                    {
                        builders[hooked] = nullptr;
                        SPDLOG_WARN("HUD edge: {} hook failed, stays in the 16:9 area.", anchors[i].name);
                        continue;
                    }
                    ++hooked;
                }
                Redirect(anchors[i], sites[i]);
                ++moved;
            }
            if (moved > 0)
            {
                Canvas::heights->menuSlide = designMenuSlide;
                Redirect({ "menu slide", menuSlidePattern, 0, designMenuSlide }, menuSlide);
            }
            SPDLOG_INFO("HUD edge: {}/{} elements follow the screen edge (menus keep 16:9).", moved, std::size(anchors));
            return moved > 0;
        }
    }

    namespace HudBar
    {
        constexpr float offscreenY = -10000.0f;
        safetyhook::MidHook placeHook;

        void OnPlace(safetyhook::Context& ctx)
        {
            ctx.xmm0.f32[1] = offscreenY;
        }

        bool Install()
        {
            const auto hit = Image::FindUnique(
                "48 81 C2 C0 00 00 00 F2 0F 11 81 9C 01 00 00 4C 8B C2 F3 44 0F 11 B1 A4 01 00 00 FF 50 40 49 8B 44 24 50");
            if (!hit)
            {
                SPDLOG_WARN("HUD bar: code not found, bar stays visible.");
                return false;
            }
            placeHook = safetyhook::create_mid(*hit + 7, OnPlace);
            if (!placeHook)
            {
                SPDLOG_WARN("HUD bar: hook failed, bar stays visible.");
                return false;
            }
            SPDLOG_INFO("HUD bar: hidden.");
            return true;
        }
    }

    namespace LogicView
    {
        std::int32_t cameraBase = 0;
        std::int32_t widthField = 0;
        std::int32_t heightField = 0;
        safetyhook::MidHook afterProjection;

        void OnProjectionBuilt(safetyhook::Context& ctx)
        {
            auto* camera = reinterpret_cast<std::uint8_t*>(ctx.rbx) + cameraBase;
            *reinterpret_cast<float*>(camera + widthField) *= static_cast<float>(Canvas::designWidth) / *Canvas::viewWidth;
            *reinterpret_cast<float*>(camera + heightField) *= static_cast<float>(Canvas::designHeight) / *Canvas::viewHeight;
        }

        bool Install()
        {
            const auto build = Image::FindUnique("F3 48 0F 2A C8 F3 0F 59 C8 F3 41 0F 59 0A E8 ?? ?? ?? ?? 4C 8D 9C 24");
            const auto store = Image::FindUnique("F3 44 0F 11 83 ?? ?? 00 00 45 0F 28 43 D0 F3 44 0F 11 8B ?? ?? 00 00");
            if (!build || !store)
            {
                SPDLOG_WARN("Logic view: code not found, game logic uses the full view.");
                return false;
            }
            auto* setter = Image::RipTarget(*build + 15);
            std::uint8_t* cameraArg = nullptr;
            for (auto* p = *build - 0x30; p < *build; ++p)
                if (p[0] == 0x48 && p[1] == 0x8D && p[2] == 0x4B)
                    cameraArg = p;
            if (*store < setter || *store - setter > 0x100 || !cameraArg)
            {
                SPDLOG_WARN("Logic view: unexpected camera code, game logic uses the full view.");
                return false;
            }
            cameraBase = static_cast<std::int8_t>(cameraArg[3]);
            widthField = *reinterpret_cast<std::int32_t*>(*store + 5);
            heightField = *reinterpret_cast<std::int32_t*>(*store + 19);

            afterProjection = safetyhook::create_mid(*build + 19, OnProjectionBuilt);
            if (!afterProjection)
            {
                SPDLOG_WARN("Logic view: hook failed, game logic uses the full view.");
                return false;
            }
            SPDLOG_INFO("Logic view: game logic sees the 16:9 camera (fields +{:X}/+{:X}).", cameraBase + widthField, cameraBase + heightField);
            return true;
        }
    }

    namespace DrawArea
    {
        bool Install()
        {
            if (!Canvas::heights)
                return false;
            const auto hit = Image::FindUnique(
                "F3 0F 10 05 ?? ?? ?? ?? F3 0F 59 05 ?? ?? ?? ?? 41 C7 86 C0 00 00 00 00 00 80 3F");
            if (!hit)
            {
                SPDLOG_WARN("Draw area: code not found, the world may be drawn only in a 16:9 band.");
                return false;
            }
            auto* displacement = *hit + 12;
            auto* constant = Image::RipTarget(displacement);
            if (Image::RipTarget(*hit + 4) != reinterpret_cast<std::uint8_t*>(Canvas::unitsPerPixel) || !Image::Contains(constant, 4)
                || *reinterpret_cast<float*>(constant) != static_cast<float>(Canvas::designHeight))
            {
                SPDLOG_WARN("Draw area: unexpected code, the world may be drawn only in a 16:9 band.");
                return false;
            }
            const auto relative = reinterpret_cast<const std::uint8_t*>(&Canvas::heights->viewHeight) - (displacement + 4);
            Memory::Write<std::int32_t>(displacement, static_cast<std::int32_t>(relative));
            SPDLOG_INFO("Draw area: full screen height.");
            return true;
        }
    }

    namespace RoomClamp
    {
        bool RedirectRead(std::uint8_t* instruction, const int* expected, const int* replacement)
        {
            auto* displacement = instruction + 2;
            if (Image::RipTarget(displacement) != reinterpret_cast<const std::uint8_t*>(expected))
                return false;
            const auto relative = reinterpret_cast<const std::uint8_t*>(replacement) - (displacement + 4);
            Memory::Write<std::int32_t>(displacement, static_cast<std::int32_t>(relative));
            return true;
        }

        bool Install()
        {
            if (!Canvas::heights)
                return false;
            const auto width = Image::FindUnique("8B 05 ?? ?? ?? ?? 0F 57 E4 F3 0F 10 16 0F 57 DB");
            const auto height = Image::FindUnique("8B 05 ?? ?? ?? ?? 44 0F 29 54 24 60 44 0F 28 D6 F3 48 0F 2A D8");
            if (!width || !height)
            {
                SPDLOG_WARN("Room clamp: code not found, small rooms may show black outside the room.");
                return false;
            }
            const std::int32_t originalWidth = *reinterpret_cast<std::int32_t*>(*width + 2);
            if (!RedirectRead(*width, Canvas::viewWidth, &Canvas::heights->roomWidth))
            {
                SPDLOG_WARN("Room clamp: unexpected code, small rooms may show black outside the room.");
                return false;
            }
            if (!RedirectRead(*height, Canvas::viewHeight, &Canvas::heights->roomHeight))
            {
                Memory::Write<std::int32_t>(*width + 2, originalWidth);
                SPDLOG_WARN("Room clamp: unexpected code, small rooms may show black outside the room.");
                return false;
            }
            SPDLOG_INFO("Room clamp: rooms are framed as in 16:9.");
            return true;
        }
    }

    namespace RoomEdge
    {
        constexpr int centerSearchWindow = 0x40;
        std::uint8_t centerXOffset = 0;
        std::uint8_t centerYOffset = 0;
        safetyhook::MidHook storeX;
        safetyhook::MidHook storeY;

        float StackFloat(const safetyhook::Context& ctx, std::uint8_t offset)
        {
            return *reinterpret_cast<const float*>(ctx.rsp + offset);
        }

        void OnStoreX(safetyhook::Context& ctx)
        {
            if (ctx.xmm7.f32[0] < ctx.xmm9.f32[0])
                ctx.xmm2.f32[0] = StackFloat(ctx, centerXOffset);
        }

        void OnStoreY(safetyhook::Context& ctx)
        {
            if (ctx.xmm6.f32[0] < ctx.xmm8.f32[0])
                ctx.xmm0.f32[0] = StackFloat(ctx, centerYOffset);
        }

        std::optional<std::uint8_t> CenterLoad(std::uint8_t* site, std::uint8_t modrm)
        {
            for (auto* p = site - 1; p > site - centerSearchWindow; --p)
                if (p[0] == 0xF3 && p[1] == 0x0F && p[2] == 0x10 && p[3] == modrm && p[4] == 0x24)
                    return p[5];
            return std::nullopt;
        }

        bool Install()
        {
            const auto x = Image::FindUnique("F3 0F 11 17 F3 0F 10 83 ?? ?? 00 00 44 0F 28 4C 24 ??");
            const auto y = Image::FindUnique("44 0F 28 84 24 ?? ?? 00 00 F3 0F 11 47 04");
            if (!x || !y)
            {
                SPDLOG_WARN("Room edge: camera clamp not found, the camera may jump in rooms smaller than the screen.");
                return false;
            }
            const auto cx = CenterLoad(*x, 0x4C);
            const auto cy = CenterLoad(*y, 0x54);
            if (!cx || !cy || *cy != *cx + 4)
            {
                SPDLOG_WARN("Room edge: unexpected camera clamp, the camera may jump in rooms smaller than the screen.");
                return false;
            }
            centerXOffset = *cx;
            centerYOffset = *cy;
            storeX = safetyhook::create_mid(*x, OnStoreX);
            storeY = safetyhook::create_mid(*y, OnStoreY);
            if (!storeX || !storeY)
            {
                storeX = {};
                storeY = {};
                SPDLOG_WARN("Room edge: hook failed, the camera may jump in rooms smaller than the screen.");
                return false;
            }
            SPDLOG_INFO("Room edge: rooms smaller than the screen are centred.");
            return true;
        }

        bool InstallMargin()
        {
            const auto margin = Image::FindUnique("C7 ?? 68 01 00 00 CD CC CC BF");
            if (!margin || !Image::FunctionStart(*margin))
            {
                SPDLOG_WARN("Room edge: camera margin not found, the room bottom may show a black band.");
                return false;
            }
            Memory::Write<float>(*margin + 6, 0.0f);
            SPDLOG_INFO("Room edge: the camera stops at the room bottom.");
            return true;
        }
    }

    namespace Window
    {
        constexpr DWORD checkIntervalMs = 250;
        constexpr LONG_PTR frameStyles = WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;

        HWND Find()
        {
            struct Search { DWORD pid; HWND found; } search{ GetCurrentProcessId(), nullptr };
            EnumWindows([](HWND hwnd, LPARAM param) -> BOOL {
                auto* s = reinterpret_cast<Search*>(param);
                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                char cls[32]{};
                GetClassNameA(hwnd, cls, sizeof(cls));
                if (pid == s->pid && IsWindowVisible(hwnd) && std::strcmp(cls, "SDL_app") == 0)
                {
                    s->found = hwnd;
                    return FALSE;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&search));
            return search.found;
        }

        RECT Target(HWND hwnd)
        {
            MONITORINFO monitor{ sizeof(monitor) };
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
            const RECT area = monitor.rcMonitor;
            const int areaW = area.right - area.left;
            const int areaH = area.bottom - area.top;
            const double shrink = std::min({ 1.0, static_cast<double>(areaW) / Config::width, static_cast<double>(areaH) / Config::height });
            const int w = static_cast<int>(Config::width * shrink);
            const int h = static_cast<int>(Config::height * shrink);
            const int x = area.left + (areaW - w) / 2;
            const int y = area.top + (areaH - h) / 2;
            return { x, y, x + w, y + h };
        }

        void Enforce(HWND hwnd)
        {
            if (IsIconic(hwnd))
                return;
            const RECT target = Target(hwnd);
            RECT current{};
            GetWindowRect(hwnd, &current);
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            const bool framed = (style & frameStyles) != 0;
            if (!framed && std::memcmp(&current, &target, sizeof(RECT)) == 0)
                return;
            if (framed)
                SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~frameStyles) | WS_POPUP);
            SetWindowPos(hwnd, nullptr, target.left, target.top, target.right - target.left, target.bottom - target.top,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            SPDLOG_INFO("Window: borderless {}x{}.", target.right - target.left, target.bottom - target.top);
        }

        DWORD WINAPI Keep(void*)
        {
            for (;;)
            {
                if (HWND hwnd = Find())
                    Enforce(hwnd);
                Sleep(checkIntervalMs);
            }
        }

        void Install()
        {
            if (Config::width <= 0 || Config::height <= 0)
            {
                SPDLOG_INFO("Window: left to the game's display settings.");
                return;
            }
            if (HANDLE thread = CreateThread(nullptr, 0, Keep, nullptr, 0, nullptr))
                CloseHandle(thread);
        }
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
        inipp::get_value(ini.sections["View"], "FOV", Config::fov);
        inipp::get_value(ini.sections["HUD"], "ScreenEdge", Config::hudAtScreenEdge);
        inipp::get_value(ini.sections["HUD"], "HideBar", Config::hideHudBar);
        inipp::get_value(ini.sections["View"], "ShowOutsideRoom", Config::showOutsideRoom);
        if (LiveConfig::ClampFov(Config::fov) != Config::fov)
        {
            SPDLOG_ERROR("Invalid [View] FOV {} (allowed 1.0 to 4.0), using 1.0.", Config::fov);
            Config::fov = 1.0f;
        }
        std::error_code error;
        LiveConfig::path = path;
        LiveConfig::lastWrite = std::filesystem::last_write_time(path, error);
        SPDLOG_INFO("Enabled={}, Resolution={}x{}, FOV={}, ShowOutsideRoom={}, HUD ScreenEdge={}, HideBar={}", Config::enabled,
            Config::width, Config::height, Config::fov, Config::showOutsideRoom, Config::hudAtScreenEdge, Config::hideHudBar);
        return true;
    }

    void Initialize()
    {
        wchar_t modulePath[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(thisModule, modulePath, MAX_PATH);
        if (length == 0 || length >= MAX_PATH)
            return;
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
            return;
        }
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        if (!ReadConfig(directory / (sFixName + ".ini")) || !Config::enabled)
            return;

        Image::Init();
        if (!Guarded(Canvas::Install))
            return;
        Guarded(LogicView::Install);
        Guarded(DrawArea::Install);
        if (Config::showOutsideRoom)
            Guarded(RoomClamp::Install);
        else
        {
            Guarded(RoomEdge::Install);
            Guarded(RoomEdge::InstallMargin);
        }
        if (Config::hudAtScreenEdge)
            Guarded(Hud::Install);
        if (Config::hideHudBar)
            Guarded(HudBar::Install);
        Window::Install();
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
