#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

namespace Config
{
    bool fixHud = true;
    bool bottomEdge = true;
    float ultrawide = 1.0f;
    bool fixFov = true;
    float fovMultiplier = 1.0f;

    std::wstring Text(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key, const wchar_t* fallback)
    {
        wchar_t text[64]{};
        GetPrivateProfileStringW(section, key, fallback, text, static_cast<DWORD>(std::size(text)), ini.c_str());
        return text;
    }

    bool Flag(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key)
    {
        const std::wstring value = Text(ini, section, key, L"true");
        return _wcsicmp(value.c_str(), L"true") == 0 || std::wcstol(value.c_str(), nullptr, 10) != 0;
    }

    void Load(const std::filesystem::path& ini)
    {
        fixHud = Flag(ini, L"HUD", L"Fix");
        bottomEdge = Flag(ini, L"HUD", L"BottomEdge");
        ultrawide = std::clamp(std::wcstof(Text(ini, L"HUD", L"Ultrawide", L"100").c_str(), nullptr), 0.0f, 100.0f) / 100.0f;
        fixFov = Flag(ini, L"FOV", L"Fix");
        fovMultiplier = std::clamp(std::wcstof(Text(ini, L"FOV", L"Multiplier", L"1.0").c_str(), nullptr), 0.5f, 2.0f);
        SPDLOG_INFO("HUD fix: {}. Bottom edge: {}. Ultrawide HUD centring: {}. FOV fix: {}. FOV multiplier: {}.", fixHud,
                    bottomEdge, ultrawide, fixFov, fovMultiplier);
    }
}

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
        code.clear();
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
            if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
                code.push_back({ base + section.VirtualAddress, section.Misc.VirtualSize });
    }

    bool Contains(Bytes area, const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= area.data() && byte + size <= area.data() + area.size();
    }

    bool IsCode(const void* address, std::size_t size)
    {
        return std::ranges::any_of(code, [&](Bytes section) { return Contains(section, address, size); });
    }

    std::vector<std::uint8_t*> FindAll(const Pattern& pattern, std::span<const Bytes> areas = code)
    {
        const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == any || wanted == actual; };
        std::vector<std::uint8_t*> found;
        for (const Bytes area : areas)
        {
            const auto next = [&](auto from) {
                return std::search(from, area.end(), pattern.begin(), pattern.end(), isSame);
            };
            for (auto match = next(area.begin()); match != area.end(); match = next(match + 1))
                found.push_back(&*match);
        }
        return found;
    }

    std::vector<std::uint8_t*> FindIn(std::uint8_t* from, std::size_t length, const Pattern& pattern)
    {
        if (!IsCode(from, length))
            return {};
        const Bytes area{ from, length };
        return FindAll(pattern, { &area, 1 });
    }

    template <typename Value>
    Value Read(const void* address)
    {
        Value value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    }

    template <typename Value>
    Value& Field(void* object, std::ptrdiff_t offset)
    {
        return *reinterpret_cast<Value*>(static_cast<std::uint8_t*>(object) + offset);
    }

    Pattern BytesOf(std::int32_t value)
    {
        const auto bytes = reinterpret_cast<const std::uint8_t*>(&value);
        return { bytes[0], bytes[1], bytes[2], bytes[3] };
    }

    Pattern Join(std::initializer_list<Pattern> parts)
    {
        Pattern joined;
        for (const Pattern& part : parts)
            joined.insert(joined.end(), part.begin(), part.end());
        return joined;
    }

    std::uint8_t* RelativeTarget(std::uint8_t* instructionEnd)
    {
        return instructionEnd + Read<std::int32_t>(instructionEnd - sizeof(std::int32_t));
    }

    const float* RipTarget(std::uint8_t* instructionEnd)
    {
        const auto target = RelativeTarget(instructionEnd);
        return Contains(image, target, sizeof(float)) ? reinterpret_cast<const float*>(target) : nullptr;
    }

    std::size_t Offset(const void* address)
    {
        return static_cast<const std::uint8_t*>(address) - image.data();
    }

    bool Write(std::uint8_t* address, const void* bytes, std::size_t size)
    {
        DWORD protection = 0;
        if (!VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &protection))
            return false;
        std::memcpy(address, bytes, size);
        VirtualProtect(address, size, protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), address, size);
        return true;
    }
}

namespace Renderer
{
    struct Size
    {
        std::int32_t width;
        std::int32_t height;

        bool operator==(const Size&) const = default;
    };

    struct Layout
    {
        void** manager = nullptr;
        std::int32_t requestedMode = 0;
        std::int32_t contentSize = 0;
        std::uint8_t* aspectStore = nullptr;
        std::int32_t aspect = 0;

        std::int32_t ActiveMode() const { return requestedMode - static_cast<std::int32_t>(sizeof(std::int32_t)); }
        void* Manager() const { return *manager; }
        Size Content() const { return Game::Field<Size>(Manager(), contentSize); }
    };

    Layout layout;

    float ScreenAspect()
    {
        void* const manager = layout.Manager();
        if (!manager)
            return 0.0f;
        const auto& size = Game::Field<std::int32_t[2]>(manager, layout.contentSize);
        return size[1] > 0 ? static_cast<float>(size[0]) / static_cast<float>(size[1]) : 0.0f;
    }

    bool FindManager()
    {
        constexpr std::uint8_t storeRequestedMode[] = { 0x89, 0x91 };
        const Game::Pattern selectPresetMode{
            0x48, 0x8B, 0x0D, Game::any, Game::any, Game::any, Game::any,
            0xFF, 0xC2,
            0xE8, Game::any, Game::any, Game::any, Game::any,
        };
        std::vector<std::pair<void**, std::int32_t>> found;
        for (std::uint8_t* const match : Game::FindAll(selectPresetMode))
        {
            std::uint8_t* const setter = Game::RelativeTarget(match + 14);
            const auto manager = reinterpret_cast<void**>(Game::RelativeTarget(match + 7));
            if (Game::IsCode(setter, 6) && std::memcmp(setter, storeRequestedMode, 2) == 0 &&
                Game::Contains(Game::image, manager, sizeof(void*)))
                found.emplace_back(manager, Game::Read<std::int32_t>(setter + 2));
        }
        if (found.size() != 1)
            return false;
        std::tie(layout.manager, layout.requestedMode) = found.front();
        const Game::Pattern compareModes = Game::Join({ { 0x8B, 0x81 }, Game::BytesOf(layout.requestedMode),
                                                        { Game::any, Game::any, Game::any, 0x39, 0x81 },
                                                        Game::BytesOf(layout.ActiveMode()) });
        return Game::FindAll(compareModes).size() == 1;
    }

    bool FindContent(std::uint8_t* applyKeepSize)
    {
        const Game::Pattern storeContent{ 0x66, 0x0F, 0x6E, 0xC9, 0x66, 0x0F, 0x6E, 0xC2, 0x0F, 0x5B, 0xC9, 0x89, 0x8B };
        const Game::Pattern storeAspect{ 0xF3, 0x0F, 0x11, 0x8B };
        const auto content = Game::FindIn(applyKeepSize, storeContent.size(), storeContent);
        if (content.size() != 1)
            return false;
        layout.contentSize = Game::Read<std::int32_t>(applyKeepSize + storeContent.size());
        const auto aspect = Game::FindIn(applyKeepSize, 0x40, storeAspect);
        if (aspect.empty())
            return false;
        layout.aspectStore = aspect.front();
        layout.aspect = Game::Read<std::int32_t>(layout.aspectStore + storeAspect.size());
        return true;
    }
}

namespace Letterbox
{
    constexpr std::size_t expectedSites = 5;

    struct Site
    {
        std::uint8_t* skipJump;
        const float* wide;
        const float* ultrawide;

        std::uint8_t* KeepSize() const { return skipJump + 2 + static_cast<std::int8_t>(skipJump[1]); }

        bool IsFitToPresetAspect() const
        {
            constexpr float wideAspect = 16.0f / 9.0f;
            constexpr float ultrawideAspect = 64.0f / 27.0f;
            constexpr float tolerance = 1e-4f;
            return wide && ultrawide && std::abs(*wide - wideAspect) < tolerance &&
                   std::abs(*ultrawide - ultrawideAspect) < tolerance;
        }
    };

    bool IsRex(std::uint8_t byte)
    {
        return (byte & 0xF0) == 0x40;
    }

    bool IsRipLoad(const std::uint8_t* bytes)
    {
        constexpr std::uint8_t ripMode = 0x05;
        return bytes[0] == 0xF3 && bytes[1] == 0x0F && bytes[2] == 0x10 && (bytes[3] & 0xC7) == ripMode;
    }

    std::optional<Site> ReadSite(std::uint8_t* skipJump)
    {
        constexpr std::size_t jumpLength = 2;
        constexpr std::size_t loadLength = 8;
        std::uint8_t* const wideLoad = skipJump + jumpLength;
        std::uint8_t* compare = wideLoad + loadLength;
        if (!IsRipLoad(wideLoad) || !Game::IsCode(compare, 16))
            return std::nullopt;
        if (IsRex(compare[0]))
            ++compare;
        const bool comparesWithTwo = compare[0] == 0x83 && compare[1] >= 0xF8 && compare[2] == 0x02;
        const bool skipsIfNotTwo = compare[3] == 0x75;
        std::uint8_t* const ultrawideLoad = compare + 5;
        if (!comparesWithTwo || !skipsIfNotTwo || !IsRipLoad(ultrawideLoad))
            return std::nullopt;
        return Site{ skipJump, Game::RipTarget(wideLoad + loadLength), Game::RipTarget(ultrawideLoad + loadLength) };
    }

    std::vector<Site> FindSites()
    {
        const Game::Pattern testThenSkip{ 0x85, Game::any, 0x7E, Game::any, 0xF3, 0x0F, 0x10 };
        std::vector<Site> sites;
        for (std::uint8_t* const match : Game::FindAll(testThenSkip))
            if (const auto site = ReadSite(match + 2))
                sites.push_back(*site);
        return sites;
    }

    void RebuildExistingLayout()
    {
        constexpr std::int32_t noMode = -1;
        void* const manager = Renderer::layout.Manager();
        if (!manager)
            return;
        auto& active = Game::Field<std::int32_t>(manager, Renderer::layout.ActiveMode());
        const auto requested = Game::Field<std::int32_t>(manager, Renderer::layout.requestedMode);
        if (active == requested && requested > 0)
        {
            active = noMode;
            SPDLOG_INFO("Renderer already set up in mode {}; it rebuilds its layout on the next frame.", requested);
        }
    }

    bool Remove()
    {
        constexpr std::uint8_t jumpAlways = 0xEB;
        const std::vector<Site> sites = FindSites();
        const bool valid = sites.size() == expectedSites &&
                           std::ranges::all_of(sites, [](const Site& site) { return site.IsFitToPresetAspect(); });
        if (!valid)
        {
            SPDLOG_ERROR("Found {} aspect preset fit(s), expected {}.", sites.size(), expectedSites);
            return false;
        }
        const bool contentFound = std::ranges::any_of(sites, [](const Site& site) {
            return Renderer::FindContent(site.KeepSize());
        });
        if (!Renderer::FindManager() || !contentFound)
        {
            SPDLOG_ERROR("Render manager fields not found.");
            return false;
        }
        for (const Site& site : sites)
        {
            if (!Game::Write(site.skipJump, &jumpAlways, 1))
                return false;
            SPDLOG_INFO("Aspect preset fit at game+0x{:X} now keeps the screen size.", Game::Offset(site.skipJump));
        }
        return true;
    }
}

namespace Ultrawide
{
    constexpr float wideAspect = 16.0f / 9.0f;

    SafetyHookMid factorHook;
    void** guiManager = nullptr;
    std::int32_t factorField = 0;

    float Factor(float aspect)
    {
        return aspect > wideAspect ? Config::ultrawide : 0.0f;
    }

    void Apply(float aspect)
    {
        if (factorField && *guiManager)
            Game::Field<float>(*guiManager, factorField) = Factor(aspect);
    }

    void OnFactorStore(SafetyHookContext& context)
    {
        if (void* const manager = Renderer::layout.Manager())
            context.xmm2.f32[0] = Factor(Game::Field<float>(manager, Renderer::layout.aspect));
    }

    std::uint8_t* FindSetter()
    {
        const Game::Pattern clampFactorThenReadAspect = Game::Join({
            { 0x0F, 0x57, 0xD2, 0x0F, 0x2F, 0xCA, 0x72, Game::any, 0x0F, 0x28, 0xD1,
              0xF3, 0x0F, 0x5D, 0x15, Game::any, Game::any, Game::any, Game::any,
              0xF3, 0x0F, 0x11, 0x91, Game::any, Game::any, Game::any, Game::any,
              0x48, 0x8B, 0x05, Game::any, Game::any, Game::any, Game::any,
              0xF3, 0x0F, 0x10, 0x80 },
            Game::BytesOf(Renderer::layout.aspect) });
        const auto found = Game::FindAll(clampFactorThenReadAspect);
        return found.size() == 1 ? found.front() : nullptr;
    }

    void** FindManager(std::uint8_t* setter)
    {
        const Game::Pattern passFactor{ 0x48, 0x8B, 0x0D, Game::any, Game::any, Game::any, Game::any,
                                        0x0F, 0x28, 0xC8, 0xE9, Game::any, Game::any, Game::any, Game::any };
        std::vector<void**> found;
        for (std::uint8_t* const match : Game::FindAll(passFactor))
            if (Game::RelativeTarget(match + passFactor.size()) == setter)
                found.push_back(reinterpret_cast<void**>(Game::RelativeTarget(match + 7)));
        return found.size() == 1 && Game::Contains(Game::image, found.front(), sizeof(void*)) ? found.front() : nullptr;
    }

    bool Install()
    {
        constexpr std::size_t storeFactor = 19;
        std::uint8_t* const setter = FindSetter();
        void** const manager = setter ? FindManager(setter) : nullptr;
        if (!manager)
        {
            SPDLOG_ERROR("Ultrawide UI layout setter not found.");
            return false;
        }
        const auto field = Game::Read<std::int32_t>(setter + storeFactor + 4);
        factorHook = safetyhook::create_mid(setter + storeFactor, OnFactorStore);
        if (!factorHook)
            return false;
        guiManager = manager;
        factorField = field;
        SPDLOG_INFO("Ultrawide UI layout setter at game+0x{:X} sets the HUD centring.", Game::Offset(setter));
        return true;
    }
}

namespace Hud
{
    SafetyHookMid aspectHook;

    void OnAspectStore(SafetyHookContext& context)
    {
        constexpr float wideAspect = 16.0f / 9.0f;
        float& aspect = context.xmm1.f32[0];
        Ultrawide::Apply(aspect);
        if (Config::fixHud)
            aspect = (std::max)(aspect, wideAspect);
    }

    bool Install()
    {
        aspectHook = safetyhook::create_mid(Renderer::layout.aspectStore, OnAspectStore);
        if (!aspectHook)
            return false;
        SPDLOG_INFO("GUI aspect store at game+0x{:X} sets the HUD width.", Game::Offset(Renderer::layout.aspectStore));
        return true;
    }
}

namespace Fov
{
    SafetyHookMid projectionHook;

    void OnProjection(SafetyHookContext& context)
    {
        constexpr float wideAspect = 16.0f / 9.0f;
        constexpr float maxFov = 170.0f * 3.14159265f / 180.0f;
        const float aspect = context.xmm0.f32[0];
        float& fov = context.xmm3.f32[0];
        fov *= Config::fovMultiplier;
        if (Config::fixFov && aspect < wideAspect && std::abs(aspect - Renderer::ScreenAspect()) < 0.01f)
            fov = 2.0f * std::atan(std::tan(fov * 0.5f) * wideAspect / aspect);
        fov = (std::min)(fov, maxFov);
    }

    bool Install()
    {
        const Game::Pattern cameraProjection{
            0xF3, 0x0F, 0x10, 0x99, Game::any, Game::any, Game::any, Game::any,
            0x48, 0x8B, 0xDA,
            0xF3, 0x0F, 0x10, 0x81, Game::any, Game::any, Game::any, Game::any,
            0xF3, 0x0F, 0x10, 0x91, Game::any, Game::any, Game::any, Game::any,
            0xF3, 0x0F, 0x10, 0x89, Game::any, Game::any, Game::any, Game::any,
            0x48, 0x8B, 0xCA,
            0xF3, 0x0F, 0x59, 0x1D, Game::any, Game::any, Game::any, Game::any,
            0xF3, 0x0F, 0x11, 0x44, 0x24, 0x20, 0xE8 };
        constexpr std::size_t radiansEnd = 46;
        constexpr float degreesToRadians = 3.14159265f / 180.0f;
        const auto found = Game::FindAll(cameraProjection);
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Found {} camera projection(s), expected 1.", found.size());
            return false;
        }
        const float* const scale = Game::RipTarget(found.front() + radiansEnd);
        if (!scale || std::abs(*scale - degreesToRadians) > 1e-6f)
        {
            SPDLOG_ERROR("Camera projection does not convert degrees.");
            return false;
        }
        projectionHook = safetyhook::create_mid(found.front() + radiansEnd, OnProjection);
        if (!projectionHook)
            return false;
        SPDLOG_INFO("Camera projection at game+0x{:X} scales the FOV.", Game::Offset(found.front()));
        return true;
    }
}

namespace HudLayout
{
    constexpr std::ptrdiff_t parentOffset = 0x78;
    constexpr std::size_t getTypeSlot = 4;
    constexpr float wideAspect = 16.0f / 9.0f;
    constexpr float layoutHeight = 1080.0f;

    SafetyHookMid layoutHook;
    std::vector<std::uintptr_t> typeGetters;

    std::uintptr_t FindTypeGetter(std::string_view name)
    {
        Game::Pattern text(name.begin(), name.end());
        text.push_back(0);
        const auto names = Game::FindAll(text, { &Game::image, 1 });
        if (names.size() != 1)
            return 0;
        const auto nameAddress = reinterpret_cast<std::uintptr_t>(names.front());
        const Game::Pattern loadType{ 0x48, 0x8D, 0x05, Game::any, Game::any, Game::any, Game::any, 0xC3 };
        for (std::uint8_t* const getter : Game::FindAll(loadType))
        {
            const auto type = Game::RelativeTarget(getter + 7);
            if (Game::Contains(Game::image, type + sizeof(void*), sizeof(void*)) &&
                Game::Read<std::uintptr_t>(type + sizeof(void*)) == nameAddress)
                return reinterpret_cast<std::uintptr_t>(getter);
        }
        return 0;
    }

    bool IsTopLevel(std::uintptr_t element)
    {
        const auto parent = *reinterpret_cast<const std::uintptr_t*>(element + parentOffset);
        return parent && !*reinterpret_cast<const std::uintptr_t*>(parent + parentOffset);
    }

    bool IsBottomHud(std::uintptr_t owner)
    {
        const auto vtable = *reinterpret_cast<const std::uintptr_t* const*>(owner);
        return std::ranges::find(typeGetters, vtable[getTypeSlot]) != typeGetters.end();
    }

    void OnElementLayout(SafetyHookContext& context)
    {
        const float aspect = Renderer::ScreenAspect();
        if (aspect <= 0.0f || !context.rdi)
            return;
        if (aspect < wideAspect && IsTopLevel(context.rbx) && IsBottomHud(context.rdi))
            context.xmm4.f32[0] += layoutHeight * wideAspect / aspect - layoutHeight;
    }

    std::uint8_t* FindElementLayout()
    {
        const Game::Pattern loadPosition{
            0x48, 0x8B, 0xB9, 0x80, 0x00, 0x00, 0x00, 0x48, 0x85, 0xFF, 0x0F, 0x84, Game::any, Game::any, Game::any, Game::any,
            0xF3, 0x0F, 0x10, 0x91, 0xB0, 0x00, 0x00, 0x00, 0xF3, 0x0F, 0x10, 0xA1, 0xB4, 0x00, 0x00, 0x00 };
        const Game::Pattern objectInRbx{ 0x48, 0x8B, 0xD9 };
        const Game::Pattern addOffsetThenOwnerFlags{ 0xF3, 0x41, 0x0F, 0x58, 0x90, Game::any, Game::any, Game::any, Game::any,
                                                     0x8B, 0x87, Game::any, Game::any, Game::any, Game::any, 0x0F, 0x57, 0xF6 };
        constexpr std::size_t addLength = 9;
        const auto loads = Game::FindAll(loadPosition);
        if (loads.size() != 1 || Game::FindIn(loads.front() - 0x40, 0x40, objectInRbx).empty())
            return nullptr;
        const auto adds = Game::FindIn(loads.front(), 0x100, addOffsetThenOwnerFlags);
        return adds.size() == 1 ? adds.front() + addLength : nullptr;
    }

    bool Install()
    {
        for (const std::string_view name : { "uGUIHudRadar", "uGUIHudItemWindow", "uGUIHudSlinger", "uGUIHudItemRingShortcut" })
        {
            const std::uintptr_t getter = FindTypeGetter(name);
            if (!getter)
            {
                SPDLOG_ERROR("GUI type {} not found.", name);
                return false;
            }
            typeGetters.push_back(getter);
        }
        std::uint8_t* const site = FindElementLayout();
        if (!site)
        {
            SPDLOG_ERROR("GUI element layout not found.");
            return false;
        }
        layoutHook = safetyhook::create_mid(site, OnElementLayout);
        if (!layoutHook)
            return false;
        SPDLOG_INFO("GUI element layout at game+0x{:X} places the bottom HUD.", Game::Offset(site));
        return true;
    }
}

std::filesystem::path ModulePath(HMODULE module)
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    return path;
}

void ReportUnsupported()
{
    MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
}

bool Install()
{
    if (!Letterbox::Remove())
        return false;
    if (!Ultrawide::Install())
        SPDLOG_WARN("Ultrawide HUD follows the game's own UI layout option.");
    if (!Hud::Install())
        SPDLOG_WARN("HUD stays at the game's own position.");
    if (Config::bottomEdge && !HudLayout::Install())
        SPDLOG_WARN("Bottom HUD stays at the game's own position.");
    if ((Config::fixFov || Config::fovMultiplier != 1.0f) && !Fov::Install())
        SPDLOG_WARN("FOV stays at the game's own value.");
    Letterbox::RebuildExistingLayout();
    return true;
}

DWORD WINAPI InstallWhenCodeIsReady(void*)
{
    constexpr int attempts = 100;
    constexpr DWORD retryDelayMs = 100;
    for (int attempt = 0; attempt < attempts && Letterbox::FindSites().size() != Letterbox::expectedSites;
         ++attempt, Sleep(retryDelayMs))
        Game::Load();
    if (!Install())
        ReportUnsupported();
    return 0;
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
    Config::Load(folder / (sFixName + ".ini"));
    Game::Load();
    if (Letterbox::FindSites().size() == Letterbox::expectedSites)
    {
        if (!Install())
            ReportUnsupported();
    }
    else if (const HANDLE thread = CreateThread(nullptr, 0, InstallWhenCodeIsReady, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
