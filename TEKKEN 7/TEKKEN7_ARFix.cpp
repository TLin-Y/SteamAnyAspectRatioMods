#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <initializer_list>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{

constexpr float originalAspect = 16.0f / 9.0f;
constexpr wchar_t gameExecutable[] = L"TekkenGame-Win64-Shipping.exe";

struct Size
{
    int width = 0;
    int height = 0;

    bool operator==(const Size&) const = default;
    bool IsValid() const { return width > 0 && height > 0; }
    float Aspect() const { return static_cast<float>(width) / static_cast<float>(height); }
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
    constexpr float minMultiplier = 0.5f;
    constexpr float maxMultiplier = 2.0f;
    constexpr int maxDimension = 16384;
    constexpr ULONGLONG reloadIntervalMilliseconds = 1000;

    std::filesystem::path file;
    std::atomic<float> fovMultiplier = 1.0f;
    Size customResolution;
    FILETIME loadedWriteTime{};

    float ReadMultiplier()
    {
        wchar_t text[32]{};
        GetPrivateProfileStringW(L"FOV", L"Multiplier", L"1.0", text, static_cast<DWORD>(std::size(text)), file.c_str());
        const float multiplier = std::wcstof(text, nullptr);
        if (multiplier >= minMultiplier && multiplier <= maxMultiplier)
            return multiplier;
        SPDLOG_WARN("FOV Multiplier must be {}-{}; using 1.0.", minMultiplier, maxMultiplier);
        return 1.0f;
    }

    Size ReadResolution()
    {
        constexpr int useGameSize = 1;
        const Size size{ static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Width", 0, file.c_str())),
                         static_cast<int>(GetPrivateProfileIntW(L"Resolution", L"Height", 0, file.c_str())) };
        if (size.width == useGameSize)
            return {};
        if (!size.IsValid() || size.width > maxDimension || size.height > maxDimension)
            return Desktop();
        return size;
    }

    FILETIME WriteTime()
    {
        WIN32_FILE_ATTRIBUTE_DATA attributes{};
        if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attributes))
            return {};
        return attributes.ftLastWriteTime;
    }

    void Read()
    {
        fovMultiplier = ReadMultiplier();
        customResolution = ReadResolution();
        SPDLOG_INFO("Resolution {}x{} (0x0 = in-game), FOV multiplier {:.2f}.", customResolution.width,
                    customResolution.height, fovMultiplier.load());
    }

    void Load(const std::filesystem::path& ini)
    {
        file = ini;
        loadedWriteTime = WriteTime();
        SPDLOG_INFO("{} {}.{}.{}", sFixName, VERSION_MAJOR, VERSION_MINOR, VERSION_PATCH);
        Read();
    }

    bool ReloadWhenChanged()
    {
        static ULONGLONG nextCheck = 0;
        if (GetTickCount64() < nextCheck)
            return false;
        nextCheck = GetTickCount64() + reloadIntervalMilliseconds;
        const FILETIME time = WriteTime();
        if (CompareFileTime(&time, &loadedWriteTime) == 0)
            return false;
        loadedWriteTime = time;
        Read();
        return true;
    }
}

namespace Game
{
    using Bytes = std::span<std::uint8_t>;

    Bytes image;
    Bytes code;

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

        Pattern(std::initializer_list<int> values) : bytes(values) {}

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

        bool IsIn(Bytes area) const { return !FindAll(area).empty(); }
    };

    bool Load()
    {
        const auto base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const IMAGE_SECTION_HEADER& text = *IMAGE_FIRST_SECTION(nt);
        image = { base, nt->OptionalHeader.SizeOfImage };
        code = { base + text.VirtualAddress, text.Misc.VirtualSize };
        return (text.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
    }

    std::size_t Offset(const void* address)
    {
        return static_cast<const std::uint8_t*>(address) - image.data();
    }

    bool Contains(Bytes area, const void* address, std::size_t size)
    {
        const auto byte = static_cast<const std::uint8_t*>(address);
        return byte >= area.data() && byte + size <= area.data() + area.size();
    }

    std::uint8_t* RipRelativeTarget(std::uint8_t* displacement)
    {
        return displacement + sizeof(std::int32_t) + Field<std::int32_t>(displacement, 0);
    }

    Bytes FunctionAt(std::uint8_t* address)
    {
        DWORD64 base = 0;
        const auto entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &base, nullptr);
        if (!entry)
            return {};
        const auto start = reinterpret_cast<std::uint8_t*>(base + entry->BeginAddress);
        return { start, static_cast<std::size_t>(entry->EndAddress - entry->BeginAddress) };
    }

    std::vector<std::uint8_t*> TextLoads(std::wstring_view text)
    {
        const Pattern loadText("48 8D 15 ? ? ? ?");
        const std::size_t textBytes = (text.size() + 1) * sizeof(wchar_t);
        std::vector<std::uint8_t*> loads;
        for (std::uint8_t* const load : loadText.FindAll(code))
        {
            const auto target = reinterpret_cast<const wchar_t*>(RipRelativeTarget(load + 3));
            if (Contains(image, target, textBytes) && std::wstring_view(target, text.size()) == text &&
                target[text.size()] == L'\0')
                loads.push_back(load);
        }
        return loads;
    }

    template <typename Replacement>
    bool Hook(SafetyHookInline& hook, std::uint8_t* function, Replacement replacement)
    {
        if (function)
            hook = safetyhook::create_inline(function, replacement, SafetyHookInline::StartDisabled);
        return hook && hook.enable();
    }
}

namespace Resolution
{
    enum WindowMode : int
    {
        windowedFullscreen = 1,
        windowed = 2,
    };

    constexpr ULONGLONG checkIntervalMilliseconds = 2000;
    constexpr int maxFailedAttempts = 10;

    SafetyHookInline requestHook;
    Size screen;

    Size Wanted()
    {
        const Size desktop = Desktop();
        Size wanted = Settings::customResolution;
        if (desktop.IsValid() && (wanted.width > desktop.width || wanted.height > desktop.height))
        {
            const float scale = (std::min)(static_cast<float>(desktop.width) / wanted.width,
                                           static_cast<float>(desktop.height) / wanted.height);
            wanted = { static_cast<int>(wanted.width * scale), static_cast<int>(wanted.height * scale) };
        }
        return wanted;
    }

    Size Current()
    {
        if (Settings::customResolution.IsValid())
            return Wanted();
        return screen.IsValid() ? screen : Desktop();
    }

    WindowMode ModeFor(Size size)
    {
        return size == Desktop() ? windowedFullscreen : windowed;
    }

    void Request(Size size)
    {
        SPDLOG_INFO("Resolution {}x{} -> {}x{}.", screen.width, screen.height, size.width, size.height);
        requestHook.call<void>(size.width, size.height, static_cast<int>(ModeFor(size)));
    }

    void Keep(Size viewport, bool settingsChanged)
    {
        static ULONGLONG nextCheck = 0;
        static int failedAttempts = 0;
        screen = viewport;
        if (settingsChanged)
        {
            nextCheck = 0;
            failedAttempts = 0;
        }
        if (!Settings::customResolution.IsValid() || GetTickCount64() < nextCheck)
            return;
        nextCheck = GetTickCount64() + checkIntervalMilliseconds;
        const Size wanted = Wanted();
        if (screen == wanted)
            failedAttempts = 0;
        else if (failedAttempts++ < maxFailedAttempts)
            Request(wanted);
    }

    void OnRequestChange(int width, int height, int mode)
    {
        if (Settings::customResolution.IsValid())
        {
            const Size wanted = Wanted();
            SPDLOG_INFO("Game asked for {}x{} mode {}; using {}x{}.", width, height, mode, wanted.width, wanted.height);
            width = wanted.width;
            height = wanted.height;
            mode = ModeFor(wanted);
        }
        requestHook.call<void>(width, height, mode);
    }

    std::uint8_t* FindRequestFunction()
    {
        const Game::Pattern shortModeSwitch("45 85 C0 74 ? 41 83 E8 01 74");
        const Game::Pattern longModeSwitch("45 85 C0 0F 84 ? ? ? ? 41 83 E8 01 74");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const load : Game::TextLoads(L"%dx%d%s"))
        {
            const Game::Bytes function = Game::FunctionAt(load);
            if (!function.empty() && (shortModeSwitch.IsIn(function) || longModeSwitch.IsIn(function)))
                functions.insert(function.data());
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("RequestResolutionChange: {} candidates.", functions.size());
            return nullptr;
        }
        SPDLOG_INFO("RequestResolutionChange at game+0x{:X}.", Game::Offset(*functions.begin()));
        return *functions.begin();
    }

    bool Install()
    {
        return Game::Hook(requestHook, FindRequestFunction(), OnRequestChange);
    }
}

namespace Camera
{
    struct ViewLayout
    {
        std::size_t fov = 0;
        std::size_t aspect = 0;
        std::size_t flags = 0;
    };

    constexpr std::uint8_t constrainAspectRatio = 1;
    constexpr std::size_t dataViewRect = 0x90;
    constexpr std::uint8_t maintainXFov = 1;
    constexpr float maxFov = 170.0f;

    ViewLayout layout;
    SafetyHookInline hook;

    float HorPlusFov(float fov, float cameraAspect, Size screen)
    {
        constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
        const float widening = (std::max)(1.0f, screen.Aspect() / cameraAspect);
        return std::atan(std::tan(fov * halfRadians) * widening) / halfRadians;
    }

    void OnCalculateProjection(void* view, const std::uint8_t* axis, void* viewport, void* data)
    {
        const RECT rect = Field<RECT>(data, dataViewRect);
        const Size screen{ rect.right - rect.left, rect.bottom - rect.top };
        Resolution::Keep(screen, Settings::ReloadWhenChanged());

        auto& fov = Field<float>(view, layout.fov);
        auto& flags = Field<std::uint8_t>(view, layout.flags);
        const float gameFov = fov;
        const std::uint8_t gameFlags = flags;

        const bool isConstrained = (flags & constrainAspectRatio) != 0;
        const float cameraAspect = isConstrained ? Field<float>(view, layout.aspect) : originalAspect;
        if (screen.IsValid() && cameraAspect > 0.1f && cameraAspect < 10.0f)
            fov = HorPlusFov((std::min)(gameFov * Settings::fovMultiplier, maxFov), cameraAspect, screen);
        flags &= ~constrainAspectRatio;
        static const std::uint8_t horizontalAxis = maintainXFov;
        hook.call<void>(view, &horizontalAxis, viewport, data);
        fov = gameFov;
        flags = gameFlags;
    }

    std::optional<ViewLayout> ReadLayout(Game::Bytes function, std::uint8_t* constrainTest)
    {
        const int flags = constrainTest[2];
        const int aspect = flags - 4;
        const int projectionMode = flags + 4;
        const Game::Pattern readAspect{ 0xF3, 0x0F, 0x10, -1, aspect };
        const Game::Pattern checkPerspective{ 0x80, -1, projectionMode, 0x01 };
        const Game::Pattern readFov("F3 0F 10 ? ? F3 0F 5F");
        const auto fovReads = readFov.FindAll(function);
        if (!readAspect.IsIn(function) || !checkPerspective.IsIn(function) || fovReads.empty())
            return std::nullopt;
        const std::size_t fov = fovReads.front()[4];
        const auto sameFov = [&](std::uint8_t* read) { return read[4] == fov; };
        if (!std::ranges::all_of(fovReads, sameFov) || fov >= static_cast<std::size_t>(aspect))
            return std::nullopt;
        return ViewLayout{ fov, static_cast<std::size_t>(aspect), static_cast<std::size_t>(flags) };
    }

    std::uint8_t* FindProjectionFunction()
    {
        constexpr std::ptrdiff_t maxStartDistance = 0x40;
        constexpr std::size_t bodyLength = 0x480;
        const Game::Pattern constrainTest("F6 41 ? 01");
        const Game::Pattern axisByReference("80 3A 02");
        std::set<std::uint8_t*> functions;
        for (std::uint8_t* const test : constrainTest.FindAll(Game::code))
        {
            const Game::Bytes firstChunk = Game::FunctionAt(test);
            if (firstChunk.empty() || test - firstChunk.data() > maxStartDistance ||
                !Game::Contains(Game::code, firstChunk.data(), bodyLength))
                continue;
            const Game::Bytes function{ firstChunk.data(), bodyLength };
            if (!axisByReference.IsIn(function))
                continue;
            if (const auto found = ReadLayout(function, test))
            {
                layout = *found;
                functions.insert(function.data());
            }
        }
        if (functions.size() != 1)
        {
            SPDLOG_ERROR("CalculateProjectionMatrixGivenView: {} candidates.", functions.size());
            return nullptr;
        }
        SPDLOG_INFO("CalculateProjectionMatrixGivenView at game+0x{:X}; FOV +0x{:X}, aspect +0x{:X}, constrain +0x{:X}.",
                    Game::Offset(*functions.begin()), layout.fov, layout.aspect, layout.flags);
        return *functions.begin();
    }

    bool Install()
    {
        return Game::Hook(hook, FindProjectionFunction(), OnCalculateProjection);
    }
}

namespace Interface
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

    enum class Fit
    {
        stock,
        top,
        cover,
        coverBothWays,
    };

    constexpr std::size_t maxNameLength = 64;
    constexpr std::size_t namePath[] = { 0x18, 0x10, 0x40, 0x80 };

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

    Fit FitFor(std::string_view movie)
    {
        if (movie == "SW_UI_HUD_Gauge")
            return Fit::top;
        if (movie == "SW_UI_Movie")
            return Fit::cover;
        if (movie == "SW_UI_FadeInOut")
            return Fit::coverBothWays;
        return Fit::stock;
    }

    Viewport Fitted(const Viewport& view, Fit fit)
    {
        Viewport fitted = view;
        const int stageHeight = view.width * 9 / 16;
        const int stageWidth = view.height * 16 / 9;
        const bool isNarrow = stageHeight < view.height;
        const bool isWide = stageWidth < view.width;
        if (isNarrow && fit == Fit::top)
            fitted.height = stageHeight;
        if (isNarrow && (fit == Fit::cover || fit == Fit::coverBothWays))
        {
            fitted.width = stageWidth;
            fitted.left = view.left + (view.width - stageWidth) / 2;
        }
        if (isWide && fit == Fit::coverBothWays)
        {
            fitted.height = stageHeight;
            fitted.top = view.top + (view.height - stageHeight) / 2;
        }
        return fitted;
    }

    void OnSetViewport(void* movie, const Viewport* view)
    {
        const Fit fit = FitFor(MovieName(movie));
        if (fit == Fit::stock)
            return hook.call<void>(movie, view);
        const Viewport fitted = Fitted(*view, fit);
        hook.call<void>(movie, &fitted);
    }

    std::uint8_t* FindSetViewport()
    {
        const Game::Pattern compareViewport(
            "40 53 56 57 48 81 EC 80 00 00 00 48 8B DA 48 8D B1 ? ? 00 00 48 8B F9 48 8B D6 48 8B CB 41 B8 34 00 00 00 E8");
        const auto found = compareViewport.FindAll(Game::code);
        if (found.size() != 1)
        {
            SPDLOG_ERROR("MovieImpl::SetViewport: {} candidates.", found.size());
            return nullptr;
        }
        SPDLOG_INFO("MovieImpl::SetViewport at game+0x{:X}.", Game::Offset(found.front()));
        return found.front();
    }

    bool Install()
    {
        return Game::Hook(hook, FindSetViewport(), OnSetViewport);
    }
}

DWORD WINAPI Setup(void*)
{
    const bool loaded = Game::Load();
    const bool requestsHooked = loaded && Resolution::Install();
    const bool cameraHooked = loaded && Camera::Install();
    const bool interfaceHooked = loaded && Interface::Install();
    if (!requestsHooked || !cameraHooked || !interfaceHooked)
    {
        SPDLOG_ERROR("Unsupported game version (resolution {}, camera {}, interface {}).", requestsHooked,
                     cameraHooked, interfaceHooked);
        MessageBoxA(nullptr, "Unsupported game version. See the log.", sFixName.c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
    return 0;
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
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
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
    if (const HANDLE thread = CreateThread(nullptr, 0, Setup, nullptr, 0, nullptr))
        CloseHandle(thread);
    return TRUE;
}
