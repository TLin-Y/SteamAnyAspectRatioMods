#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

constexpr wchar_t gameExecutable[] = L"VFREVO.exe";

struct Size
{
    int width = 0;
    int height = 0;

    bool operator==(const Size&) const = default;
    bool IsValid() const { return width > 0 && height > 0; }
};

template <typename Value>
Value& Field(void* object, std::size_t offset)
{
    return *reinterpret_cast<Value*>(static_cast<std::uint8_t*>(object) + offset);
}

Size Desktop()
{
    return { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
}

namespace Settings
{
    constexpr int maxDimension = 16384;
    constexpr int useGameSize = 1;

    Size resolution;
    bool topHud = false;

    void Load(const std::filesystem::path& ini)
    {
        SPDLOG_INFO("{} {}.{}.{}", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        resolution = { static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, ini.c_str())),
                       static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, ini.c_str())) };
        if (resolution.width == useGameSize)
            resolution = {};
        else if (!resolution.IsValid() || resolution.width > maxDimension || resolution.height > maxDimension)
            resolution = Desktop();
        topHud = GetPrivateProfileIntW(L"HUD", L"Top", 0, ini.c_str()) != 0;
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), HUD at top {}.", resolution.width, resolution.height, topHud);
    }
}

namespace Game
{
    using Bytes = std::span<std::uint8_t>;

    Bytes image;
    std::vector<Bytes> code;
    std::vector<Bytes> data;

    struct Pattern
    {
        static constexpr int anyByte = -1;

        std::vector<int> bytes;

        Pattern(const char* text)
        {
            constexpr int hexadecimal = 16;
            std::istringstream words(text);
            for (std::string word; words >> word;)
                bytes.push_back(word == "?" ? anyByte : std::stoi(word, nullptr, hexadecimal));
        }

        Pattern(const void* value, std::size_t size)
        {
            const auto first = static_cast<const std::uint8_t*>(value);
            bytes.assign(first, first + size);
        }

        std::vector<std::uint8_t*> FindAll(Bytes area) const
        {
            const auto isSame = [](std::uint8_t actual, int wanted) { return wanted == anyByte || wanted == actual; };
            std::vector<std::uint8_t*> found;
            for (auto from = area.begin();; ++from)
            {
                from = std::search(from, area.end(), bytes.begin(), bytes.end(), isSame);
                if (from == area.end())
                    return found;
                found.push_back(&*from);
            }
        }

        std::vector<std::uint8_t*> FindAll(const std::vector<Bytes>& areas) const
        {
            std::vector<std::uint8_t*> found;
            for (const Bytes area : areas)
                std::ranges::copy(FindAll(area), std::back_inserter(found));
            return found;
        }

        bool Matches(const std::uint8_t* at) const
        {
            for (std::size_t index = 0; index < bytes.size(); ++index)
                if (bytes[index] != anyByte && bytes[index] != at[index])
                    return false;
            return true;
        }
    };

    void Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        image = { base, nt->OptionalHeader.SizeOfImage };
        for (const auto& section : std::span(IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections))
        {
            const bool isCode = (section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
            (isCode ? code : data).push_back({ base + section.VirtualAddress, section.Misc.VirtualSize });
        }
    }

    std::size_t Offset(const void* address)
    {
        return static_cast<const std::uint8_t*>(address) - image.data();
    }

    bool InImage(const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= image.data() && byte + size <= image.data() + image.size();
    }

    std::uint8_t* RipRelativeTarget(std::uint8_t* displacement, std::size_t instructionTail = 0)
    {
        return displacement + sizeof(std::int32_t) + instructionTail + Field<std::int32_t>(displacement, 0);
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

    bool HoldsFloat(std::uint8_t* address, float value)
    {
        return InImage(address, sizeof(float)) && std::abs(Field<float>(address, 0) - value) < 1e-5f;
    }

    std::vector<std::uint8_t*> TextAddresses(std::string_view text)
    {
        std::string withEnd(text);
        withEnd.push_back('\0');
        return Pattern(withEnd.data(), withEnd.size()).FindAll(data);
    }

    void Write(std::uint8_t* address, std::span<const std::uint8_t> bytes)
    {
        DWORD old = 0;
        VirtualProtect(address, bytes.size(), PAGE_EXECUTE_READWRITE, &old);
        std::memcpy(address, bytes.data(), bytes.size());
        VirtualProtect(address, bytes.size(), old, &old);
    }

    bool MakeJumpAlways(std::uint8_t* branch)
    {
        constexpr std::uint8_t jbeShort = 0x76, jmpShort = 0xEB, jmpNear = 0xE9, nop = 0x90;
        if (branch[0] == jbeShort)
        {
            Write(branch, std::array{ jmpShort });
            return true;
        }
        if (branch[0] == 0x0F && branch[1] == 0x86)
        {
            const std::int32_t displacement = Field<std::int32_t>(branch, 2) + 1;
            std::array<std::uint8_t, 6> jump{ jmpNear, 0, 0, 0, 0, nop };
            std::memcpy(jump.data() + 1, &displacement, sizeof(displacement));
            Write(branch, jump);
            return true;
        }
        return false;
    }
}

namespace Frames
{
    constexpr std::size_t wideCompare = 4;
    constexpr std::size_t wideBranch = 8;
    constexpr std::size_t narrowLoad = 24;
    constexpr std::size_t narrowBranch = 32;

    std::uint8_t* site = nullptr;

    bool Install()
    {
        const Game::Pattern choice("C5 F8 2F 15 ? ? ? ? 76 ? E8 ? ? ? ? E9 ? ? ? ? C5 FA 10 05 ? ? ? ? C5 F8 2F C2");
        std::vector<std::uint8_t*> found;
        for (std::uint8_t* const at : choice.FindAll(Game::code))
            if (Game::HoldsFloat(Game::RipRelativeTarget(at + wideCompare), 21.0f / 9.0f) &&
                Game::HoldsFloat(Game::RipRelativeTarget(at + narrowLoad), 16.0f / 9.0f))
                found.push_back(at);
        if (found.size() != 1)
        {
            SPDLOG_ERROR("Side frames: {} candidate(s).", found.size());
            return false;
        }
        if (!Game::MakeJumpAlways(found.front() + wideBranch) || !Game::MakeJumpAlways(found.front() + narrowBranch))
        {
            SPDLOG_ERROR("Side frames: unexpected branch at +{:#x}.", Game::Offset(found.front()));
            return false;
        }
        site = found.front();
        SPDLOG_INFO("Side frames and letterbox off at +{:#x}.", Game::Offset(site));
        return true;
    }
}

namespace Hud
{
    int* uiWidth = nullptr;
    int* uiHeight = nullptr;
    int gameHeight = 0;
    int appliedHeight = 0;
    bool battleView = false;
    bool battleSeen = false;
    SafetyHookMid chooserHook, battleViewHook;

    void OnChooseFrames(SafetyHookContext&)
    {
        if (*uiHeight != appliedHeight)
            gameHeight = *uiHeight;
        battleView = battleSeen;
        battleSeen = false;
        const int heightAt16By9 = *uiWidth * 9 / 16;
        appliedHeight = battleView && gameHeight > heightAt16By9 ? heightAt16By9 : gameHeight;
        *uiHeight = appliedHeight;
    }

    void OnBattleView(SafetyHookContext&)
    {
        battleSeen = true;
    }

    bool FindUiSize()
    {
        const Game::Pattern loadSize(
            "8B 0D ? ? ? ? C5 D8 57 E4 C4 E1 DA 2A E1 8B 0D ? ? ? ? C5 E0 57 DB C4 E1 E2 2A D9");
        constexpr std::size_t heightLoad = 15;
        const auto found = loadSize.FindAll(Game::code);
        for (std::uint8_t* const at : found)
        {
            const auto width = reinterpret_cast<int*>(Game::RipRelativeTarget(at + 2));
            const auto height = reinterpret_cast<int*>(Game::RipRelativeTarget(at + heightLoad + 2));
            if (!uiWidth)
                std::tie(uiWidth, uiHeight) = std::pair(width, height);
            if (width != uiWidth || height != uiHeight)
            {
                SPDLOG_ERROR("HUD: UI size loads disagree at +{:#x}.", Game::Offset(at));
                return false;
            }
        }
        if (!uiWidth || uiHeight + 1 != uiWidth)
        {
            SPDLOG_ERROR("HUD: UI size not found ({} loads).", found.size());
            return false;
        }
        return true;
    }

    bool Install()
    {
        if (!Settings::topHud)
            return true;
        std::uint8_t* const chooser = Frames::site ? Game::FunctionStart(Frames::site) : nullptr;
        if (!chooser || !FindUiSize())
            return false;
        chooserHook = safetyhook::create_mid(chooser, &OnChooseFrames);
        battleViewHook = safetyhook::create_mid(Frames::site, &OnBattleView);
        if (!chooserHook || !battleViewHook)
        {
            SPDLOG_ERROR("HUD: hook failed.");
            return false;
        }
        SPDLOG_INFO("HUD at top (UI size +{:#x}, frames +{:#x}).", Game::Offset(uiHeight), Game::Offset(chooser));
        return true;
    }
}

namespace Resolution
{
    enum WindowMode : int
    {
        windowed = 1,
        borderless = 2,
    };

    Size Wanted()
    {
        const Size desktop = Desktop();
        Size wanted = Settings::resolution;
        if (desktop.IsValid() && (wanted.width > desktop.width || wanted.height > desktop.height))
        {
            const float scale = (std::min)(static_cast<float>(desktop.width) / wanted.width,
                                           static_cast<float>(desktop.height) / wanted.height);
            wanted = { static_cast<int>(wanted.width * scale), static_cast<int>(wanted.height * scale) };
        }
        return wanted;
    }

    WindowMode Mode()
    {
        return Wanted() == Desktop() ? borderless : windowed;
    }

    std::uint8_t* SettingStore(std::string_view key)
    {
        const Game::Pattern loadKey("4C 8B 05 ? ? ? ?");
        const Game::Pattern callThenStore("E8 ? ? ? ? 89 83 ? ? ? ?");
        constexpr std::size_t storeOffset = 5;
        constexpr std::size_t searchLength = 0x20;
        const auto texts = Game::TextAddresses(key);
        std::vector<std::uint8_t*> stores;
        for (std::uint8_t* const load : loadKey.FindAll(Game::code))
        {
            std::uint8_t* const slot = Game::RipRelativeTarget(load + 3);
            if (!Game::InImage(slot, sizeof(void*)) || std::ranges::find(texts, Field<std::uint8_t*>(slot, 0)) == texts.end())
                continue;
            for (std::size_t offset = 7; offset < searchLength; ++offset)
                if (callThenStore.Matches(load + offset))
                {
                    stores.push_back(load + offset + storeOffset);
                    break;
                }
        }
        return stores.size() == 1 ? stores.front() : nullptr;
    }

    std::uint32_t FieldOf(const std::uint8_t* store)
    {
        return Field<std::uint32_t>(const_cast<std::uint8_t*>(store), 2);
    }

    std::uint8_t* SingleSetter(std::uint32_t field)
    {
        std::uint8_t bytes[] = { 0x89, 0x91, 0, 0, 0, 0, 0x48, 0x8B, 0x49, 0x10 };
        std::memcpy(bytes + 2, &field, sizeof(field));
        const auto found = Game::Pattern(bytes, sizeof(bytes)).FindAll(Game::code);
        return found.size() == 1 ? Game::FunctionStart(found.front()) : nullptr;
    }

    std::uint8_t* SizeSetter(std::uint32_t widthField, std::uint32_t heightField)
    {
        std::uint8_t bytes[] = { 0x89, 0x91, 0, 0, 0, 0, 0x44, 0x89, 0x81, 0, 0, 0, 0 };
        std::memcpy(bytes + 2, &widthField, sizeof(widthField));
        std::memcpy(bytes + 9, &heightField, sizeof(heightField));
        const auto found = Game::Pattern(bytes, sizeof(bytes)).FindAll(Game::code);
        return found.size() == 1 ? Game::FunctionStart(found.front()) : nullptr;
    }

    SafetyHookInline readIntegerHook, sizeSetterHook, modeSetterHook, windowWidthSetterHook, windowHeightSetterHook;

    int OnReadInteger(void* file, const char* section, const char* key, int fallback)
    {
        const int value = readIntegerHook.call<int>(file, section, key, fallback);
        if (!key)
            return value;
        const std::string_view name(key);
        if (name == "resolution_x" || name == "window_width")
            return Wanted().width;
        if (name == "resolution_y" || name == "window_height")
            return Wanted().height;
        if (name == "window_mode")
            return Mode();
        return value;
    }

    void OnSetSize(void* settings, int, int)
    {
        const Size wanted = Wanted();
        sizeSetterHook.call<void>(settings, wanted.width, wanted.height);
    }

    void OnSetMode(void* settings, int)
    {
        modeSetterHook.call<void>(settings, static_cast<int>(Mode()));
    }

    void OnSetWindowWidth(void* settings, int)
    {
        windowWidthSetterHook.call<void>(settings, Wanted().width);
    }

    void OnSetWindowHeight(void* settings, int)
    {
        windowHeightSetterHook.call<void>(settings, Wanted().height);
    }

    bool Install()
    {
        if (!Settings::resolution.IsValid())
            return true;
        std::uint8_t* const width = SettingStore("resolution_x");
        std::uint8_t* const height = SettingStore("resolution_y");
        std::uint8_t* const mode = SettingStore("window_mode");
        std::uint8_t* const windowWidth = SettingStore("window_width");
        std::uint8_t* const windowHeight = SettingStore("window_height");
        if (!width || !height || !mode || !windowWidth || !windowHeight)
        {
            SPDLOG_ERROR("Resolution: setting stores not found ({} {} {} {} {}).", !!width, !!height, !!mode,
                         !!windowWidth, !!windowHeight);
            return false;
        }
        std::uint8_t* const sizeSetter = SizeSetter(FieldOf(width), FieldOf(height));
        std::uint8_t* const modeSetter = SingleSetter(FieldOf(mode));
        std::uint8_t* const windowWidthSetter = SingleSetter(FieldOf(windowWidth));
        std::uint8_t* const windowHeightSetter = SingleSetter(FieldOf(windowHeight));
        if (!sizeSetter || !modeSetter || !windowWidthSetter || !windowHeightSetter)
        {
            SPDLOG_ERROR("Resolution: setters not found ({} {} {} {}).", !!sizeSetter, !!modeSetter,
                         !!windowWidthSetter, !!windowHeightSetter);
            return false;
        }

        constexpr std::size_t callDisplacement = 4;
        std::uint8_t* const readInteger = Game::RipRelativeTarget(width - callDisplacement);
        if (Game::RipRelativeTarget(height - callDisplacement) != readInteger ||
            Game::RipRelativeTarget(mode - callDisplacement) != readInteger)
        {
            SPDLOG_ERROR("Resolution: setting reader not found.");
            return false;
        }
        readIntegerHook = safetyhook::create_inline(readInteger, &OnReadInteger);
        sizeSetterHook = safetyhook::create_inline(sizeSetter, &OnSetSize);
        modeSetterHook = safetyhook::create_inline(modeSetter, &OnSetMode);
        windowWidthSetterHook = safetyhook::create_inline(windowWidthSetter, &OnSetWindowWidth);
        windowHeightSetterHook = safetyhook::create_inline(windowHeightSetter, &OnSetWindowHeight);

        if (!readIntegerHook || !sizeSetterHook ||
            !modeSetterHook || !windowWidthSetterHook || !windowHeightSetterHook)
        {
            SPDLOG_ERROR("Resolution: hook failed.");
            return false;
        }
        SPDLOG_INFO("Resolution {}x{} window mode {} (setters +{:#x} +{:#x}).", Wanted().width, Wanted().height,
                    static_cast<int>(Mode()), Game::Offset(sizeSetter), Game::Offset(modeSetter));
        return true;
    }
}

void Setup()
{
    Game::Load();
    const bool framesOff = Frames::Install();
    const bool resolutionHooked = Resolution::Install();
    const bool hudHooked = Hud::Install();
    if (!framesOff || !resolutionHooked || !hudHooked)
    {
        SPDLOG_ERROR("Unsupported game version (frames {}, resolution {}, HUD {}).", framesOff, resolutionHooked,
                     hudHooked);
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
    }
}

bool IsGameProcess()
{
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return _wcsicmp(std::filesystem::path(path).filename().c_str(), gameExecutable) == 0;
}

}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(module);
    if (!IsGameProcess())
        return TRUE;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    const auto folder = std::filesystem::path(path).parent_path();
    try
    {
        spdlog::set_default_logger(spdlog::basic_logger_mt(sFixName, (folder / (sFixName + ".log")).string(), true));
        spdlog::flush_on(spdlog::level::info);
    }
    catch (const spdlog::spdlog_ex& error)
    {
        OutputDebugStringA(error.what());
    }
    Settings::Load(folder / (sFixName + ".ini"));
    Setup();
    return TRUE;
}
