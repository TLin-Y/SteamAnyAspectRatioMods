#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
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
    std::vector<Bytes> constants;

    void Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        image = { base, nt->OptionalHeader.SizeOfImage };
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
        {
            const Bytes area{ base + section.VirtualAddress, section.Misc.VirtualSize };
            if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
                code.push_back(area);
            else if (!(section.Characteristics & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_DISCARDABLE)))
                constants.push_back(area);
        }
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
constexpr std::uint8_t noOperation = 0x90;

struct BranchPatch
{
    const char* name;
    Game::Pattern pattern;
    std::optional<std::size_t> wideAspectLoadEnd;
    std::size_t toleranceLoadEnd;
    double tolerance;
    std::size_t branch;
    std::vector<std::uint8_t> replacement;
};

const BranchPatch keepFullHeight{
    .name = "Fitted height",
    .pattern = {
        0xF3, 0x0F, 0x10, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x15, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x5C, 0xC2,
        0x0F, 0x5A, 0xC8,
        0xF2, 0x0F, 0x10, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x66, 0x0F, 0x2F, 0xC1,
        0x76,
    },
    .wideAspectLoadEnd = 16,
    .toleranceLoadEnd = 31,
    .tolerance = -0.001,
    .branch = 35,
    .replacement = { shortJump },
};

const BranchPatch keepFullWidth{
    .name = "Fitted width",
    .pattern = {
        0xF3, 0x0F, 0x10, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x10, 0x0D, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x5C, 0xC1,
        0x0F, 0x5A, 0xC0,
        0x66, 0x0F, 0x2F, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x76,
    },
    .wideAspectLoadEnd = 16,
    .toleranceLoadEnd = 31,
    .tolerance = 0.001,
    .branch = 31,
    .replacement = { shortJump },
};

const BranchPatch keepFullScreenRect{
    .name = "Screen rectangle",
    .pattern = {
        0xF2, 0x0F, 0x10, 0x0D, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x5A, 0xD0,
        0x66, 0x0F, 0x2F, 0xCA,
        0x76, 0x05,
        0x48, 0x89, 0x01,
        0xEB,
    },
    .toleranceLoadEnd = 8,
    .tolerance = 0.001,
    .branch = 15,
    .replacement = { noOperation, noOperation },
};

bool Apply(const BranchPatch& patch)
{
    std::uint8_t* const site = Game::FindOne(patch.pattern, patch.name);
    if (!site)
        return false;
    const bool comparesWithWide = !patch.wideAspectLoadEnd ||
                                  std::abs(*Game::RipTarget<float>(site + *patch.wideAspectLoadEnd) - wideAspect) < 1e-4f;
    const bool hasTolerance = std::abs(*Game::RipTarget<double>(site + patch.toleranceLoadEnd) - patch.tolerance) < 1e-6;
    if (!comparesWithWide || !hasTolerance || !Game::Write(site + patch.branch, patch.replacement))
    {
        SPDLOG_ERROR("{} not recognised.", patch.name);
        return false;
    }
    SPDLOG_INFO("{} at game+0x{:X} keeps the full screen.", patch.name, Game::Offset(site + patch.branch));
    return true;
}

namespace Movies
{
    struct Viewport
    {
        int bufferWidth;
        int bufferHeight;
        int left;
        int top;
        int width;
        int height;
        int scissor[4];
        unsigned flags;
        float scale;
        float pixelAspect;
    };
    static_assert(sizeof(Viewport) == 0x34);

    constexpr std::size_t namePath[] = { 0x18, 0x150, 0x80 };
    constexpr std::size_t setBackgroundColorAfterSetViewport = 20;
    constexpr std::uint32_t opaqueBlack = 0xFF000000;

    const Game::Pattern setViewport{
        0x40, 0x53, 0x56, 0x57,
        0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00,
        0x48, 0x8B, 0xFA,
        0x48, 0x8D, 0xB1, Game::any, Game::any, 0x00, 0x00,
        0x48, 0x8B, 0xD9,
        0x48, 0x8B, 0xD6,
        0x48, 0x8B, 0xCF,
        0x41, 0xB8, sizeof(Viewport), 0x00, 0x00, 0x00,
        0xE8,
    };

    enum class Kind { Other, Video, CinematicBars, HealthBars, SuperMeter };

    bool hideCinematicBars = false;
    bool blackBesideVideos = false;
    bool hudAtEdges = false;
    void (*setBackgroundColor)(void* movie, const std::uint32_t* color) = nullptr;
    SafetyHookInline viewportHook;

    bool NameContains(const void* movie, const char* text)
    {
        __try
        {
            auto level = static_cast<const std::uint8_t*>(movie);
            for (const std::size_t offset : namePath)
                level = *reinterpret_cast<const std::uint8_t* const*>(level + offset);
            return std::strstr(reinterpret_cast<const char*>(level), text) != nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    Kind KindOf(const void* movie)
    {
        constexpr std::pair<const char*, Kind> names[] = {
            { "ui_c_moviePlayer", Kind::Video },
            { "ui_i_LetterBox", Kind::CinematicBars },
            { "ui_i_HUD_Health", Kind::HealthBars },
            { "ui_i_HUD_SuperMeter", Kind::SuperMeter },
            { "ui_i_GM_", Kind::SuperMeter },
        };
        for (const auto& [name, kind] : names)
            if (NameContains(movie, name))
                return kind;
        return Kind::Other;
    }

    int TopMargin(const Viewport& view)
    {
        return static_cast<int>(std::lround((view.height - view.width / wideAspect) / 2.0f));
    }

    Viewport Place(Kind kind, const Viewport& view)
    {
        Viewport placed = view;
        const int margin = hudAtEdges ? (std::max)(0, TopMargin(view)) : 0;
        if (kind == Kind::HealthBars)
            placed.top -= margin;
        if (kind == Kind::SuperMeter)
            placed.top += margin;
        if (kind == Kind::CinematicBars && hideCinematicBars)
        {
            placed.left = view.bufferWidth;
            placed.top = view.bufferHeight;
        }
        return placed;
    }

    void OnSetViewport(void* movie, const Viewport* view)
    {
        const Kind kind = KindOf(movie);
        const Viewport placed = Place(kind, *view);
        viewportHook.call<void>(movie, &placed);
        if (kind == Kind::Video && blackBesideVideos)
            setBackgroundColor(movie, &opaqueBlack);
    }

    std::uint8_t* const* FindMovieClass(const std::uint8_t* setViewportFunction)
    {
        std::vector<std::uint8_t* const*> slots;
        for (const Game::Bytes area : Game::constants)
        {
            const auto entries = reinterpret_cast<std::uint8_t* const*>(area.data());
            for (std::size_t i = 0; i + setBackgroundColorAfterSetViewport < area.size() / sizeof(void*); ++i)
                if (entries[i] == setViewportFunction)
                    slots.push_back(&entries[i]);
        }
        if (slots.size() != 1)
        {
            SPDLOG_ERROR("Movie class found {} times.", slots.size());
            return nullptr;
        }
        return slots.front();
    }

    bool Install()
    {
        std::uint8_t* const function = Game::FindOne(setViewport, "Movie viewport");
        if (!function)
            return false;
        std::uint8_t* const* const movieClass = FindMovieClass(function);
        if (!movieClass)
            return false;
        setBackgroundColor = reinterpret_cast<decltype(setBackgroundColor)>(movieClass[setBackgroundColorAfterSetViewport]);
        viewportHook = safetyhook::create_inline(function, OnSetViewport, SafetyHookInline::StartDisabled);
        if (!viewportHook || !viewportHook.enable())
            return false;
        SPDLOG_INFO("Movies at game+0x{:X}: HUD {}, cinematic bars {}, {} beside videos.", Game::Offset(function),
                    hudAtEdges ? "at the edges below 16:9" : "centered", hideCinematicBars ? "hidden" : "shown",
                    blackBesideVideos ? "black" : "scene");
        return true;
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
    const auto isEnabled = [&](const wchar_t* feature) {
        return GetPrivateProfileIntW(L"Features", feature, 1, ini.c_str()) != 0;
    };
    Game::Load();
    bool supported = true;
    const bool fullScreen = isEnabled(L"FullScreen");
    if (fullScreen)
        supported = Apply(keepFullHeight) && Apply(keepFullWidth) && Apply(keepFullScreenRect) && supported;
    Movies::hideCinematicBars = isEnabled(L"HideCinematicBars");
    Movies::blackBesideVideos = isEnabled(L"BlackBesideVideos");
    Movies::hudAtEdges = fullScreen && GetPrivateProfileIntW(L"HUD", L"Layout", 2, ini.c_str()) != 1;
    if (Movies::hideCinematicBars || Movies::blackBesideVideos || Movies::hudAtEdges)
        supported = Movies::Install() && supported;
    if (!supported)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
    return TRUE;
}
