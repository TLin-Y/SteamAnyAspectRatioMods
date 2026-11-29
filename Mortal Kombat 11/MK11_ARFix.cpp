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
    OpenLog(ModulePath(module).parent_path() / (sFixName + ".log"));
    std::error_code error;
    const auto executable = ModulePath(nullptr);
    SPDLOG_INFO("{} v{}.{}.{}, {} ({} bytes).", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH,
                executable.filename().string(), std::filesystem::file_size(executable, error));
    Game::Load();
    const bool floor = AspectFloor::Install();
    const bool rect = ScreenRect::Install();
    const bool wide = WideScreen::Install();
    if (!floor || !rect || !wide)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
    return TRUE;
}
