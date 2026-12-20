#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

namespace Game
{
    using Bytes = std::span<std::uint8_t>;
    using Pattern = std::vector<int>;

    constexpr int any = -1;

    Bytes image;
    std::vector<Bytes> code;

    void Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        image = { base, nt->OptionalHeader.SizeOfImage };
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
            if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
                code.push_back({ base + section.VirtualAddress, section.Misc.VirtualSize });
    }

    std::uint8_t* FindOne(const Pattern& pattern, const char* name)
    {
        const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == any || wanted == actual; };
        std::vector<std::uint8_t*> found;
        for (const Bytes area : code)
        {
            const auto next = [&](auto from) {
                return std::search(from, area.end(), pattern.begin(), pattern.end(), isSame);
            };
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

    std::size_t Offset(const void* address)
    {
        return static_cast<const std::uint8_t*>(address) - image.data();
    }

    template <class T>
    const T* RipTarget(const std::uint8_t* instructionEnd)
    {
        std::int32_t displacement = 0;
        std::memcpy(&displacement, instructionEnd - sizeof(displacement), sizeof(displacement));
        return reinterpret_cast<const T*>(instructionEnd + displacement);
    }

    const void* Vtable(std::string_view className)
    {
        const std::string mangled = ".?AV" + std::string(className) + "@@";
        const char* name = mangled.c_str();
        const auto text = std::search(image.begin(), image.end(), name, name + mangled.size() + 1);
        if (text == image.end())
            return nullptr;
        const auto typeDescriptor = std::uint32_t(Offset(&*text) - 0x10);
        for (std::size_t at = 0; at + 24 <= image.size(); at += 4)
        {
            std::uint32_t locator[6];
            std::memcpy(locator, image.data() + at, sizeof(locator));
            if (locator[0] != 1 || locator[1] != 0 || locator[3] != typeDescriptor || locator[5] != at)
                continue;
            const auto wanted = reinterpret_cast<std::uintptr_t>(image.data() + at);
            for (std::size_t slot = 0; slot + 16 <= image.size(); slot += 8)
            {
                std::uintptr_t pointer = 0;
                std::memcpy(&pointer, image.data() + slot, sizeof(pointer));
                if (pointer == wanted)
                    return image.data() + slot + 8;
            }
        }
        return nullptr;
    }

    bool Write(std::uint8_t* address, std::span<const std::uint8_t> bytes)
    {
        DWORD protection = 0;
        if (!VirtualProtect(address, bytes.size(), PAGE_EXECUTE_READWRITE, &protection))
            return false;
        std::memcpy(address, bytes.data(), bytes.size());
        VirtualProtect(address, bytes.size(), protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), address, bytes.size());
        return true;
    }
}

constexpr float wideAspect = 16.0f / 9.0f;
constexpr std::uint8_t shortJump = 0xEB;

struct Size
{
    int width = 0;
    int height = 0;
};

namespace FullScreen
{
    struct BoxClamp
    {
        const char* name;
        Game::Pattern pattern;
        std::size_t wideAspectLoadEnd;
        std::size_t branch;
    };

    const BoxClamp clampWidth{
        .name = "16:9 width clamp",
        .pattern = {
            0xF3, 0x0F, 0x5E, 0xF0,
            0xE8, Game::any, Game::any, Game::any, Game::any,
            0x0F, 0x2F, 0x35, Game::any, Game::any, Game::any, Game::any,
            0x76, Game::any,
            0x66, 0x0F, 0x6E, 0x40, 0x08,
        },
        .wideAspectLoadEnd = 16,
        .branch = 16,
    };

    const BoxClamp clampHeight{
        .name = "16:9 height clamp",
        .pattern = {
            0xF3, 0x0F, 0x5E, 0xF0,
            0xF3, 0x0F, 0x10, 0x05, Game::any, Game::any, Game::any, Game::any,
            0x0F, 0x2F, 0xC6,
            0x76, Game::any,
            0xE8,
        },
        .wideAspectLoadEnd = 12,
        .branch = 15,
    };

    bool Remove(const BoxClamp& clamp)
    {
        std::uint8_t* const site = Game::FindOne(clamp.pattern, clamp.name);
        if (!site)
            return false;
        const std::uint8_t jump[] = { shortJump };
        if (std::abs(*Game::RipTarget<float>(site + clamp.wideAspectLoadEnd) - wideAspect) > 1e-4f ||
            !Game::Write(site + clamp.branch, jump))
        {
            SPDLOG_ERROR("{} not recognised.", clamp.name);
            return false;
        }
        SPDLOG_INFO("{} at game+0x{:X} removed.", clamp.name, Game::Offset(site + clamp.branch));
        return true;
    }

    bool Install()
    {
        return Remove(clampWidth) && Remove(clampHeight);
    }
}

namespace Interface
{
    const Game::Pattern cameraDistance{
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x35, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x5E, 0xF0,
        0xF3, 0x0F, 0x10, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xE8,
    };
    constexpr std::size_t wideAspectLoadEnd = 13;
    constexpr std::size_t aspectDivide = 13;

    SafetyHookMid keepHeight;
    float screenAspect = wideAspect;

    void OnCameraDistance(SafetyHookContext& context)
    {
        screenAspect = context.xmm0.f32[0];
        context.xmm0.f32[0] = std::min(screenAspect, wideAspect);
    }

    bool Install()
    {
        std::uint8_t* const site = Game::FindOne(cameraDistance, "Interface camera");
        if (!site)
            return false;
        if (std::abs(*Game::RipTarget<float>(site + wideAspectLoadEnd) - wideAspect) > 1e-4f)
        {
            SPDLOG_ERROR("Interface camera not recognised.");
            return false;
        }
        keepHeight = safetyhook::create_mid(site + aspectDivide, OnCameraDistance);
        if (!keepHeight)
            return false;
        SPDLOG_INFO("Interface camera at game+0x{:X} keeps the 16:9 layout.", Game::Offset(site + aspectDivide));
        return true;
    }
}

namespace Movie
{
    const Game::Pattern screenProjection{
        0xF3, 0x0F, 0x10, 0x1D, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x15, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x28, 0xCF,
        0x48, 0x8D, 0x4C, 0x24, 0x50,
        0xE8,
    };
    constexpr std::size_t heightLoadEnd = 8;
    constexpr std::size_t widthLoadEnd = 16;
    constexpr std::size_t buildProjection = 24;
    constexpr std::size_t topArgument = 0x20;
    constexpr float movieWidth = 1280.0f;
    constexpr float movieHeight = 720.0f;

    SafetyHookMid pillarbox;

    void OnBuildProjection(SafetyHookContext& context)
    {
        const float aspect = Interface::screenAspect;
        if (aspect > wideAspect)
        {
            const float halfWidth = movieHeight * aspect / 2;
            context.xmm1.f32[0] = movieWidth / 2 - halfWidth;
            context.xmm2.f32[0] = movieWidth / 2 + halfWidth;
        }
        else if (aspect > 0)
        {
            const float halfHeight = movieWidth / aspect / 2;
            context.xmm3.f32[0] = movieHeight / 2 + halfHeight;
            *reinterpret_cast<float*>(context.rsp + topArgument) = movieHeight / 2 - halfHeight;
        }
    }

    bool Install()
    {
        std::uint8_t* const site = Game::FindOne(screenProjection, "Movie screen");
        if (!site)
            return false;
        if (*Game::RipTarget<float>(site + heightLoadEnd) != movieHeight ||
            *Game::RipTarget<float>(site + widthLoadEnd) != movieWidth)
        {
            SPDLOG_ERROR("Movie screen not recognised.");
            return false;
        }
        pillarbox = safetyhook::create_mid(site + buildProjection, OnBuildProjection);
        if (!pillarbox)
            return false;
        SPDLOG_INFO("Movie screen at game+0x{:X} stays 16:9.", Game::Offset(site + buildProjection));
        return true;
    }
}

namespace Hud
{
    enum class Layout
    {
        Edges = 0,
        Centred = 1,
        EdgesUpTo16By9 = 2,
    };

    struct Anchor
    {
        const char* className;
        int horizontal;
        int vertical;
        const void* vtable = nullptr;
    };

    Anchor anchors[] = {
        { "CMenuObjBtlStatus", 0, 1 },
        { "CMenuObjBtlOVL", -1, 1 },
        { "CMenuObjBtlSupport", -1, -1 },
        { "CMenuObjBtlGauge", -1, -1 },
        { "CMenuObjBtlSkillName", 0, -1 },
    };

    const Game::Pattern placeObject{
        0x48, 0x89, 0x5C, 0x24, 0x08,
        0x55,
        0x48, 0x8D, 0x6C, 0x24, 0xE0,
        0x48, 0x81, 0xEC, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x89, Game::any, Game::any, Game::any, Game::any,
        0x48, 0x8B, 0xD9,
        0xF3, 0x0F, 0x59, 0x0D, Game::any, Game::any, Game::any, Game::any,
        0x48, 0x8D, 0x4D, Game::any,
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x9B, Game::any, Game::any, Game::any, Game::any,
        0x48, 0x8D, 0x4D, Game::any,
        0xF3, 0x0F, 0x10, 0x93, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x8B, Game::any, Game::any, Game::any, Game::any,
        0xE8,
    };
    constexpr std::size_t degreesToRadiansLoadEnd = 37;
    constexpr float degreesToRadians = 3.14159265f / 180.0f;
    constexpr std::size_t worldPosition = 0x40;
    constexpr float layoutWidth = 1280.0f;
    constexpr float layoutHeight = 720.0f;

    Layout layout = Layout::EdgesUpTo16By9;
    SafetyHookInline place;

    std::uintptr_t OnPlaceObject(std::uint8_t* object)
    {
        const auto result = place.call<std::uintptr_t>(object);
        const float aspect = Interface::screenAspect;
        if (aspect <= 0)
            return result;
        const void* vtable = *reinterpret_cast<const void**>(object);
        for (const Anchor& anchor : anchors)
        {
            if (anchor.vtable != vtable)
                continue;
            float* position = reinterpret_cast<float*>(object + worldPosition);
            if (aspect < wideAspect)
                position[1] += anchor.vertical * (layoutWidth / aspect - layoutHeight) / 2;
            else if (layout == Layout::Edges)
                position[0] += anchor.horizontal * (layoutHeight * aspect - layoutWidth) / 2;
            break;
        }
        return result;
    }

    bool Install(Layout value)
    {
        layout = value;
        if (layout == Layout::Centred)
            return true;
        std::uint8_t* const site = Game::FindOne(placeObject, "Menu object placement");
        if (!site)
            return false;
        if (std::abs(*Game::RipTarget<float>(site + degreesToRadiansLoadEnd) - degreesToRadians) > 1e-6f)
        {
            SPDLOG_ERROR("Menu object placement not recognised.");
            return false;
        }
        for (Anchor& anchor : anchors)
        {
            anchor.vtable = Game::Vtable(anchor.className);
            if (!anchor.vtable)
            {
                SPDLOG_ERROR("{} not found.", anchor.className);
                return false;
            }
        }
        place = safetyhook::create_inline(site, OnPlaceObject);
        if (!place)
            return false;
        SPDLOG_INFO("Battle HUD at game+0x{:X}, layout {}.", Game::Offset(site), int(layout));
        return true;
    }
}

namespace Fov
{
    const Game::Pattern sceneProjection{
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x9B, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x58, 0xF6,
        0xF3, 0x44, 0x0F, 0x5E, 0xC8,
        0x48, 0x8B, 0xCF,
        0xF3, 0x0F, 0x10, 0x83, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x28, 0xCE,
        0x41, 0x0F, 0x28, 0xD1,
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x20,
        0xE8,
    };
    constexpr std::size_t buildProjection = 46;
    constexpr float widest = 3.0f;

    float multiplier = 1.0f;
    SafetyHookMid widen;

    void OnBuildProjection(SafetyHookContext& context)
    {
        float& horizontalFov = context.xmm1.f32[0];
        const float aspect = 1.0f / context.xmm2.f32[0];
        const float scale = multiplier * std::max(aspect / wideAspect, 1.0f);
        horizontalFov = std::min(2.0f * std::atan(scale * std::tan(horizontalFov / 2.0f)), widest);
    }

    bool Install(float value)
    {
        multiplier = value;
        std::uint8_t* const site = Game::FindOne(sceneProjection, "Scene FOV");
        if (!site)
            return false;
        widen = safetyhook::create_mid(site + buildProjection, OnBuildProjection);
        if (!widen)
            return false;
        SPDLOG_INFO("Scene FOV at game+0x{:X}, Hor+ above 16:9, multiplier {}.", Game::Offset(site + buildProjection), multiplier);
        return true;
    }
}

namespace Glow
{
    const Game::Pattern radiusScale{
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x5E, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x44, 0x0F, 0x59, 0xD0,
    };
    constexpr std::size_t referenceWidthLoadEnd = 13;
    constexpr std::size_t divide = 5;
    constexpr float referenceWidth = 1280.0f;

    constexpr std::size_t functionStart = 0x24;

    SafetyHookMid keepRadius;
    std::uint8_t* function = nullptr;
    const std::uint8_t* boxWidth = nullptr;

    void OnRadiusScale(SafetyHookContext& context)
    {
        const float aspect = Interface::screenAspect;
        if (aspect > wideAspect)
            context.xmm0.f32[0] *= wideAspect / aspect;
    }

    bool Install()
    {
        std::uint8_t* const site = Game::FindOne(radiusScale, "Glow radius");
        if (!site)
            return false;
        if (*Game::RipTarget<float>(site + referenceWidthLoadEnd) != referenceWidth)
        {
            SPDLOG_ERROR("Glow radius not recognised.");
            return false;
        }
        boxWidth = Game::RipTarget<std::uint8_t>(site + 5);
        keepRadius = safetyhook::create_mid(site + divide, OnRadiusScale);
        if (!keepRadius)
            return false;
        function = site - functionStart;
        SPDLOG_INFO("Glow radius at game+0x{:X} keeps the 16:9 size.", Game::Offset(site + divide));
        return true;
    }
}

namespace Portrait
{
    const Game::Pattern targetSize{
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x59, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x5E, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x2C, 0xC0,
        0x89, 0x47, 0x04,
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x59, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x5E, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x44, 0x0F, 0x2C, 0xC0,
        0x44, 0x89, 0x47, 0x08,
    };
    constexpr std::size_t storeHeight = 54;
    constexpr std::size_t widthField = 4;

    SafetyHookMid keepShape;

    void OnTargetSize(SafetyHookContext& context)
    {
        int& width = *reinterpret_cast<int*>(context.rdi + widthField);
        const int height = int(context.r8);
        if (width * 9 > height * 16)
            width = int(std::lround(height * wideAspect));
        else
            context.r8 = std::uint32_t(std::lround(width / wideAspect));
    }

    bool Install()
    {
        std::uint8_t* const site = Game::FindOne(targetSize, "Skit portrait");
        if (!site)
            return false;
        if (Game::RipTarget<std::uint8_t>(site + 5) != Glow::boxWidth)
        {
            SPDLOG_ERROR("Skit portrait not recognised.");
            return false;
        }
        keepShape = safetyhook::create_mid(site + storeHeight, OnTargetSize);
        if (!keepShape)
            return false;
        SPDLOG_INFO("Skit portrait at game+0x{:X} keeps the 16:9 shape.", Game::Offset(site + storeHeight));
        return true;
    }
}

namespace SoftFilter
{
    const Game::Pattern fullScreenBlur{
        0x45, 0x33, 0xC9,
        0xF3, 0x0F, 0x10, 0x51, 0x04,
        0x33, 0xD2,
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x38,
        0x48, 0x8B, 0xC8,
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x30,
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x28,
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x20,
        0xE8,
    };
    constexpr std::size_t radiusCall = 37;

    SafetyHookMid zeroRadius;

    void OnBlur(SafetyHookContext& context)
    {
        context.xmm2.f32[0] = 0.0f;
    }

    bool Install(bool enabled)
    {
        if (enabled)
            return true;
        std::uint8_t* const site = Game::FindOne(fullScreenBlur, "Soft filter");
        if (!site)
            return false;
        if (Game::RipTarget<std::uint8_t>(site + radiusCall + 5) != Glow::function)
        {
            SPDLOG_ERROR("Soft filter not recognised.");
            return false;
        }
        zeroRadius = safetyhook::create_mid(site + radiusCall, OnBlur);
        if (!zeroRadius)
            return false;
        SPDLOG_INFO("Soft filter at game+0x{:X} off.", Game::Offset(site + radiusCall));
        return true;
    }
}

namespace Bloom
{
    const Game::Pattern softFocus{
        0x48, 0x89, 0x5C, 0x24, 0x10,
        0x48, 0x89, 0x74, 0x24, 0x18,
        0x57,
        0x48, 0x83, 0xEC, 0x60,
        0x80, 0x39, 0x00,
        0x49, 0x8B, 0xF9,
        0x49, 0x8B, 0xF0,
        0x48, 0x8B, 0xD9,
        0x0F, 0x84, Game::any, Game::any, Game::any, Game::any,
        0x80, 0x79, 0x20, 0x00,
    };
    constexpr std::size_t skipBranch = 27;
    constexpr std::size_t skipBranchEnd = 33;
    constexpr std::uintptr_t zeroFlag = 0x40;

    SafetyHookMid skip;

    void OnEnabledCheck(SafetyHookContext& context)
    {
        context.rflags |= zeroFlag;
    }

    bool CallsGlowRadius(std::uint8_t* from, const std::uint8_t* to)
    {
        for (std::uint8_t* at = from; at + 5 <= to; ++at)
            if (*at == 0xE8 && Game::RipTarget<std::uint8_t>(at + 5) == Glow::function)
                return true;
        return false;
    }

    bool Install(bool enabled)
    {
        if (enabled)
            return true;
        std::uint8_t* const site = Game::FindOne(softFocus, "Bloom");
        if (!site)
            return false;
        if (!CallsGlowRadius(site + skipBranchEnd, Game::RipTarget<std::uint8_t>(site + skipBranchEnd)))
        {
            SPDLOG_ERROR("Bloom not recognised.");
            return false;
        }
        skip = safetyhook::create_mid(site + skipBranch, OnEnabledCheck);
        if (!skip)
            return false;
        SPDLOG_INFO("Bloom at game+0x{:X} off.", Game::Offset(site + skipBranch));
        return true;
    }
}

namespace Resolution
{
    struct DisplaySettings
    {
        int vsync;
        int width;
        int height;
        int windowMode;
        std::uint8_t rest[0x14];
    };
    static_assert(sizeof(DisplaySettings) == 0x24);

    constexpr int borderless = 2;

    const Game::Pattern settingsGetter{
        0x48, 0x83, 0xEC, 0x28,
        0x80, 0x3D, Game::any, Game::any, Game::any, Game::any, 0x00,
        0x75, Game::any,
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x10, 0x00,
        0x0F, 0x11, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x10, 0x48, 0x10,
        0x0F, 0x11, 0x0D, Game::any, Game::any, Game::any, Game::any,
        0x8B, 0x40, 0x20,
        0x89, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0x84, 0xC0,
        0x75, 0x05,
        0xE8, Game::any, Game::any, Game::any, Game::any,
        0x48, 0x8D, 0x05, Game::any, Game::any, Game::any, Game::any,
    };
    constexpr std::size_t copyTargetEnd = 28;
    constexpr std::size_t saveCallEnd = 62;
    constexpr std::size_t resultAddressEnd = 69;

    Size wanted;
    DisplaySettings* stored = nullptr;
    DisplaySettings forced{};
    DisplaySettings handedOut{};
    SafetyHookInline getter;
    SafetyHookInline save;

    void KeepMenuChanges()
    {
        if (handedOut.windowMode != borderless)
            return;
        if (forced.vsync != handedOut.vsync)
            stored->vsync = forced.vsync;
        for (std::size_t i = 0; i < sizeof(forced.rest); ++i)
            if (forced.rest[i] != handedOut.rest[i])
                stored->rest[i] = forced.rest[i];
    }

    DisplaySettings* OnGetSettings()
    {
        auto* const settings = getter.call<DisplaySettings*>();
        if (settings != stored)
            return settings;
        KeepMenuChanges();
        forced = *settings;
        forced.width = wanted.width;
        forced.height = wanted.height;
        forced.windowMode = borderless;
        handedOut = forced;
        return &forced;
    }

    std::uintptr_t OnSave()
    {
        KeepMenuChanges();
        handedOut = forced;
        return save.call<std::uintptr_t>();
    }

    bool Install(Size size)
    {
        wanted = size;
        std::uint8_t* const function = Game::FindOne(settingsGetter, "Display settings");
        if (!function)
            return false;
        stored = const_cast<DisplaySettings*>(Game::RipTarget<DisplaySettings>(function + resultAddressEnd));
        if (Game::RipTarget<DisplaySettings>(function + copyTargetEnd) != stored)
        {
            SPDLOG_ERROR("Display settings not recognised.");
            return false;
        }
        const auto saveFunction = const_cast<std::uint8_t*>(Game::RipTarget<std::uint8_t>(function + saveCallEnd));
        save = safetyhook::create_inline(saveFunction, OnSave, SafetyHookInline::StartDisabled);
        getter = safetyhook::create_inline(function, OnGetSettings, SafetyHookInline::StartDisabled);
        if (!save || !getter || !save.enable() || !getter.enable())
            return false;
        SPDLOG_INFO("Display settings at game+0x{:X}: {}x{} borderless.", Game::Offset(function), size.width, size.height);
        return true;
    }
}

namespace Borderless
{
    SafetyHookInline setWindowPos;

    RECT CentredOnMonitor(HWND window, int width, int height)
    {
        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
        const RECT& monitor = info.rcMonitor;
        const int monitorWidth = monitor.right - monitor.left;
        const int monitorHeight = monitor.bottom - monitor.top;
        const double fit = std::min({ 1.0, double(monitorWidth) / width, double(monitorHeight) / height });
        width = int(std::lround(width * fit));
        height = int(std::lround(height * fit));
        const int left = monitor.left + (monitorWidth - width) / 2;
        const int top = monitor.top + (monitorHeight - height) / 2;
        return { left, top, left + width, top + height };
    }

    bool IsGameWindow(HWND window)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        return process == GetCurrentProcessId() && !GetParent(window) &&
               (GetWindowLongW(window, GWL_STYLE) & WS_POPUP);
    }

    BOOL WINAPI OnSetWindowPos(HWND window, HWND after, int x, int y, int width, int height, UINT flags)
    {
        if (!(flags & SWP_NOSIZE) && IsGameWindow(window))
        {
            const RECT place = CentredOnMonitor(window, width, height);
            x = place.left;
            y = place.top;
            width = place.right - place.left;
            height = place.bottom - place.top;
            flags &= ~SWP_NOMOVE;
        }
        return setWindowPos.stdcall<BOOL>(window, after, x, y, width, height, flags);
    }

    bool Install()
    {
        setWindowPos = safetyhook::create_inline(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowPos"),
                                                 OnSetWindowPos, SafetyHookInline::StartDisabled);
        return setWindowPos && setWindowPos.enable();
    }
}

std::filesystem::path ModulePath(HMODULE module)
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    return path;
}

void OpenLog(const std::filesystem::path& file)
{
    try
    {
        spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, file.string(), true));
        spdlog::flush_on(spdlog::level::info);
    }
    catch (const spdlog::spdlog_ex& error)
    {
        OutputDebugStringA(error.what());
    }
}

void UsePhysicalPixels()
{
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
}

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    const auto folder = ModulePath(module).parent_path();
    OpenLog(folder / (sFixName + ".log"));
    std::error_code error;
    const auto executable = ModulePath(nullptr);
    SPDLOG_INFO("{} v{}.{}.{}, {} ({} bytes).", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH,
                executable.filename().string(), std::filesystem::file_size(executable, error));
    const auto ini = folder / (sFixName + ".ini");
    UsePhysicalPixels();
    Game::Load();
    bool supported = FullScreen::Install() && Interface::Install() && Movie::Install() && Glow::Install() && Portrait::Install();
    const Size size{ int(GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str())),
                     int(GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str())) };
    if (size.width > 0 && size.height > 0)
        supported = Resolution::Install(size) && Borderless::Install() && supported;
    wchar_t fov[32]{};
    GetPrivateProfileStringW(L"FOV", L"Multiplier", L"1", fov, 32, ini.c_str());
    const float parsed = std::wcstof(fov, nullptr);
    const float multiplier = parsed > 0 ? std::clamp(parsed, 0.5f, 2.0f) : 1.0f;
    supported = Fov::Install(multiplier) && supported;
    supported = SoftFilter::Install(GetPrivateProfileIntW(L"Image", L"SoftFilter", 0, ini.c_str()) != 0) && supported;
    supported = Bloom::Install(GetPrivateProfileIntW(L"Image", L"Bloom", 0, ini.c_str()) != 0) && supported;
    const int layout = int(GetPrivateProfileIntW(L"HUD", L"Layout", 2, ini.c_str()));
    supported = Hud::Install(Hud::Layout(std::clamp(layout, 0, 2))) && supported;
    if (!supported)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
    return TRUE;
}
