#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <d3d12.h>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

static_assert(sizeof(void*) == 8, "Build for Windows x64.");

namespace
{
    constexpr const wchar_t* gameExecutable = L"Toy Story 3 Complete Edition.exe";
    constexpr float originalAspect = 16.0f / 9.0f;

    HMODULE thisModule = nullptr;

    struct Size
    {
        std::uint32_t width = 0;
        std::uint32_t height = 0;

        float Aspect() const { return static_cast<float>(width) / static_cast<float>(height); }
    };

    void ReportFailure(const char* message)
    {
        SPDLOG_ERROR("{}", message);
        MessageBoxA(nullptr, message, sFixName.c_str(), MB_OK | MB_ICONERROR);
    }

    std::optional<std::filesystem::path> ModulePath(HMODULE module)
    {
        wchar_t path[MAX_PATH * 2]{};
        const DWORD length = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
        if (length == 0 || length >= std::size(path))
            return std::nullopt;
        return std::filesystem::path(path);
    }

    template <typename T>
    T& Field(void* object, std::size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
    }
}

namespace Config
{
    namespace
    {
        enum class HudLayout { Stretched, Centered, Edges };

        constexpr float minFovMultiplier = 0.5f;
        constexpr float maxFovMultiplier = 2.0f;

        Size resolution;
        float fovMultiplier = 1.0f;
        HudLayout hudLayout = HudLayout::Edges;
        bool skipIntro = true;
        float shadowResolution = 1.0f;
        float shadowDistance = 0.0f;
        float renderScale = 1.0f;
        int anisotropicFiltering = 0;

        bool HasResolution()
        {
            return resolution.width && resolution.height;
        }

        template <typename T>
        T Read(const std::filesystem::path& ini, const wchar_t* section, const wchar_t* key, T fallback, T low, T high)
        {
            wchar_t wide[64]{};
            GetPrivateProfileStringW(section, key, L"", wide, static_cast<DWORD>(std::size(wide)), ini.c_str());
            std::string text;
            for (const wchar_t* character = wide; *character && *character < 0x80; ++character)
                text.push_back(static_cast<char>(*character));
            if (text.empty())
                return fallback;
            T value{};
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && value >= low && value <= high)
                return value;
            SPDLOG_WARN("An INI value must be {}-{}; using {}.", low, high, fallback);
            return fallback;
        }

        void Load(const std::filesystem::path& ini)
        {
            constexpr int maxPixels = 16384;
            resolution.width = Read(ini, L"Resolution", L"Width", 0, 0, maxPixels);
            resolution.height = Read(ini, L"Resolution", L"Height", 0, 0, maxPixels);
            constexpr std::uint32_t useGameSize = 1;
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            if (resolution.width == useGameSize)
                resolution = {};
            else if (!HasResolution())
                resolution = { static_cast<std::uint32_t>(GetSystemMetrics(SM_CXSCREEN)), static_cast<std::uint32_t>(GetSystemMetrics(SM_CYSCREEN)) };
            fovMultiplier = Read(ini, L"FOV", L"Multiplier", 1.0f, minFovMultiplier, maxFovMultiplier);
            hudLayout = static_cast<HudLayout>(Read(ini, L"HUD", L"Layout", 2, 0, 2));
            skipIntro = Read(ini, L"Intro", L"Skip", 1, 0, 1) != 0;
            shadowDistance = Read(ini, L"Graphics", L"ShadowDistance", 0.0f, 0.0f, 200.0f);
            shadowResolution = Read(ini, L"Graphics", L"ShadowResolution", 1.0f, 1.0f, 6.0f);
            renderScale = Read(ini, L"Graphics", L"RenderScale", 1.0f, 0.5f, 2.0f);
            anisotropicFiltering = Read(ini, L"Graphics", L"AnisotropicFiltering", 0, 0, 16);
            SPDLOG_INFO("Resolution={}x{}, FOV Multiplier={:.2f}, HUD Layout={}, Skip Intro={}.", resolution.width, resolution.height,
                        fovMultiplier, static_cast<int>(hudLayout), skipIntro);
            SPDLOG_INFO("ShadowResolution={:.2f}, ShadowDistance={:.1f}, RenderScale={:.2f}, AnisotropicFiltering={}.", shadowResolution,
                        shadowDistance, renderScale, anisotropicFiltering);
        }
    }
}

namespace GameImage
{
    namespace
    {
        using Bytes = std::span<const std::uint8_t>;

        std::uintptr_t base = 0;
        Bytes image;
        Bytes code;

        void Load()
        {
            base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
            const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            image = Bytes(reinterpret_cast<const std::uint8_t*>(base), nt->OptionalHeader.SizeOfImage);
            code = Bytes(reinterpret_cast<const std::uint8_t*>(base + nt->OptionalHeader.BaseOfCode),
                         nt->OptionalHeader.SizeOfCode);
        }

        std::uintptr_t Offset(std::uintptr_t address)
        {
            return address - base;
        }

        std::uintptr_t FunctionContaining(std::uintptr_t address)
        {
            DWORD64 imageBase = 0;
            const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(address, &imageBase, nullptr);
            while (entry)
            {
                const auto unwind = reinterpret_cast<const std::uint8_t*>(imageBase + entry->UnwindData);
                const bool isChained = (unwind[0] >> 3) & UNW_FLAG_CHAININFO;
                if (!isChained)
                    return imageBase + entry->BeginAddress;
                const std::size_t codeCount = (unwind[2] + 1u) & ~1u;
                entry = reinterpret_cast<const RUNTIME_FUNCTION*>(unwind + 4 + codeCount * 2);
            }
            return 0;
        }

        bool IsClassTable(std::uintptr_t table)
        {
            struct TypeLocator
            {
                std::uint32_t signature, offset, constructorOffset, type, hierarchy, self;
            };
            constexpr std::uint32_t signature64 = 1;
            const auto locator = reinterpret_cast<const std::uintptr_t*>(table)[-1];
            if (locator < base || Offset(locator) + sizeof(TypeLocator) > image.size())
                return false;
            const auto& type = *reinterpret_cast<const TypeLocator*>(locator);
            return type.signature == signature64 && type.self == Offset(locator);
        }

        bool IsVirtualMethod(std::uintptr_t method, std::size_t tableOffset)
        {
            const std::span slots(reinterpret_cast<const std::uintptr_t*>(code.data() + code.size()),
                                  (image.size() - Offset(reinterpret_cast<std::uintptr_t>(code.data())) - code.size()) / sizeof(method));
            return std::ranges::any_of(slots, [&](const std::uintptr_t& slot) {
                return slot == method && IsClassTable(reinterpret_cast<std::uintptr_t>(&slot) - tableOffset);
            });
        }

        template <typename T>
        T* RipTarget(std::uintptr_t displacement)
        {
            const auto relative = *reinterpret_cast<const std::int32_t*>(displacement);
            return reinterpret_cast<T*>(displacement + sizeof(relative) + relative);
        }
    }
}

namespace
{
    class CodePattern
    {
    public:
        explicit CodePattern(std::string_view text)
        {
            constexpr int hexadecimal = 16;
            for (const auto word : std::views::split(text, ' '))
            {
                const std::string byte(word.begin(), word.end());
                bytes.push_back(byte == "?" ? anyByte : std::stoi(byte, nullptr, hexadecimal));
            }
        }

        std::uintptr_t FindOnly(const char* name) const
        {
            std::uintptr_t found = 0;
            for (auto rest = GameImage::code; const void* const candidate = std::memchr(rest.data(), bytes.front(), rest.size());
                 rest = rest.subspan(1))
            {
                rest = rest.subspan(static_cast<const std::uint8_t*>(candidate) - rest.data());
                if (!MatchesStartOf(rest))
                    continue;
                if (found)
                {
                    SPDLOG_ERROR("Found more than one {}.", name);
                    return 0;
                }
                found = reinterpret_cast<std::uintptr_t>(rest.data());
            }
            if (!found)
                SPDLOG_ERROR("Cannot find {}.", name);
            return found;
        }

    private:
        static constexpr int anyByte = -1;

        std::vector<int> bytes;

        bool MatchesStartOf(GameImage::Bytes code) const
        {
            const auto isSame = [](int expected, std::uint8_t actual) {
                return expected == anyByte || expected == actual;
            };
            return code.size() >= bytes.size() && std::ranges::equal(bytes, code.first(bytes.size()), isSame);
        }
    };

    template <typename Hook, typename Detour>
    bool InstallHook(Hook& hook, const char* name, std::uintptr_t address, Detour detour)
    {
        if (!address)
            return false;
        auto created = Hook::create(reinterpret_cast<void*>(address), detour, Hook::StartDisabled);
        if (!created)
        {
            SPDLOG_ERROR("Cannot create {} hook.", name);
            return false;
        }
        hook = std::move(*created);
        if (!hook.enable())
        {
            SPDLOG_ERROR("Cannot enable {} hook.", name);
            return false;
        }
        SPDLOG_INFO("Hooked {} at game+0x{:X}.", name, GameImage::Offset(address));
        return true;
    }

    template <typename T>
    void WriteMemory(std::uintptr_t address, const T& value)
    {
        DWORD protection = 0;
        void* const target = reinterpret_cast<void*>(address);
        VirtualProtect(target, sizeof(value), PAGE_EXECUTE_READWRITE, &protection);
        std::memcpy(target, &value, sizeof(value));
        VirtualProtect(target, sizeof(value), protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), target, sizeof(value));
    }

    template <typename Function>
    bool ReplaceImport(const char* library, const char* name, Function detour, Function& original)
    {
        const auto exported = GetProcAddress(GetModuleHandleA(library), name);
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GameImage::base);
        const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(GameImage::base + dos->e_lfanew);
        const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        for (auto import = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(GameImage::base + directory.VirtualAddress);
             import->Name; ++import)
        {
            if (_stricmp(reinterpret_cast<const char*>(GameImage::base + import->Name), library) != 0)
                continue;
            auto lookup = reinterpret_cast<const IMAGE_THUNK_DATA64*>(GameImage::base + import->OriginalFirstThunk);
            auto slot = reinterpret_cast<IMAGE_THUNK_DATA64*>(GameImage::base + import->FirstThunk);
            for (; lookup->u1.AddressOfData; ++lookup, ++slot)
            {
                const bool isNamed = !IMAGE_SNAP_BY_ORDINAL64(lookup->u1.Ordinal);
                const auto hint = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(GameImage::base + lookup->u1.AddressOfData);
                const bool isWanted = isNamed ? std::strcmp(hint->Name, name) == 0
                                              : slot->u1.Function == reinterpret_cast<ULONGLONG>(exported);
                if (!isWanted)
                    continue;
                original = reinterpret_cast<Function>(slot->u1.Function);
                WriteMemory(reinterpret_cast<std::uintptr_t>(&slot->u1.Function), detour);
                return true;
            }
        }
        SPDLOG_ERROR("Cannot find the {} import.", name);
        return false;
    }
}

namespace Screen
{
    namespace
    {
        constexpr float aspectTolerance = 0.01f;

        std::atomic<float> aspect = originalAspect;
        std::atomic<std::uint32_t> frame = 0;

        float FitWidth()
        {
            return std::min(1.0f, originalAspect / aspect);
        }

        float FitHeight()
        {
            return std::min(1.0f, aspect / originalAspect);
        }

        bool IsOriginalShape()
        {
            return std::abs(aspect - originalAspect) < aspectTolerance;
        }
    }
}

namespace Letterbox
{
    namespace
    {
        constexpr std::size_t compareOffset = 15;

        SafetyHookMid hook;

        void OnCompareAspect(SafetyHookContext& context)
        {
            const float screenAspect = context.xmm3.f32[0];
            Screen::aspect = screenAspect;
            ++Screen::frame;
            context.xmm0.f32[0] = screenAspect;
        }

        bool Install()
        {
            const auto site = CodePattern("0F 28 DA F3 0F 5E D9 F3 0F 10 05 ? ? ? ? 0F 2F D8 76 14 F3 0F 59 C8 F3 48 0F 2C F9 2B C7")
                                  .FindOnly("letterbox");
            return InstallHook(hook, "letterbox", site ? site + compareOffset : 0, OnCompareAspect);
        }
    }
}

namespace Resolution
{
    namespace
    {
        namespace Renderer
        {
            constexpr std::size_t windowSize = 0xA4;
            constexpr std::size_t backBufferSize = 0xE0;
            constexpr std::size_t renderSize = 0x6D8;
            constexpr std::size_t hasOwnRenderSize = 0x6E0;
        }

        constexpr DWORD borderlessStyle = WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS;

        SafetyHookInline createWindowHook;
        SafetyHookInline resizeHook;
        SafetyHookInline applyRenderSizeHook;
        decltype(&CreateWindowExA) createWindow = nullptr;
        decltype(&SetWindowPos) setWindowPos = nullptr;
        decltype(&SetWindowLongPtrA) setWindowLongPtr = nullptr;
        decltype(&SetWindowLongA) setWindowLong = nullptr;
        decltype(&ChangeDisplaySettingsExW) changeDisplaySettings = nullptr;
        HWND gameWindow = nullptr;

        RECT MonitorArea()
        {
            MONITORINFO monitor{ sizeof(monitor) };
            const HMONITOR handle = gameWindow ? MonitorFromWindow(gameWindow, MONITOR_DEFAULTTOPRIMARY)
                                               : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
            GetMonitorInfoW(handle, &monitor);
            return monitor.rcMonitor;
        }

        Size Target()
        {
            const RECT area = MonitorArea();
            const Size monitor{ static_cast<std::uint32_t>(area.right - area.left),
                                static_cast<std::uint32_t>(area.bottom - area.top) };
            const Size wanted = Config::resolution;
            const float scale = std::min({ 1.0f, static_cast<float>(monitor.width) / wanted.width,
                                           static_cast<float>(monitor.height) / wanted.height });
            return { static_cast<std::uint32_t>(std::lround(wanted.width * scale)),
                     static_cast<std::uint32_t>(std::lround(wanted.height * scale)) };
        }

        POINT CenteredPosition(Size size)
        {
            const RECT area = MonitorArea();
            return { area.left + (area.right - area.left - static_cast<LONG>(size.width)) / 2,
                     area.top + (area.bottom - area.top - static_cast<LONG>(size.height)) / 2 };
        }

        Size Scaled(Size size)
        {
            const float largestScale = static_cast<float>(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) / std::max(size.width, size.height);
            const float scale = std::min(Config::renderScale, largestScale);
            return { static_cast<std::uint32_t>(std::lround(size.width * scale)),
                     static_cast<std::uint32_t>(std::lround(size.height * scale)) };
        }

        void SetRendererSize(void* renderer, Size size)
        {
            Field<Size>(renderer, Renderer::windowSize) = size;
            Field<Size>(renderer, Renderer::backBufferSize) = size;
            Field<Size>(renderer, Renderer::renderSize) = Scaled(size);
            Field<bool>(renderer, Renderer::hasOwnRenderSize) = Config::renderScale != 1.0f;
            Screen::aspect = size.Aspect();
        }

        bool OnCreateWindow(void* renderer)
        {
            const Size size = Target();
            SPDLOG_INFO("Screen {}x{}.", size.width, size.height);
            SetRendererSize(renderer, size);
            return createWindowHook.call<bool>(renderer);
        }

        void OnResize(void* renderer, std::uint32_t, std::uint32_t)
        {
            const Size size = Target();
            SetRendererSize(renderer, size);
            resizeHook.call<void>(renderer, size.width, size.height);
        }

        void OnApplyRenderSize(void* renderer)
        {
            Field<Size>(renderer, Renderer::renderSize) = Scaled(Target());
            applyRenderSizeHook.call<void>(renderer);
        }

        HWND WINAPI OnCreateWindowEx(DWORD extendedStyle, LPCSTR windowClass, LPCSTR title, DWORD style, int x, int y, int width,
                                     int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID parameter)
        {
            if (parent || gameWindow)
                return createWindow(extendedStyle, windowClass, title, style, x, y, width, height, parent, menu, instance, parameter);
            const Size size = Target();
            const POINT position = CenteredPosition(size);
            gameWindow = createWindow(extendedStyle, windowClass, title, borderlessStyle & ~WS_VISIBLE, position.x, position.y,
                                      static_cast<int>(size.width), static_cast<int>(size.height), parent, menu, instance, parameter);
            return gameWindow;
        }

        BOOL WINAPI OnSetWindowPos(HWND window, HWND after, int x, int y, int width, int height, UINT flags)
        {
            if (window != gameWindow)
                return setWindowPos(window, after, x, y, width, height, flags);
            const Size size = Target();
            const POINT position = CenteredPosition(size);
            return setWindowPos(window, after, position.x, position.y, static_cast<int>(size.width), static_cast<int>(size.height),
                                flags & ~(SWP_NOMOVE | SWP_NOSIZE));
        }

        bool IsFrameChange(HWND window, int index)
        {
            return window == gameWindow && index == GWL_STYLE;
        }

        LONG_PTR WINAPI OnSetWindowLongPtr(HWND window, int index, LONG_PTR value)
        {
            return setWindowLongPtr(window, index, IsFrameChange(window, index) ? static_cast<LONG_PTR>(borderlessStyle) : value);
        }

        LONG WINAPI OnSetWindowLong(HWND window, int index, LONG value)
        {
            return setWindowLong(window, index, IsFrameChange(window, index) ? static_cast<LONG>(borderlessStyle) : value);
        }

        LONG WINAPI OnChangeDisplaySettings(LPCWSTR, DEVMODEW*, HWND, DWORD, LPVOID)
        {
            return DISP_CHANGE_SUCCESSFUL;
        }

        bool Install()
        {
            const auto create = CodePattern("41 8B 8E A4 00 00 00 48 89 9C 24 ? ? ? ? 41 8B 9E 9C 00 00 00 03 CB 89 4C 24 ? 41 8B 8E A8 00 00 00")
                                    .FindOnly("window creation");
            const auto resize = CodePattern("89 B7 E0 00 00 00 44 89 AF E4 00 00 00 38 9F E0 06 00 00 75 0D 89 B7 D8 06 00 00 44 89 AF DC 06 00 00 89 B7 A4 00 00 00 44 89 AF A8 00 00 00")
                                    .FindOnly("screen resize");
            const auto apply = CodePattern("8B 83 00 06 00 00 B9 00 80 00 00 8B 93 DC 06 00 00 2B C8 D1 E9 0F AF 8B C0 05 00 00")
                                   .FindOnly("render size");
            if (!create || !resize || !apply)
                return false;
            return ReplaceImport("user32.dll", "CreateWindowExA", &OnCreateWindowEx, createWindow) &&
                   ReplaceImport("user32.dll", "SetWindowPos", &OnSetWindowPos, setWindowPos) &&
                   ReplaceImport("user32.dll", "SetWindowLongPtrA", &OnSetWindowLongPtr, setWindowLongPtr) &&
                   ReplaceImport("user32.dll", "SetWindowLongA", &OnSetWindowLong, setWindowLong) &&
                   ReplaceImport("user32.dll", "ChangeDisplaySettingsExW", &OnChangeDisplaySettings, changeDisplaySettings) &&
                   InstallHook(createWindowHook, "window creation", GameImage::FunctionContaining(create), OnCreateWindow) &&
                   InstallHook(resizeHook, "screen resize", GameImage::FunctionContaining(resize), OnResize) &&
                   InstallHook(applyRenderSizeHook, "render size", GameImage::FunctionContaining(apply), OnApplyRenderSize);
        }
    }
}

namespace LaunchOptions
{
    namespace
    {
        SafetyHookMid optionsParsedHook;
        void (*parseOption)(const char* option) = nullptr;

        void OnOptionsParsed(safetyhook::Context&)
        {
            if (Config::skipIntro)
                parseOption("--skipStartupMovies");
            if (Config::shadowDistance > 0.0f)
                parseOption(std::format("--shadowfar={:.1f}", Config::shadowDistance).c_str());
        }

        bool Install()
        {
            if (!Config::skipIntro && Config::shadowDistance == 0.0f)
                return true;
            constexpr std::size_t parserCall = 5;
            constexpr std::size_t loopSize = 17;
            const auto loop = CodePattern("48 8B 0C DE E8 ? ? ? ? 48 FF C3 48 3B DF 7C EF").FindOnly("launch option parser");
            if (!loop)
                return false;
            parseOption = GameImage::RipTarget<void(const char*)>(loop + parserCall);
            return InstallHook(optionsParsedHook, "launch options", loop + loopSize, OnOptionsParsed);
        }
    }
}

namespace Shadows
{
    namespace
    {
        struct TextureSize
        {
            std::uint16_t width;
            std::uint16_t height;
        };

        constexpr std::uint16_t cascadeSize = 640;
        constexpr std::uint16_t cascadeCount = 3;
        constexpr long cascadeStep = 64;
        constexpr long maxCascadeSize = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION / cascadeCount / cascadeStep * cascadeStep;
        constexpr std::size_t textureSizeOffset = 14;

        float StartupAspect()
        {
            if (Config::HasResolution())
                return Config::resolution.Aspect();
            return static_cast<float>(GetSystemMetrics(SM_CXSCREEN)) / static_cast<float>(GetSystemMetrics(SM_CYSCREEN));
        }

        bool Install()
        {
            const auto site = CodePattern("C7 45 ? 39 00 00 00 0F 11 45 ? C7 45 ? 80 02 80 07 E8").FindOnly("shadow texture");
            if (!site)
                return false;
            const float widening = std::max(1.0f, StartupAspect() / originalAspect);
            const long steps = std::lround(cascadeSize * Config::shadowResolution * widening / cascadeStep);
            const auto cascade = static_cast<std::uint16_t>(std::min(maxCascadeSize, steps * cascadeStep));
            const TextureSize size{ cascade, static_cast<std::uint16_t>(cascade * cascadeCount) };
            WriteMemory(site + textureSizeOffset, size);
            SPDLOG_INFO("Shadow texture {}x{}.", size.width, size.height);
            return true;
        }
    }
}

namespace Textures
{
    namespace
    {
        constexpr std::size_t createSamplerMethod = 22;

        decltype(&D3D12CreateDevice) createDevice = nullptr;
        void (STDMETHODCALLTYPE* createSampler)(ID3D12Device*, const D3D12_SAMPLER_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE) = nullptr;

        void STDMETHODCALLTYPE OnCreateSampler(ID3D12Device* device, const D3D12_SAMPLER_DESC* description,
                                               D3D12_CPU_DESCRIPTOR_HANDLE target)
        {
            D3D12_SAMPLER_DESC sampler = *description;
            const bool isTrilinear = sampler.Filter == D3D12_FILTER_MIN_MAG_MIP_LINEAR || sampler.Filter == D3D12_FILTER_ANISOTROPIC;
            if (isTrilinear && sampler.MaxLOD > 0.0f)
            {
                sampler.Filter = D3D12_FILTER_ANISOTROPIC;
                sampler.MaxAnisotropy = static_cast<UINT>(Config::anisotropicFiltering);
            }
            createSampler(device, &sampler, target);
        }

        HRESULT WINAPI OnCreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID id, void** device)
        {
            const HRESULT result = createDevice(adapter, level, id, device);
            if (FAILED(result) || !device || !*device || createSampler)
                return result;
            auto& method = (*static_cast<void***>(*device))[createSamplerMethod];
            createSampler = reinterpret_cast<decltype(createSampler)>(method);
            WriteMemory(reinterpret_cast<std::uintptr_t>(&method), &OnCreateSampler);
            return result;
        }

        bool Install()
        {
            return Config::anisotropicFiltering <= 1 || ReplaceImport("d3d12.dll", "D3D12CreateDevice", &OnCreateDevice, createDevice);
        }
    }
}

namespace Camera
{
    namespace
    {
        constexpr std::size_t projectionX = 0x110;
        constexpr std::size_t projectionY = 0x124;
        constexpr std::size_t verticalFov = 0x498;

        SafetyHookInline buildProjectionHook;
        SafetyHookInline updateRenderCameraHook;

        struct WidenedFov
        {
            float degrees;
            float zoom;
        };

        WidenedFov Widen(float degrees)
        {
            constexpr float radiansPerDegree = 3.14159265f / 180.0f;
            constexpr float maxFov = 170.0f;
            const float original = std::tan(degrees * 0.5f * radiansPerDegree);
            const float scaled = std::tan(std::min(maxFov, degrees * Config::fovMultiplier) * 0.5f * radiansPerDegree);
            const float widened = scaled * std::max(1.0f, originalAspect / Screen::aspect);
            return { std::min(maxFov, 2.0f * std::atan(widened) / radiansPerDegree), original / widened };
        }

        bool IsPerspective(float degrees)
        {
            return degrees > 0.1f && degrees < 170.0f;
        }

        void OnBuildProjection(void* camera)
        {
            buildProjectionHook.call<void>(camera);
            const float degrees = Field<float>(camera, verticalFov);
            if (!IsPerspective(degrees))
                return;
            const float zoom = Widen(degrees).zoom;
            Field<float>(camera, projectionX) *= zoom;
            Field<float>(camera, projectionY) *= zoom;
        }

        void OnUpdateRenderCamera(void* camera)
        {
            float& fov = Field<float>(camera, verticalFov);
            const float degrees = fov;
            if (IsPerspective(degrees))
                fov = Widen(degrees).degrees;
            updateRenderCameraHook.call<void>(camera);
            fov = degrees;
        }

        bool Install()
        {
            const auto build = CodePattern("E8 ? ? ? ? 0F 28 F0 41 0F 28 C1 E8 ? ? ? ? F3 0F 5E F0 C7 83 3C 01 00 00 00 00 80 BF 33 C0 48 89 83 14 01 00 00")
                                   .FindOnly("camera projection");
            const auto update = CodePattern("48 8B 01 F3 0F 10 B3 40 05 00 00 F3 0F 10 BB E8 05 00 00 F3 44 0F 10 83 98 04 00 00 FF 50 28")
                                    .FindOnly("render camera update");
            if (!build || !update)
                return false;
            return InstallHook(buildProjectionHook, "camera projection", GameImage::FunctionContaining(build), OnBuildProjection) &&
                   InstallHook(updateRenderCameraHook, "render camera update", GameImage::FunctionContaining(update), OnUpdateRenderCamera);
        }
    }
}

namespace Movie
{
    namespace
    {
        struct ViewportRect
        {
            std::uint16_t x, y, width, height;
            float minDepth, maxDepth;
            float heightToWidth, widthToHeight;
        };

        constexpr std::size_t renderTargetRect = 0xAC;

        SafetyHookInline addViewHook;
        ViewportRect movieRect{};

        bool IsMovieView(const char* name)
        {
            return name && (std::strcmp(name, "Bink") == 0 || std::strcmp(name, "BinkOL") == 0);
        }

        ViewportRect Fit(const ViewportRect& screen)
        {
            ViewportRect fitted = screen;
            fitted.width = static_cast<std::uint16_t>(std::lround(screen.width * Screen::FitWidth()));
            fitted.height = static_cast<std::uint16_t>(std::lround(screen.height * Screen::FitHeight()));
            fitted.x = static_cast<std::uint16_t>(screen.x + (screen.width - fitted.width) / 2);
            fitted.y = static_cast<std::uint16_t>(screen.y + (screen.height - fitted.height) / 2);
            fitted.widthToHeight = originalAspect;
            fitted.heightToWidth = 1.0f / originalAspect;
            return fitted;
        }

        std::uint32_t OnAddView(void* list, const char* name, void* renderTarget, void* constants, const ViewportRect* rect,
                                std::uint32_t colorMask, std::uint32_t clearFlags, std::uint32_t order)
        {
            if (!rect && renderTarget && !Screen::IsOriginalShape() && IsMovieView(name))
            {
                movieRect = Fit(Field<ViewportRect>(renderTarget, renderTargetRect));
                rect = &movieRect;
            }
            return addViewHook.call<std::uint32_t>(list, name, renderTarget, constants, rect, colorMask, clearFlags, order);
        }

        bool Install()
        {
            const auto site = CodePattern("0F B7 79 40 66 3B 79 42 0F 84 ? ? ? ? 48 8B 41 48").FindOnly("movie view");
            return InstallHook(addViewHook, "movie view", GameImage::FunctionContaining(site), OnAddView);
        }
    }
}

namespace Hud
{
    namespace
    {
        constexpr float canvasWidth = 640.0f;
        constexpr float canvasHeight = 480.0f;
        constexpr float visibleLeft = (canvasWidth - canvasHeight * originalAspect) * 0.5f;
        constexpr float visibleRight = canvasWidth - visibleLeft;

        struct Point { float x, y; };
        struct Corner { float x, y, z; };
        struct alignas(16) Matrix { float values[16]; };

        struct CanvasGlobals
        {
            float* scaleX = nullptr;
            float* scaleY = nullptr;
            float* offsetX = nullptr;
            float* offsetY = nullptr;
        };

        CanvasGlobals canvas;
        SafetyHookInline drawSpriteHook;
        SafetyHookInline drawTextHook;
        SafetyHookInline drawTextPassHook;
        SafetyHookInline getCanvasBoundsHook;
        SafetyHookInline screenToCanvasHook;
        SafetyHookInline canvasToScreenHook;
        std::uintptr_t drawSpriteAddress = 0;
        std::uintptr_t drawTextAddress = 0;
        float (*canvasPixelWidth)() = nullptr;
        float (*canvasPixelHeight)() = nullptr;

        namespace Widget
        {
            constexpr std::size_t parent = 0x08;
            constexpr std::size_t firstChild = 0x10;
            constexpr std::size_t nextSibling = 0x18;
            constexpr std::size_t x = 0x48;
            constexpr std::size_t y = 0x4C;
            constexpr std::size_t ownAlpha = 0x7F;
            constexpr std::size_t groupAlpha = 0x83;
            constexpr std::size_t isShown = 0xF8;
            constexpr std::size_t spriteGeometry = 0x108;

            constexpr std::size_t setY = 0x150;
            constexpr std::size_t getCorners = 0x360;
            constexpr std::size_t getMatrix = 0x378;
            constexpr std::size_t drawSprite = 0x4B0;
            constexpr std::size_t drawText = 0x6A0;
        }

        void* Parent(void* widget)
        {
            return Field<void*>(widget, Widget::parent);
        }

        void* FirstChild(void* widget)
        {
            return Field<void*>(widget, Widget::firstChild);
        }

        void* NextSibling(void* widget)
        {
            return Field<void*>(widget, Widget::nextSibling);
        }

        std::uintptr_t Method(void* object, std::size_t offset)
        {
            return Field<std::uintptr_t>(Field<void*>(object, 0), offset);
        }

        bool IsSprite(void* widget)
        {
            return Method(widget, Widget::drawSprite) == drawSpriteAddress;
        }

        bool IsText(void* widget)
        {
            return !IsSprite(widget) && Method(widget, Widget::drawText) == drawTextAddress;
        }

        template <typename... Arguments>
        auto CallVirtual(void* object, std::size_t offset, Arguments... arguments)
        {
            using MethodType = void* (*)(void*, Arguments...);
            return reinterpret_cast<MethodType>(Method(object, offset))(object, arguments...);
        }

        struct Area
        {
            float left = visibleRight;
            float top = canvasHeight;
            float right = visibleLeft;
            float bottom = 0.0f;

            bool IsEmpty() const { return left > right || top > bottom; }

            bool Touches(const Area& other) const
            {
                constexpr float gap = 4.0f;
                return left <= other.right + gap && other.left <= right + gap && top <= other.bottom + gap && other.top <= bottom + gap;
            }

            void Include(const Area& other)
            {
                left = std::min(left, other.left);
                top = std::min(top, other.top);
                right = std::max(right, other.right);
                bottom = std::max(bottom, other.bottom);
            }
        };

        Area Bounds(void* widget)
        {
            Matrix storage{};
            Corner corners[4]{};
            void* const matrix = CallVirtual(widget, Widget::getMatrix, &storage);
            CallVirtual(widget, Widget::getCorners, matrix, &corners[0]);
            const auto [left, right] = std::ranges::minmax(corners, {}, &Corner::x);
            const auto [top, bottom] = std::ranges::minmax(corners, {}, &Corner::y);
            return { left.x, top.y, right.x, bottom.y };
        }

        bool IsOutsideCanvas(const Area& area)
        {
            return area.bottom <= 0.0f || area.top >= canvasHeight || area.right <= visibleLeft || area.left >= visibleRight;
        }

        bool IsOutsideCanvas(const Point& textPosition)
        {
            constexpr float lineHeight = 24.0f;
            return textPosition.y <= -lineHeight || textPosition.y >= canvasHeight + lineHeight ||
                   textPosition.x <= visibleLeft || textPosition.x >= visibleRight;
        }

        Point TextPosition(void* text)
        {
            const Point local{ Field<float>(text, Widget::x), Field<float>(text, Widget::y) };
            void* const parent = Parent(text);
            if (!parent || !IsSprite(parent))
                return local;
            Matrix storage{};
            const auto& m = static_cast<const Matrix*>(CallVirtual(parent, Widget::getMatrix, &storage))->values;
            return { local.x * m[0] + local.y * m[4] + m[12], local.x * m[1] + local.y * m[5] + m[13] };
        }

        class ScreenAnchors
        {
        public:
            float AnchorOf(void* widget)
            {
                void* const screen = ScreenOf(widget);
                void* const root = Parent(screen);
                if (!root)
                    return center;
                const std::uint32_t now = Screen::frame;
                if (now != measuredFrame)
                {
                    measuredFrame = now;
                    Measure(root);
                }
                changed.insert(screen);
                const auto known = screens.find(screen);
                return known == screens.end() ? center : known->second.anchor;
            }

        private:
            static constexpr float center = 0.5f;

            struct UiScreen
            {
                Area area;
                float anchor = center;
            };

            std::unordered_set<void*> changed;
            std::unordered_map<void*, UiScreen> screens;
            std::uint32_t measuredFrame = 0;

            void Measure(void* root)
            {
                if (changed.empty())
                    return;
                std::unordered_map<void*, UiScreen> current;
                for (void* screen = FirstChild(root); screen; screen = NextSibling(screen))
                {
                    const auto known = screens.find(screen);
                    UiScreen state = known == screens.end() ? UiScreen{} : known->second;
                    if (changed.contains(screen) || known == screens.end())
                        state.area = VisibleArea(screen);
                    current.emplace(screen, state);
                }
                screens = std::move(current);
                changed.clear();

                const std::vector<Area> clusters = TouchingClusters();
                for (auto& [screen, state] : screens)
                {
                    const float anchor = AnchorIn(clusters, state.area);
                    if (anchor == state.anchor)
                        continue;
                    state.anchor = anchor;
                    Redraw(screen);
                }
            }

            std::vector<Area> TouchingClusters() const
            {
                std::vector<Area> clusters;
                for (const auto& [screen, state] : screens)
                {
                    if (!CanAnchor(state.area))
                        continue;
                    Area cluster = state.area;
                    const auto isTouching = [&](const Area& other) { return cluster.Touches(other); };
                    for (auto other = std::ranges::find_if(clusters, isTouching); other != clusters.end();
                         other = std::ranges::find_if(clusters, isTouching))
                    {
                        cluster.Include(*other);
                        clusters.erase(other);
                    }
                    clusters.push_back(cluster);
                }
                return clusters;
            }

            static float AnchorIn(const std::vector<Area>& clusters, const Area& area)
            {
                if (!CanAnchor(area))
                    return center;
                const auto isTouching = [&](const Area& cluster) { return cluster.Touches(area); };
                const auto cluster = std::ranges::find_if(clusters, isTouching);
                return cluster == clusters.end() ? center : AnchorFor(*cluster);
            }

            static bool CanAnchor(const Area& area)
            {
                const bool isBackground = area.bottom - area.top >= canvasHeight - 1.0f;
                return !area.IsEmpty() && !isBackground && !IsPointer(area);
            }

            static void Redraw(void* widget)
            {
                const float y = Field<float>(widget, Widget::y);
                CallVirtual(widget, Widget::setY, y + 1.0f);
                CallVirtual(widget, Widget::setY, y);
            }

            static void* ScreenOf(void* widget)
            {
                void* parent = Parent(widget);
                while (parent && Parent(parent))
                {
                    widget = parent;
                    parent = Parent(widget);
                }
                return widget;
            }

            static Area VisibleArea(void* widget)
            {
                Area area;
                if (!Field<bool>(widget, Widget::isShown) || !Field<std::uint8_t>(widget, Widget::groupAlpha))
                    return area;
                if (Field<std::uint8_t>(widget, Widget::ownAlpha))
                    area.Include(OwnArea(widget));
                for (void* child = FirstChild(widget); child; child = NextSibling(child))
                    area.Include(VisibleArea(child));
                return area;
            }

            static Area OwnArea(void* widget)
            {
                if (IsSprite(widget))
                {
                    const Area area = Bounds(widget);
                    const bool isDrawn = Field<void*>(widget, Widget::spriteGeometry) && !IsOutsideCanvas(area);
                    return isDrawn ? area : Area{};
                }
                if (IsText(widget))
                {
                    const Point position = TextPosition(widget);
                    return IsOutsideCanvas(position) ? Area{} : Area{ visibleLeft, position.y, visibleRight, position.y };
                }
                return {};
            }

            static bool IsPointer(const Area& area)
            {
                constexpr float maxPointerSize = 100.0f;
                return area.right - area.left <= maxPointerSize && area.bottom - area.top <= maxPointerSize;
            }

            static float AnchorFor(const Area& area)
            {
                constexpr float edgeZone = 140.0f;
                constexpr float blendZone = 60.0f;
                const float nearTop = std::clamp((edgeZone + blendZone - area.bottom) / blendZone, 0.0f, 1.0f);
                const float nearBottom = std::clamp((area.top - (canvasHeight - edgeZone - blendZone)) / blendZone, 0.0f, 1.0f);
                return center + (nearBottom - nearTop) * center;
            }
        };

        ScreenAnchors anchors;

        struct AxisFit
        {
            float scale = 1.0f;
            float shift = 0.0f;

            float Apply(float position) const { return position * scale + shift; }
        };

        struct Placement
        {
            AxisFit x;
            AxisFit y;
            bool hidden = false;
        };

        AxisFit FitAround(float canvasSize, float scale, float anchor = 0.5f)
        {
            return { scale, canvasSize * anchor * (1.0f - scale) };
        }

        class CanvasTransform
        {
        public:
            CanvasTransform(const Placement& placement, bool sharesScale)
                : saved{ *canvas.scaleX, *canvas.scaleY, *canvas.offsetX, *canvas.offsetY }
            {
                if (placement.hidden)
                {
                    *canvas.scaleX = 0.0f;
                    *canvas.scaleY = 0.0f;
                    return;
                }
                const float shiftX = placement.x.shift * *canvas.scaleX;
                const float shiftY = placement.y.shift * *canvas.scaleY;
                *canvas.scaleX *= placement.x.scale;
                *canvas.scaleY *= placement.y.scale;
                *canvas.offsetX = -shiftX / *canvas.scaleX;
                *canvas.offsetY = -shiftY / (sharesScale ? *canvas.scaleX : *canvas.scaleY);
            }

            ~CanvasTransform()
            {
                *canvas.scaleX = saved[0];
                *canvas.scaleY = saved[1];
                *canvas.offsetX = saved[2];
                *canvas.offsetY = saved[3];
            }

            CanvasTransform(const CanvasTransform&) = delete;
            CanvasTransform& operator=(const CanvasTransform&) = delete;

        private:
            std::array<float, 4> saved;
        };

        bool UsesEdges()
        {
            return Config::hudLayout == Config::HudLayout::Edges && Screen::FitHeight() < 1.0f;
        }

        Placement FitWidget(void* widget)
        {
            return { .x = FitAround(canvasWidth, Screen::FitWidth()),
                     .y = FitAround(canvasHeight, Screen::FitHeight(), UsesEdges() ? anchors.AnchorOf(widget) : 0.5f) };
        }

        AxisFit ReachScreenEdges(const AxisFit& fit, const Area& bounds)
        {
            const bool touchesTop = bounds.top <= 1.0f;
            const bool touchesBottom = bounds.bottom >= canvasHeight - 1.0f;
            if (touchesTop)
                return { fit.Apply(bounds.bottom) / bounds.bottom, 0.0f };
            if (touchesBottom)
            {
                const float scale = (canvasHeight - fit.Apply(bounds.top)) / (canvasHeight - bounds.top);
                return { scale, canvasHeight * (1.0f - scale) };
            }
            return fit;
        }

        Placement PlaceSprite(void* sprite)
        {
            const Area bounds = Bounds(sprite);
            if (IsOutsideCanvas(bounds))
                return { .hidden = true };
            const Placement placement = FitWidget(sprite);
            const bool isFullWidth = bounds.left <= visibleLeft + 1.0f && bounds.right >= visibleRight - 1.0f;
            const bool isFullHeight = bounds.top <= 1.0f && bounds.bottom >= canvasHeight - 1.0f;
            if (isFullHeight)
            {
                const float zoomToFill = Screen::FitWidth() / Screen::FitHeight();
                return { .x = isFullWidth ? FitAround(canvasWidth, std::max(1.0f, zoomToFill)) : FitAround(canvasWidth, zoomToFill) };
            }
            if (isFullWidth)
                return { .y = ReachScreenEdges(placement.y, bounds) };
            return placement;
        }

        Placement PlaceText(void* text)
        {
            return IsOutsideCanvas(TextPosition(text)) ? Placement{ .hidden = true } : FitWidget(text);
        }

        void OnDrawSprite(void* sprite)
        {
            const CanvasTransform transform(PlaceSprite(sprite), false);
            drawSpriteHook.call<void>(sprite);
        }

        void* OnDrawText(void* text, void* second, void* third, void* fourth)
        {
            const CanvasTransform transform(PlaceText(text), false);
            return drawTextHook.call<void*>(text, second, third, fourth);
        }

        void* OnDrawTextPass(void* text, void* second, void* third, void* fourth)
        {
            const CanvasTransform transform(PlaceText(text), true);
            return drawTextPassHook.call<void*>(text, second, third, fourth);
        }

        float ScaleFromCenter(float position, float canvasSize, float scale)
        {
            return FitAround(canvasSize, scale).Apply(position);
        }

        float GameAspect()
        {
            return canvasPixelWidth() / canvasPixelHeight();
        }

        float CanvasAspect()
        {
            return std::max(originalAspect, Screen::aspect.load());
        }

        Point* OnScreenToCanvas(void* view, Point* result, Point screen)
        {
            screenToCanvasHook.call<Point*>(view, result, screen);
            result->x = ScaleFromCenter(result->x, canvasWidth, CanvasAspect() / GameAspect());
            result->y = ScaleFromCenter(result->y, canvasHeight, 1.0f / Screen::FitHeight());
            return result;
        }

        Point* OnCanvasToScreen(void* view, Point* result, Point position)
        {
            position.x = ScaleFromCenter(position.x, canvasWidth, GameAspect() / CanvasAspect());
            position.y = ScaleFromCenter(position.y, canvasHeight, Screen::FitHeight());
            return canvasToScreenHook.call<Point*>(view, result, position);
        }

        void OnGetCanvasBounds(void* view, float* left, float* right, float* top, float* bottom)
        {
            getCanvasBoundsHook.call<void>(view, left, right, top, bottom);
            *left = ScaleFromCenter(*left, canvasWidth, originalAspect / GameAspect());
            *right = ScaleFromCenter(*right, canvasWidth, originalAspect / GameAspect());
        }

        bool InstallConversions()
        {
            constexpr std::size_t widthCall = 1;
            constexpr std::size_t heightCall = 9;
            const auto toCanvas = CodePattern("E8 ? ? ? ? 0F 28 F0 E8 ? ? ? ? F3 0F 10 3D ? ? ? ? 45 0F 57 C9 F3 0F 5E F0").FindOnly("screen to canvas");
            const auto toScreen = CodePattern("F3 0F 5E C6 0F 28 74 24 50 F3 0F 58 C0 F3 0F 5C 05 ? ? ? ? F3 0F 11 07 F3 0F 10 44 24").FindOnly("canvas to screen");
            const auto bounds = CodePattern("F3 0F 11 07 F3 0F 11 33 41 C7 06 00 00 00 00 C7 06 00 00 F0 43").FindOnly("canvas bounds");
            if (!toCanvas || !toScreen || !bounds)
                return false;
            canvasPixelHeight = GameImage::RipTarget<float()>(toCanvas + heightCall);
            canvasPixelWidth = GameImage::RipTarget<float()>(toCanvas + widthCall);
            return InstallHook(getCanvasBoundsHook, "canvas bounds", GameImage::FunctionContaining(bounds), OnGetCanvasBounds) &&
                   InstallHook(screenToCanvasHook, "screen to canvas", GameImage::FunctionContaining(toCanvas), OnScreenToCanvas) &&
                   InstallHook(canvasToScreenHook, "canvas to screen", GameImage::FunctionContaining(toScreen), OnCanvasToScreen);
        }

        bool Install()
        {
            const auto sprite = CodePattern("F3 44 0F 10 05 ? ? ? ? 48 8B CF F3 44 0F 59 05 ? ? ? ? 48 8B 07 44 0F 29 BC 24 ? ? ? ? F3 44 0F 10 3D ? ? ? ? F3 44 0F 59 3D")
                                    .FindOnly("sprite drawing");
            const auto text = CodePattern("F3 0F 10 3D ? ? ? ? F3 0F 11 7D 40 48 C7 45 44 00 00 00 00 48 C7 45 4C 00 00 00 00 F3 0F 10 35 ? ? ? ? F3 0F 11 75 54")
                                  .FindOnly("text drawing");
            const auto textPass = CodePattern("48 8D 4C 24 20 F3 0F 10 05 ? ? ? ? 45 0F 57 C9 F3 0F 10 35 ? ? ? ? F3 0F 11 45 84")
                                      .FindOnly("text pass");
            if (!sprite || !text || !textPass)
                return false;
            constexpr std::size_t spriteScaleY = 5, spriteOffsetY = 17, spriteScaleX = 38, spriteOffsetX = 47;
            constexpr std::size_t textScaleX = 4, textScaleY = 33;
            canvas.scaleY = GameImage::RipTarget<float>(sprite + spriteScaleY);
            canvas.offsetY = GameImage::RipTarget<float>(sprite + spriteOffsetY);
            canvas.scaleX = GameImage::RipTarget<float>(sprite + spriteScaleX);
            canvas.offsetX = GameImage::RipTarget<float>(sprite + spriteOffsetX);
            if (*canvas.scaleX != 1.0f / canvasWidth || *canvas.scaleY != 1.0f / canvasHeight ||
                canvas.scaleX != GameImage::RipTarget<float>(text + textScaleX) || canvas.scaleY != GameImage::RipTarget<float>(text + textScaleY))
            {
                SPDLOG_ERROR("The HUD canvas is not 640x480.");
                return false;
            }
            DWORD protection = 0;
            VirtualProtect(canvas.scaleX, sizeof(float) * 2, PAGE_READWRITE, &protection);
            drawSpriteAddress = GameImage::FunctionContaining(sprite);
            drawTextAddress = GameImage::FunctionContaining(text);
            if (!GameImage::IsVirtualMethod(drawSpriteAddress, Widget::drawSprite) ||
                !GameImage::IsVirtualMethod(drawTextAddress, Widget::drawText))
            {
                SPDLOG_ERROR("The HUD widget layout has changed.");
                return false;
            }
            return InstallHook(drawSpriteHook, "sprite drawing", drawSpriteAddress, OnDrawSprite) &&
                   InstallHook(drawTextHook, "text drawing", drawTextAddress, OnDrawText) &&
                   InstallHook(drawTextPassHook, "text pass", GameImage::FunctionContaining(textPass), OnDrawTextPass) &&
                   InstallConversions();
        }
    }
}

namespace
{
    void StartLog(const std::filesystem::path& folder)
    {
        const auto logger = spdlog::basic_logger_mt(sFixName, (folder / (sFixName + ".log")).string(), true);
        spdlog::set_default_logger(logger);
        spdlog::flush_on(spdlog::level::info);
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
    }

    void Initialize()
    {
        const auto executable = ModulePath(nullptr);
        const auto module = ModulePath(thisModule);
        if (!executable || !module || _wcsicmp(executable->filename().c_str(), gameExecutable) != 0)
            return;

        StartLog(module->parent_path());
        Config::Load(module->parent_path() / (sFixName + ".ini"));
        GameImage::Load();

        const bool resolution = !Config::HasResolution() || Resolution::Install();
        const bool letterbox = Letterbox::Install();
        const bool camera = Camera::Install();
        const bool options = LaunchOptions::Install();
        const bool graphics = Shadows::Install() && Textures::Install();
        const bool movie = Movie::Install();
        const bool hud = Config::hudLayout == Config::HudLayout::Stretched || Hud::Install();
        if (!resolution || !letterbox || !camera || !options || !graphics || !movie || !hud)
            ReportFailure("This version of the game is not fully supported. See the log file.");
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
