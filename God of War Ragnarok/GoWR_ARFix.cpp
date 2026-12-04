#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <optional>
#include <span>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

namespace Config
{
    constexpr float minimumMultiplier = 0.5f;
    constexpr float maximumMultiplier = 2.0f;

    float fovMultiplier = 1.0f;

    void Load(const std::filesystem::path& ini)
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"FOV", L"Multiplier", L"1.0", text, static_cast<DWORD>(std::size(text)), ini.c_str());
        const float value = std::wcstof(text, nullptr);
        if (value >= minimumMultiplier && value <= maximumMultiplier)
            fovMultiplier = value;
        else
            SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minimumMultiplier, maximumMultiplier);
        SPDLOG_INFO("FOV Multiplier {:.3f}.", fovMultiplier);
    }
}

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
        code.clear();
        constants.clear();
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
        {
            const Bytes bytes{ base + section.VirtualAddress, section.Misc.VirtualSize };
            if (section.Characteristics & IMAGE_SCN_MEM_EXECUTE)
                code.push_back(bytes);
            else if (!(section.Characteristics & IMAGE_SCN_MEM_WRITE))
                constants.push_back(bytes);
        }
    }

    bool Contains(Bytes area, const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= area.data() && byte + size <= area.data() + area.size();
    }

    std::vector<std::uint8_t*> FindAll(const Pattern& pattern)
    {
        const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == any || wanted == actual; };
        std::vector<std::uint8_t*> found;
        for (const Bytes area : code)
            for (auto match = area.begin();
                 (match = std::search(match, area.end(), pattern.begin(), pattern.end(), isSame)) != area.end(); ++match)
                found.push_back(&*match);
        return found;
    }

    std::uint8_t* RipTarget(std::uint8_t* instructionEnd)
    {
        std::int32_t displacement;
        std::memcpy(&displacement, instructionEnd - sizeof(displacement), sizeof(displacement));
        return instructionEnd + displacement;
    }

    std::optional<float> RipFloat(std::uint8_t* instructionEnd)
    {
        const auto target = RipTarget(instructionEnd);
        if (!Contains(image, target, sizeof(float)))
            return std::nullopt;
        float value;
        std::memcpy(&value, target, sizeof(value));
        return value;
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
}

namespace AspectFit
{
    constexpr float presets[] = { 16.0f / 9.0f, 1.6f, 17.0f / 9.0f, 21.0f / 9.0f, 43.0f / 18.0f, 32.0f / 9.0f };
    constexpr std::size_t leaLength = 7;
    constexpr std::uint8_t leaOpcode = 0x8D, ripModrmMask = 0xC7, ripModrm = 0x05;
    constexpr std::uint8_t movapsOpcode[] = { 0x0F, 0x28 };
    constexpr std::uint8_t registerMode = 0xC0, regMask = 0x38, rexMask = 0xF1, rexB = 0x41;

    SafetyHookInline nearestPreset;

    float KeepScreenAspect(float aspect, void* ratioWidth, void* ratioHeight)
    {
        const float preset = nearestPreset.call<float>(aspect, ratioWidth, ratioHeight);
        return aspect > 0.0f && std::isfinite(aspect) ? aspect : preset;
    }

    std::vector<const std::uint8_t*> FindPresetTables()
    {
        const auto table = reinterpret_cast<const std::uint8_t*>(presets);
        std::vector<const std::uint8_t*> found;
        for (const Game::Bytes area : Game::constants)
            for (auto match = area.begin();
                 (match = std::search(match, area.end(), table, table + sizeof(presets))) != area.end(); ++match)
                found.push_back(&*match);
        return found;
    }

    bool IsRexW(std::uint8_t prefix)
    {
        return prefix == 0x48 || prefix == 0x4C;
    }

    std::vector<std::uint8_t*> FunctionsReading(const std::uint8_t* table)
    {
        std::vector<std::uint8_t*> functions;
        for (const Game::Bytes area : Game::code)
            for (std::size_t i = 0; i + leaLength <= area.size(); ++i)
            {
                std::uint8_t* const lea = area.data() + i;
                if (!IsRexW(lea[0]) || lea[1] != leaOpcode || (lea[2] & ripModrmMask) != ripModrm)
                    continue;
                const auto target = Game::RipTarget(lea + leaLength);
                if (target < table || target >= table + sizeof(presets))
                    continue;
                if (std::uint8_t* const start = Game::FunctionStart(lea))
                    functions.push_back(start);
            }
        std::ranges::sort(functions);
        const auto duplicates = std::ranges::unique(functions);
        functions.erase(duplicates.begin(), duplicates.end());
        return functions;
    }

    bool CopiesAspectArgument(const std::uint8_t* function)
    {
        constexpr std::size_t prologueLength = 0x40;
        const std::span prologue{ function, prologueLength };
        for (auto at = prologue.begin();
             (at = std::search(at, prologue.end(), std::begin(movapsOpcode), std::end(movapsOpcode))) != prologue.end(); ++at)
        {
            const std::uint8_t modrm = at[std::size(movapsOpcode)];
            const bool sourceIsExtended = at != prologue.begin() && (at[-1] & rexMask) == rexB;
            if ((modrm & ripModrmMask) == registerMode && (modrm & regMask) != 0 && !sourceIsExtended)
                return true;
        }
        return false;
    }

    bool Install()
    {
        const auto tables = FindPresetTables();
        if (tables.size() != 1)
        {
            SPDLOG_ERROR("Aspect preset table found {} times.", tables.size());
            return false;
        }
        const auto functions = FunctionsReading(tables.front());
        if (functions.size() != 1 || !CopiesAspectArgument(functions.front()))
        {
            SPDLOG_ERROR("Nearest aspect preset function found {} times.", functions.size());
            return false;
        }
        nearestPreset = safetyhook::create_inline(functions.front(), KeepScreenAspect);
        if (!nearestPreset)
        {
            SPDLOG_ERROR("Aspect hook failed at game+0x{:X}.", Game::Offset(functions.front()));
            return false;
        }
        SPDLOG_INFO("Aspect hook at game+0x{:X}.", Game::Offset(functions.front()));
        return true;
    }
}

namespace Fov
{
    struct Fields
    {
        std::int32_t overrideFov;
        std::int32_t cameraFov;

        bool operator==(const Fields&) const = default;
    };

    constexpr int expectedWriters = 2;
    constexpr std::size_t piEnd = 12, degreesEnd = 20;
    constexpr std::size_t clearFlagLength = 7;
    constexpr std::uint8_t clearFlag = 0xC6;
    constexpr std::uint8_t storeFloat[] = { 0xF3, 0x0F, 0x11 };
    constexpr float maximumDegrees = 160.0f;

    const Game::Pattern toViewDegrees{
        0xF3, 0x0F, 0x58, 0xC0,
        0xF3, 0x0F, 0x5E, 0x05, Game::any, Game::any, Game::any, Game::any,
        0xF3, 0x0F, 0x59, 0x05, Game::any, Game::any, Game::any, Game::any,
        0x75, Game::any,
        0x0F, 0xB6, Game::any, Game::any,
        0xC0, Game::any, Game::any,
        0xA8, Game::any,
        0x74, Game::any,
        0x48, 0x8B, Game::any, 0x80, 0x01, 0x00, 0x00,
        0xF3, 0x0F, 0x11,
    };

    SafetyHookInline getFov;

    float Widen(float degrees)
    {
        constexpr float toRadians = std::numbers::pi_v<float> / 180.0f;
        if (!(degrees > 0.0f && degrees < maximumDegrees))
            return degrees;
        const float halfTangent = std::tan(degrees * 0.5f * toRadians) * Config::fovMultiplier;
        return (std::min)(2.0f * std::atan(halfTangent) / toRadians, maximumDegrees);
    }

    float GetWidenedFov(void* camera)
    {
        return Widen(getFov.call<float>(camera));
    }

    bool ConvertsRadiansToDegrees(std::uint8_t* site)
    {
        const auto pi = Game::RipFloat(site + piEnd);
        const auto degrees = Game::RipFloat(site + degreesEnd);
        return pi && degrees && std::abs(*pi - std::numbers::pi_v<float>) < 1e-5f && *degrees == 180.0f;
    }

    std::int32_t ReadInt(const std::uint8_t* address)
    {
        std::int32_t value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    }

    std::optional<Fields> FieldsWrittenAt(std::uint8_t* site)
    {
        const std::uint8_t* const overrideStore = site + toViewDegrees.size();
        const std::uint8_t* const flag = overrideStore + 1 + sizeof(std::int32_t);
        const std::uint8_t* const cameraStore = flag + clearFlagLength;
        if (*flag != clearFlag || !std::equal(std::begin(storeFloat), std::end(storeFloat), cameraStore))
            return std::nullopt;
        return Fields{ ReadInt(overrideStore + 1), ReadInt(cameraStore + std::size(storeFloat) + 1) };
    }

    std::optional<Fields> FindFields()
    {
        auto sites = Game::FindAll(toViewDegrees);
        std::erase_if(sites, [](std::uint8_t* site) { return !ConvertsRadiansToDegrees(site); });
        if (sites.size() != expectedWriters)
            return std::nullopt;
        const auto first = FieldsWrittenAt(sites.front());
        const auto second = FieldsWrittenAt(sites.back());
        return first && first == second ? first : std::nullopt;
    }

    void AppendInt(Game::Pattern& pattern, std::int32_t value)
    {
        for (std::size_t i = 0; i < sizeof(value); ++i)
            pattern.push_back((static_cast<std::uint32_t>(value) >> (8 * i)) & 0xFF);
    }

    Game::Pattern Getter(const Fields& fields)
    {
        Game::Pattern pattern{
            0x80, 0xB9, Game::any, Game::any, Game::any, Game::any, 0x00,
            0x75, Game::any,
            0x0F, 0xB6, 0x41, Game::any,
            0xC0, 0xE8, Game::any,
            0xA8, Game::any,
            0x75, Game::any,
            0xF3, 0x0F, 0x10, 0x81,
        };
        AppendInt(pattern, fields.cameraFov);
        pattern.insert(pattern.end(), { 0xC3, 0x48, 0x8B, 0x81, 0x80, 0x01, 0x00, 0x00, 0xF3, 0x0F, 0x10, 0x80 });
        AppendInt(pattern, fields.overrideFov);
        pattern.push_back(0xC3);
        return pattern;
    }

    bool Install()
    {
        if (Config::fovMultiplier == 1.0f)
            return true;
        const auto fields = FindFields();
        const auto getters = fields ? Game::FindAll(Getter(*fields)) : std::vector<std::uint8_t*>{};
        if (getters.size() != 1)
        {
            SPDLOG_ERROR("Camera FOV getter found {} times.", getters.size());
            return false;
        }
        getFov = safetyhook::create_inline(getters.front(), GetWidenedFov);
        if (!getFov)
        {
            SPDLOG_ERROR("Camera FOV hook failed at game+0x{:X}.", Game::Offset(getters.front()));
            return false;
        }
        SPDLOG_INFO("Camera FOV hook at game+0x{:X}.", Game::Offset(getters.front()));
        return true;
    }
}

std::filesystem::path ModulePath(HMODULE module)
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    return path;
}

bool CodeIsReady()
{
    Game::Load();
    const auto tables = AspectFit::FindPresetTables();
    return tables.size() == 1 && AspectFit::FunctionsReading(tables.front()).size() == 1;
}

void Install()
{
    const bool aspect = AspectFit::Install();
    const bool fov = Fov::Install();
    if (!aspect || !fov)
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
}

DWORD WINAPI InstallWhenCodeIsReady(void*)
{
    constexpr int attempts = 100;
    constexpr DWORD retryDelayMs = 100;
    for (int attempt = 0; attempt < attempts && !CodeIsReady(); ++attempt)
        Sleep(retryDelayMs);
    Install();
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
    const auto executable = ModulePath(nullptr);
    if (_wcsicmp(executable.filename().c_str(), L"GoWR.exe") != 0)
        return TRUE;
    const auto folder = ModulePath(module).parent_path();
    OpenLog(folder / (sFixName + ".log"));
    std::error_code error;
    SPDLOG_INFO("{} v{}.{}.{}, {} ({} bytes).", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH,
                executable.filename().string(), std::filesystem::file_size(executable, error));
    Config::Load(folder / (sFixName + ".ini"));
    if (CodeIsReady())
        Install();
    else if (const HANDLE thread = CreateThread(nullptr, 0, InstallWhenCodeIsReady, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
