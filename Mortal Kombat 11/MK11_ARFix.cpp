#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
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

    std::vector<std::uint8_t*> FindAll(const Pattern& pattern)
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
        return found;
    }

    std::uint8_t* FindOne(const Pattern& pattern, const char* name)
    {
        const auto found = FindAll(pattern);
        if (found.size() != 1)
        {
            SPDLOG_ERROR("{} found {} times.", name, found.size());
            return nullptr;
        }
        return found.front();
    }

    std::uint8_t* FunctionStart(std::uint8_t* address)
    {
        constexpr std::uint8_t chained = UNW_FLAG_CHAININFO << 3;
        constexpr std::size_t headerSize = 4;
        DWORD64 base = 0;
        auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
        while (entry)
        {
            const auto unwind = reinterpret_cast<std::uint8_t*>(base + entry->UnwindData);
            if (!(unwind[0] & chained))
                return reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress);
            const std::size_t evenCodeCount = (unwind[2] + 1) & ~1;
            entry = reinterpret_cast<RUNTIME_FUNCTION*>(unwind + headerSize + evenCodeCount * sizeof(std::uint16_t));
        }
        return nullptr;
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

namespace AspectFloor
{
    const Game::Pattern storeWideFloor{ 0xC7, 0x41, 0x34, 0x39, 0x8E, 0xE3, 0x3F };
    constexpr std::size_t valueOffset = 3;
    constexpr float narrowestAspect = 0.25f;

    bool Install()
    {
        std::uint8_t* const store = Game::FindOne(storeWideFloor, "Display aspect floor");
        if (!store || !Game::Write(store + valueOffset, &narrowestAspect, sizeof(narrowestAspect)))
            return false;
        SPDLOG_INFO("Display aspect floor at game+0x{:X} set to {}.", Game::Offset(store), narrowestAspect);
        return true;
    }
}

namespace ScreenRect
{
    struct Rect
    {
        float left;
        float top;
        float right;
        float bottom;
    };

    const Game::Pattern rectBody{
        0xC7, 0x02, 0x00, 0x00, 0x00, 0x00,
        0xF3, 0x48, 0x0F, 0x2A, 0xF0,
        0x41, 0x8B, 0xC1,
        0xF3, 0x48, 0x0F, 0x2A, 0xD8,
    };
    const std::uint8_t expectedPrologue[] = { 0x48, 0x83, 0xEC, 0x28 };
    constexpr std::size_t maximumPrologueDistance = 0x40;

    SafetyHookInline hook;

    Rect* OnFit(void* display, Rect* rect, std::uint32_t width, std::uint32_t height)
    {
        Rect* const result = hook.call<Rect*>(display, rect, width, height);
        if (rect->top > 0.0f)
        {
            rect->bottom += rect->top;
            rect->top = 0.0f;
        }
        return result;
    }

    std::uint8_t* FitStart()
    {
        std::uint8_t* const body = Game::FindOne(rectBody, "Screen rectangle fit");
        if (!body)
            return nullptr;
        std::uint8_t* const start = Game::FunctionStart(body);
        if (!start || body - start > static_cast<std::ptrdiff_t>(maximumPrologueDistance) ||
            std::memcmp(start, expectedPrologue, sizeof(expectedPrologue)) != 0)
        {
            SPDLOG_ERROR("Screen rectangle fit has an unexpected start.");
            return nullptr;
        }
        return start;
    }

    bool Install()
    {
        std::uint8_t* const fit = FitStart();
        if (!fit)
            return false;
        hook = safetyhook::create_inline(fit, reinterpret_cast<void*>(OnFit));
        if (!hook)
        {
            SPDLOG_ERROR("Screen rectangle hook failed at game+0x{:X}.", Game::Offset(fit));
            return false;
        }
        SPDLOG_INFO("Screen rectangle hook at game+0x{:X}.", Game::Offset(fit));
        return true;
    }
}

namespace WideScreen
{
    const Game::Pattern wideCheckEnd{
        0xF3, 0x0F, 0x5C, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x33, 0xC0,
        0x0F, 0x2F, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x0F, 0x97, 0xC0,
        0x48, 0x83, 0xC4, 0x38,
        0xC3,
    };
    constexpr std::size_t wideLoadEnd = 8;
    constexpr std::size_t marginLoadEnd = 17;
    constexpr std::size_t resultSet = 20;
    constexpr float wideAspect = 16.0f / 9.0f;

    SafetyHookMid hook;
    float margin = 0.0f;

    void AnyNonWide(SafetyHookContext& context)
    {
        const float difference = context.xmm0.f32[0];
        context.rax = (difference > margin || difference < -margin) ? 1 : 0;
    }

    float RipFloat(std::uint8_t* instructionEnd)
    {
        std::int32_t displacement = 0;
        std::memcpy(&displacement, instructionEnd - sizeof(displacement), sizeof(displacement));
        float value = 0.0f;
        std::memcpy(&value, instructionEnd + displacement, sizeof(value));
        return value;
    }

    bool Install()
    {
        std::uint8_t* const site = Game::FindOne(wideCheckEnd, "Wide screen check");
        if (!site)
            return false;
        margin = RipFloat(site + marginLoadEnd);
        if (std::abs(RipFloat(site + wideLoadEnd) - wideAspect) > 1e-4f || !(margin > 0.0f && margin < 0.1f))
        {
            SPDLOG_ERROR("Wide screen check at game+0x{:X} has unexpected constants.", Game::Offset(site));
            return false;
        }
        hook = safetyhook::create_mid(site + resultSet, AnyNonWide);
        if (!hook)
        {
            SPDLOG_ERROR("Wide screen check hook failed at game+0x{:X}.", Game::Offset(site));
            return false;
        }
        SPDLOG_INFO("Wide screen check hook at game+0x{:X}.", Game::Offset(site + resultSet));
        return true;
    }
}

namespace Settings
{
    bool hudFix = true;

    void Load(const std::filesystem::path& file)
    {
        wchar_t text[16]{};
        GetPrivateProfileStringW(L"HUD", L"HUDFix", L"1", text, static_cast<DWORD>(std::size(text)), file.c_str());
        hudFix = std::wstring_view(text) != L"0" && _wcsicmp(text, L"false") != 0;
        SPDLOG_INFO("HUD fix {}.", hudFix);
    }
}

namespace CenteredHud
{
    const Game::Pattern applyMarginSide{
        0xB8, 0x01, 0x00, 0x00, 0x00,
        0xB9, 0xFF, 0xFF, 0xFF, 0xFF,
        0x85, 0xED,
        0x0F, 0x45, 0xC1,
        0x66, 0x0F, 0x6E, 0xC8,
        0x0F, 0x5B, 0xC9,
        0xF3, 0x0F, 0x59, 0xC1,
        0xF3, 0x0F, 0x2C, 0xF8,
    };
    constexpr std::uint8_t callOpcode = 0xE8;
    constexpr std::size_t callLength = 5;

    SafetyHookMid hook;

    void NoWideMargin(SafetyHookContext& context)
    {
        context.xmm0.f32[0] = 0.0f;
    }

    bool Install()
    {
        if (!Settings::hudFix)
            return true;
        std::uint8_t* const site = Game::FindOne(applyMarginSide, "HUD wide margin");
        if (!site || site[-static_cast<std::ptrdiff_t>(callLength)] != callOpcode)
        {
            SPDLOG_ERROR("HUD wide margin site not found; the meters stay at the screen edges.");
            return false;
        }
        hook = safetyhook::create_mid(site, NoWideMargin);
        if (!hook)
        {
            SPDLOG_ERROR("HUD wide margin hook failed at game+0x{:X}.", Game::Offset(site));
            return false;
        }
        SPDLOG_INFO("HUD wide margin hook at game+0x{:X}.", Game::Offset(site));
        return true;
    }
}
namespace MovieViewport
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
        float aspect;
    };
    static_assert(sizeof(Viewport) == 0x34);

    enum class Edge
    {
        none,
        top,
        bottom,
    };

    const Game::Pattern compareViewport{
        0x40, 0x53, 0x56, 0x57, 0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00,
        0x48, 0x8B, Game::any,
        0x48, 0x8D, 0xB1, Game::any, Game::any, 0x00, 0x00,
        0x48, 0x8B, Game::any,
        0x48, 0x8B, 0xD6,
        0x48, 0x8B, Game::any,
        0x41, 0xB8, 0x34, 0x00, 0x00, 0x00, 0xE8,
    };
    constexpr std::size_t maxNameLength = 96;
    constexpr std::size_t namePath[] = { 0x18, 0x188, 0x80 };
    constexpr std::string_view cardTextureMovie = "ui_s_MainMenuWorld";
    constexpr float wideAspect = 16.0f / 9.0f;

    SafetyHookInline hook;

    void* ReadPointer(void* at)
    {
        __try
        {
            return *static_cast<void**>(at);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    bool CopyText(const char* from, char (&to)[maxNameLength])
    {
        __try
        {
            for (std::size_t i = 0; i + 1 < maxNameLength; ++i)
            {
                to[i] = from[i];
                if (from[i] == '\0')
                    return true;
            }
            return false;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    std::string MovieName(void* movie)
    {
        void* level = movie;
        for (const std::size_t offset : namePath)
            level = level ? ReadPointer(static_cast<std::uint8_t*>(level) + offset) : nullptr;
        char text[maxNameLength]{};
        if (!level || !CopyText(static_cast<const char*>(level), text))
            return {};
        std::string_view name = text;
        if (const auto quote = name.find('"'); quote != std::string_view::npos)
            name.remove_prefix(quote + 1);
        return std::string(name.substr(0, name.find('.')));
    }

    Edge EdgeOf(std::string_view movie)
    {
        if (movie == "ui_i_HUD_Health")
            return Edge::top;
        if (movie == "ui_i_HUD_SuperMeter")
            return Edge::bottom;
        return Edge::none;
    }

    Viewport AtEdge(const Viewport& view, Edge edge)
    {
        Viewport fitted = view;
        const int stageHeight = view.width * 9 / 16;
        if (stageHeight >= view.height)
            return fitted;
        fitted.height = stageHeight;
        if (edge == Edge::bottom)
            fitted.top = view.top + view.height - stageHeight;
        return fitted;
    }

    Viewport FilledAsWide(const Viewport& view)
    {
        Viewport filled = view;
        if (view.width <= 0 || view.height <= 0)
            return filled;
        const float stretch = wideAspect / (static_cast<float>(view.width) / view.height);
        if (stretch <= 1.0f)
            return filled;
        filled.scale = view.scale / stretch;
        filled.aspect = view.aspect * stretch;
        return filled;
    }

    void OnSetViewport(void* movie, const Viewport* view)
    {
        const std::string name = MovieName(movie);
        if (name == cardTextureMovie)
        {
            const Viewport filled = FilledAsWide(*view);
            return hook.call<void>(movie, &filled);
        }
        const Edge edge = Settings::hudFix ? EdgeOf(name) : Edge::none;
        if (edge == Edge::none)
            return hook.call<void>(movie, view);
        const Viewport fitted = AtEdge(*view, edge);
        hook.call<void>(movie, &fitted);
    }

    bool Install()
    {
        std::uint8_t* const function = Game::FindOne(compareViewport, "Scaleform SetViewport");
        if (!function)
            return false;
        hook = safetyhook::create_inline(function, reinterpret_cast<void*>(OnSetViewport));
        if (!hook)
        {
            SPDLOG_ERROR("Scaleform SetViewport hook failed at game+0x{:X}.", Game::Offset(function));
            return false;
        }
        SPDLOG_INFO("Scaleform SetViewport hook at game+0x{:X}.", Game::Offset(function));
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
    Settings::Load(folder / (sFixName + ".ini"));
    std::error_code error;
    const auto executable = ModulePath(nullptr);
    SPDLOG_INFO("{} v{}.{}.{}, {} ({} bytes).", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH,
                executable.filename().string(), std::filesystem::file_size(executable, error));
    Game::Load();
    const bool floor = AspectFloor::Install();
    const bool rect = ScreenRect::Install();
    const bool wide = WideScreen::Install();
    CenteredHud::Install();
    MovieViewport::Install();
    if (!floor || !rect || !wide)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
    return TRUE;
}
