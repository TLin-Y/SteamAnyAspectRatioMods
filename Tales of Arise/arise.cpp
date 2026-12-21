#include "stdafx.h"
#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <safetyhook.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace
{
    using Bytes = std::span<std::uint8_t>;

    HMODULE thisModule = nullptr;

    struct Size
    {
        int width = 0;
        int height = 0;

        bool IsValid() const { return width > 0 && height > 0; }
        float Aspect() const { return static_cast<float>(width) / static_cast<float>(height); }
        bool operator==(const Size&) const = default;
    };

    namespace settings
    {
        constexpr float minMultiplier = 0.5f, maxMultiplier = 2.0f;
        constexpr int maxDimension = 16384;

        std::filesystem::path file;
        std::filesystem::file_time_type loadedVersion;
        Size resolution;
        bool borderless = true;
        bool widenOnUltrawide = true;
        float fovMultiplier = 1.0f;
        bool keepMovieShape = true;
        bool blackMovieSides = false;
        bool showBattleShade = false;
        bool skipIntro = true;

        enum HudLayout : int
        {
            ScreenEdges = 0,
            Centered = 1,
            CenteredOnWideScreens = 2,
        };
        int hudLayout = CenteredOnWideScreens;

        std::wstring ReadText(const wchar_t* section, const wchar_t* key, const wchar_t* fallback)
        {
            wchar_t text[32]{};
            GetPrivateProfileStringW(section, key, fallback, text, static_cast<DWORD>(std::size(text)), file.c_str());
            return text;
        }

        bool ReadBool(const wchar_t* section, const wchar_t* key, bool fallback = true)
        {
            const auto text = ReadText(section, key, fallback ? L"true" : L"false");
            return _wcsnicmp(text.c_str(), L"true", 4) == 0 || text.starts_with(L'1');
        }

        int ReadDimension(const wchar_t* key)
        {
            const int value = static_cast<int>(GetPrivateProfileIntW(L"Resolution", key, 0, file.c_str()));
            return value <= maxDimension ? value : 0;
        }

        std::filesystem::file_time_type FileVersion()
        {
            std::error_code error;
            return std::filesystem::last_write_time(file, error);
        }

        void Read()
        {
            loadedVersion = FileVersion();
            resolution = { ReadDimension(L"Width"), ReadDimension(L"Height") };
            borderless = ReadBool(L"Display", L"Borderless");
            widenOnUltrawide = ReadBool(L"FOV", L"WidenOnUltrawide");
            const float multiplier = std::wcstof(ReadText(L"FOV", L"Multiplier", L"1.0").c_str(), nullptr);
            fovMultiplier = multiplier > 0.0f ? std::clamp(multiplier, minMultiplier, maxMultiplier) : 1.0f;
            hudLayout = static_cast<int>(GetPrivateProfileIntW(L"HUD", L"Layout", CenteredOnWideScreens, file.c_str()));
            showBattleShade = ReadBool(L"HUD", L"BattleShade", false);
            keepMovieShape = ReadBool(L"Movies", L"KeepShape");
            blackMovieSides = ReadBool(L"Movies", L"BlackSides", false);
            skipIntro = ReadBool(L"Intro", L"Skip");
            SPDLOG_INFO("Resolution {}x{}, borderless {}, widen {}, FOV multiplier {:.2f}, HUD layout {}, battle shade {}, keep movie shape {}, black movie sides {}, skip intro {}.",
                resolution.width, resolution.height, borderless, widenOnUltrawide, fovMultiplier, hudLayout, showBattleShade, keepMovieShape, blackMovieSides, skipIntro);
        }

        void ReloadWhenChanged()
        {
            if (FileVersion() != loadedVersion)
                Read();
        }
    }

    namespace game
    {
        constexpr int AnyByte = -1;

        Bytes Section(std::string_view name)
        {
            auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
            auto* headers = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
            const std::span sections(IMAGE_FIRST_SECTION(headers), headers->FileHeader.NumberOfSections);
            for (const auto& section : sections)
                if (name == std::string_view(reinterpret_cast<const char*>(section.Name), strnlen(reinterpret_cast<const char*>(section.Name), 8)))
                    return { base + section.VirtualAddress, section.Misc.VirtualSize };
            return {};
        }

        bool Contains(Bytes section, const void* address)
        {
            return address >= section.data() && address < section.data() + section.size();
        }

        template <std::size_t Size>
        std::uint8_t* Find(Bytes where, const std::array<int, Size>& pattern)
        {
            const auto found = std::search(where.begin(), where.end(), pattern.begin(), pattern.end(),
                [](std::uint8_t byte, int wanted) { return wanted == AnyByte || byte == wanted; });
            return found == where.end() ? nullptr : &*found;
        }

        template <typename Install>
        bool Retry(Install install)
        {
            constexpr auto interval = std::chrono::milliseconds(100);
            constexpr int attempts = 600;
            for (int i = 0; i < attempts; ++i, std::this_thread::sleep_for(interval))
                if (install())
                    return true;
            return false;
        }
    }

    namespace display
    {
        enum WindowMode : int
        {
            WindowedFullscreen = 1,
            Windowed = 2,
        };

        SafetyHookInline requestHook;

        HWND Window()
        {
            static HWND window = nullptr;
            if (!IsWindow(window))
            {
                window = nullptr;
                EnumWindows([](HWND candidate, LPARAM found) -> BOOL {
                    DWORD process = 0;
                    wchar_t name[32]{};
                    GetWindowThreadProcessId(candidate, &process);
                    GetClassNameW(candidate, name, static_cast<int>(std::size(name)));
                    if (process != GetCurrentProcessId() || !IsWindowVisible(candidate) || std::wstring_view(name) != L"UnrealWindow")
                        return TRUE;
                    *reinterpret_cast<HWND*>(found) = candidate;
                    return FALSE;
                }, reinterpret_cast<LPARAM>(&window));
            }
            return window;
        }

        Size Picture()
        {
            RECT client{};
            GetClientRect(Window(), &client);
            return { client.right, client.bottom };
        }

        Size Desktop()
        {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode);
            return { static_cast<int>(mode.dmPelsWidth), static_cast<int>(mode.dmPelsHeight) };
        }

        bool IsControlled()
        {
            return settings::resolution.IsValid() || settings::borderless;
        }

        Size Wanted()
        {
            const Size desktop = Desktop();
            const Size wanted = settings::resolution.IsValid() ? settings::resolution : desktop;
            const float fit = (std::min)({ 1.0f, static_cast<float>(desktop.width) / wanted.width, static_cast<float>(desktop.height) / wanted.height });
            return { static_cast<int>(std::lround(wanted.width * fit)), static_cast<int>(std::lround(wanted.height * fit)) };
        }

        WindowMode ModeFor(Size size)
        {
            return settings::borderless && size == Desktop() ? WindowedFullscreen : Windowed;
        }

        void RequestResolution(int width, int height, int mode)
        {
            if (IsControlled())
            {
                const Size wanted = Wanted();
                SPDLOG_INFO("Game asked for {}x{} mode {}; using {}x{} mode {}.", width, height, mode, wanted.width, wanted.height, static_cast<int>(ModeFor(wanted)));
                width = wanted.width;
                height = wanted.height;
                mode = ModeFor(wanted);
            }
            requestHook.call<void>(width, height, mode);
        }

        void RemoveFrame(Size size)
        {
            constexpr LONG_PTR frame = WS_CAPTION | WS_THICKFRAME;
            const HWND window = Window();
            const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
            if (!(style & frame))
                return;
            const Size desktop = Desktop();
            SetWindowLongPtrW(window, GWL_STYLE, style & ~frame);
            SetWindowPos(window, nullptr, (desktop.width - size.width) / 2, (desktop.height - size.height) / 2, size.width, size.height,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }

        void KeepWanted()
        {
            constexpr int maxAttempts = 5;
            static int attempts = 0;
            static Size requested;
            if (!IsControlled() || IsIconic(Window()))
                return;
            const Size wanted = Wanted();
            if (requested != wanted)
                attempts = 0;
            requested = wanted;
            if (settings::borderless && ModeFor(wanted) == Windowed)
                RemoveFrame(wanted);
            if (Picture() == wanted)
                attempts = 0;
            else if (attempts++ < maxAttempts)
                requestHook.call<void>(wanted.width, wanted.height, static_cast<int>(ModeFor(wanted)));
        }

        std::uint8_t* FunctionContaining(std::uint8_t* code)
        {
            DWORD64 base = 0;
            const auto* function = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(code), &base, nullptr);
            return function ? reinterpret_cast<std::uint8_t*>(base + function->BeginAddress) : nullptr;
        }

        std::uint8_t* FindRequestResolution()
        {
            constexpr std::wstring_view format(L"%dx%d%s", 8);
            constexpr std::array loadFormat{ 0x48, 0x8D, 0x15 };
            constexpr std::array testMode{ 0x45, 0x85, 0xC0 };
            constexpr std::size_t nextInstruction = 7, prologue = 64;
            const auto code = game::Section(".text");
            for (auto rest = code; auto* load = game::Find(rest, loadFormat); rest = { load + 1, code.data() + code.size() })
            {
                std::int32_t offset = 0;
                std::memcpy(&offset, load + loadFormat.size(), sizeof(offset));
                auto* text = load + nextInstruction + offset;
                if (!game::Contains(game::Section(".rdata"), text) || std::memcmp(text, format.data(), format.size() * sizeof(wchar_t)) != 0)
                    continue;
                auto* function = FunctionContaining(load);
                if (function && game::Find({ function, prologue }, testMode))
                    return function;
            }
            return nullptr;
        }

        bool Install()
        {
            if (auto* request = FindRequestResolution())
                requestHook = safetyhook::create_inline(request, RequestResolution);
            return static_cast<bool>(requestHook);
        }
    }

    namespace scripting
    {
        struct RegisteredFunction
        {
            const char* name;
            std::uint8_t* code;
        };

        bool ReadsScriptFrame(std::uint8_t* code)
        {
            constexpr std::array loadScriptPosition{ 0x48, 0x8B, 0x42, 0x20 };
            constexpr std::size_t prologue = 24;
            return game::Find({ code, prologue }, loadScriptPosition) != nullptr;
        }

        std::uint8_t* Find(std::string_view name)
        {
            const auto constants = game::Section(".rdata");
            const auto code = game::Section(".text");
            const std::span words(reinterpret_cast<std::uint8_t**>(constants.data()), constants.size() / sizeof(void*));
            for (std::size_t i = 0; i + 1 < words.size(); ++i)
            {
                const auto& function = reinterpret_cast<const RegisteredFunction&>(words[i]);
                if (game::Contains(code, function.code) && game::Contains(constants, function.name) && name == function.name && ReadsScriptFrame(function.code))
                    return function.code;
            }
            return nullptr;
        }

        bool* FlagReturnedBy(std::uint8_t* getter)
        {
            constexpr std::array returnFlag{ 0x0F, 0xB6, 0x05, game::AnyByte, game::AnyByte, game::AnyByte, game::AnyByte,
                0x48, 0x89, 0x4A, 0x20, 0x41, 0x88, 0x00, 0xC3 };
            constexpr std::size_t getterSize = 48, displacement = 3, nextInstruction = 7;
            auto* load = getter ? game::Find({ getter, getterSize }, returnFlag) : nullptr;
            if (!load)
                return nullptr;
            std::int32_t offset = 0;
            std::memcpy(&offset, load + displacement, sizeof(offset));
            return reinterpret_cast<bool*>(load + nextInstruction + offset);
        }
    }

    namespace camera
    {
        constexpr float originalAspect = 16.0f / 9.0f;
        constexpr std::size_t viewFov = 0x18;

        SafetyHookMid viewHook;
        Size picture;
        ULONGLONG movieShown = 0;

        bool IsMovieShowing()
        {
            constexpr ULONGLONG recent = 100;
            return movieShown && GetTickCount64() - movieShown < recent;
        }

        float WidenedFov(float fov, float aspect)
        {
            constexpr float maxFov = 170.0f;
            constexpr float halfRadians = std::numbers::pi_v<float> / 360.0f;
            const float widening = settings::widenOnUltrawide ? (std::max)(1.0f, aspect / originalAspect) : 1.0f;
            const float scaled = (std::min)(fov * settings::fovMultiplier, maxFov);
            return (std::min)(std::atan(std::tan(scaled * halfRadians) * widening) / halfRadians, maxFov);
        }

        void Refresh()
        {
            constexpr ULONGLONG checkInterval = 1000, sizeInterval = 100;
            static ULONGLONG nextCheck = 0, nextSize = 0;
            const ULONGLONG now = GetTickCount64();
            if (now >= nextCheck)
            {
                nextCheck = now + checkInterval;
                settings::ReloadWhenChanged();
                display::KeepWanted();
            }
            if (now >= nextSize)
            {
                nextSize = now + sizeInterval;
                if (const Size current = display::Picture(); current.IsValid())
                    picture = current;
            }
        }

        void ChangeView(SafetyHookContext& ctx)
        {
            Refresh();
            if (!picture.IsValid())
                return;
            const float aspect = settings::blackMovieSides && IsMovieShowing() ? originalAspect : picture.Aspect();
            auto& fov = *reinterpret_cast<float*>(ctx.rdi + viewFov);
            fov = WidenedFov(fov, aspect);
            std::memcpy(&ctx.rax, &aspect, sizeof(aspect));
        }

        bool Install()
        {
            constexpr std::array pattern{ 0xF3, 0x0F, 0x11, 0x47, static_cast<int>(viewFov), 0x8B, 0x83, 0x60, 0x02, 0x00, 0x00, 0x89, 0x47, 0x2C,
                0x8B, 0x83, 0x64, 0x02, 0x00, 0x00 };
            constexpr std::size_t storeAspect = 11;
            auto* code = game::Find(game::Section(".text"), pattern);
            if (code)
                viewHook = safetyhook::create_mid(code + storeAspect, ChangeView);
            return static_cast<bool>(viewHook);
        }
    }

    namespace hud
    {
        struct Point
        {
            float x;
            float y;
        };

        struct Geometry
        {
            Point size;
            float scale;
            Point absolutePosition;
            Point position;
            float renderMatrix[4];
            Point renderTranslation;
            bool hasRenderTransform;
        };

        struct ArrangedWidget
        {
            Geometry geometry;
            std::uint8_t* widget;
            void* references;
        };

        struct ArrangedChildren
        {
            std::uint8_t visibility;
            ArrangedWidget first[4];
            ArrangedWidget* more;
            int count;

            std::span<ArrangedWidget> All() { return { more ? more : first, static_cast<std::size_t>(count) }; }
        };

        struct Anchors
        {
            Point minimum;
            Point maximum;
        };

        constexpr std::size_t widgetType = 0x120, canvasSlots = 0x210, canvasSlotCount = 0x218, slotWidget = 0x10, slotAnchors = 0x48;
        constexpr std::size_t imageBrush = 0x200, brushResource = 0x48, objectClass = 0x10, objectName = 0x18;
        constexpr std::size_t materialTextures = 0xC0, materialTextureCount = 0xC8, textureParameterSize = 0x28, textureParameterValue = 0x10;

        struct Names
        {
            std::uint64_t image;
            std::uint64_t blur;
            std::uint64_t border;
            std::uint64_t dynamicMaterial;
            std::uint64_t movieTexture;
            std::uint64_t battleShade;
        };

        SafetyHookInline arrangeHook;
        Names names{};

        template <typename T>
        T& Field(void* object, std::size_t offset)
        {
            return *reinterpret_cast<T*>(static_cast<std::uint8_t*>(object) + offset);
        }

        bool IsCentered()
        {
            const bool isWide = camera::picture.Aspect() > camera::originalAspect;
            return settings::hudLayout == settings::Centered || (settings::hudLayout == settings::CenteredOnWideScreens && isWide);
        }

        bool CoversPicture(const Geometry& area)
        {
            constexpr float tolerance = 2.0f;
            return std::abs(area.size.x * area.scale - camera::picture.width) < tolerance &&
                std::abs(area.size.y * area.scale - camera::picture.height) < tolerance;
        }

        Geometry CenteredArea(Geometry area)
        {
            const Point full = area.size;
            area.size = { (std::min)(full.x, full.y * camera::originalAspect), (std::min)(full.y, full.x / camera::originalAspect) };
            const Point margin{ (full.x - area.size.x) / 2.0f * area.scale, (full.y - area.size.y) / 2.0f * area.scale };
            for (Point* origin : { &area.absolutePosition, &area.renderTranslation })
            {
                origin->x += margin.x;
                origin->y += margin.y;
            }
            return area;
        }

        bool IsStretched(void* canvas, const std::uint8_t* widget)
        {
            const std::span slots(Field<std::uint8_t**>(canvas, canvasSlots), Field<int>(canvas, canvasSlotCount));
            for (auto* slot : slots)
                if (Field<std::uint8_t*>(slot, slotWidget) == widget)
                {
                    const auto& anchors = Field<Anchors>(slot, slotAnchors);
                    return anchors.minimum.x == 0.0f && anchors.minimum.y == 0.0f && anchors.maximum.x == 1.0f && anchors.maximum.y == 1.0f;
                }
            return false;
        }

        bool IsBackdrop(std::uint8_t* widget)
        {
            const auto type = Field<std::uint64_t>(widget, widgetType);
            return type == names.image || type == names.blur || type == names.border;
        }

        bool CoversCenter(const Geometry& area, const Geometry& center)
        {
            constexpr float tolerance = 2.0f;
            const float left = area.absolutePosition.x - center.absolutePosition.x;
            const float right = area.size.x * area.scale - center.size.x * center.scale + left;
            return left < tolerance && right > -tolerance && area.size.y * area.scale > center.size.y * center.scale - tolerance;
        }

        bool IsBattleShade(std::uint8_t* widget)
        {
            if (Field<std::uint64_t>(widget, widgetType) != names.image)
                return false;
            void* brush = Field<void*>(widget, imageBrush);
            void* material = brush ? Field<void*>(brush, brushResource) : nullptr;
            return material && Field<std::uint64_t>(material, objectName) == names.battleShade;
        }

        bool IsPlainColor(std::uint8_t* widget)
        {
            if (Field<std::uint64_t>(widget, widgetType) != names.image)
                return false;
            void* brush = Field<void*>(widget, imageBrush);
            return brush && !Field<void*>(brush, brushResource);
        }

        bool IsA(void* object, std::uint64_t className)
        {
            return object && Field<std::uint64_t>(Field<void*>(object, objectClass), objectName) == className;
        }

        bool IsMovie(std::uint8_t* widget)
        {
            if (Field<std::uint64_t>(widget, widgetType) != names.image)
                return false;
            void* brush = Field<void*>(widget, imageBrush);
            void* material = brush ? Field<void*>(brush, brushResource) : nullptr;
            if (!IsA(material, names.dynamicMaterial))
                return false;
            auto* parameters = Field<std::uint8_t*>(material, materialTextures);
            for (int i = 0; i < Field<int>(material, materialTextureCount); ++i)
                if (IsA(Field<void*>(parameters, i * textureParameterSize + textureParameterValue), names.movieTexture))
                    return true;
            return false;
        }

        void Arrange(void* canvas, const Geometry* area, ArrangedChildren* children, void* layers)
        {
            static Geometry screen, center;
            const bool isScreen = camera::picture.IsValid() && IsCentered() && CoversPicture(*area);
            if (isScreen)
            {
                screen = *area;
                center = CenteredArea(*area);
            }
            const Geometry used = isScreen ? center : *area;
            arrangeHook.call<void>(canvas, &used, children, layers);
            const bool isCentered = IsCentered() && CoversCenter(used, center);
            if (!isCentered && !CoversPicture(used))
                return;
            for (auto& child : children->All())
            {
                if (!CoversCenter(child.geometry, used) || !IsBackdrop(child.widget) || !(IsPlainColor(child.widget) || IsStretched(canvas, child.widget)))
                    continue;
                if (settings::keepMovieShape && IsMovie(child.widget))
                {
                    child.geometry = CenteredArea(child.geometry);
                    camera::movieShown = GetTickCount64();
                }
                else if (isCentered)
                    child.geometry = !settings::showBattleShade && IsBattleShade(child.widget) ? Geometry{} : screen;
            }
        }

        bool FindNames()
        {
            constexpr std::string_view knownType("SConstraintCanvas", 18);
            constexpr std::array loadText{ 0x48, 0x8D, 0x15 };
            constexpr std::array call{ 0xE8 };
            constexpr std::size_t nextInstruction = 7, reach = 48;
            constexpr int addName = 1, noNumber = 0, notHardcoded = -1;
            const auto code = game::Section(".text");
            const auto constants = game::Section(".rdata");
            for (auto rest = code; auto* load = game::Find(rest, loadText); rest = { load + 1, code.data() + code.size() })
            {
                auto* text = load + nextInstruction + Field<std::int32_t>(load, loadText.size());
                if (!game::Contains(constants, text) || std::memcmp(text, knownType.data(), knownType.size()) != 0)
                    continue;
                auto* branch = game::Find({ load + nextInstruction, reach }, call);
                if (!branch)
                    continue;
                const auto makeName = reinterpret_cast<void (*)(std::uint64_t*, const char*, int, int, bool, int)>(branch + 5 + Field<std::int32_t>(branch, 1));
                const auto find = [&](std::uint64_t& name, const char* text) { makeName(&name, text, noNumber, addName, true, notHardcoded); };
                find(names.image, "SImage");
                find(names.blur, "SBackgroundBlur");
                find(names.border, "SBorder");
                find(names.dynamicMaterial, "MaterialInstanceDynamic");
                find(names.movieTexture, "ManaComponentTexture");
                find(names.battleShade, "TO14_M_GUI_BTL_BACK");
                return true;
            }
            return false;
        }

        bool Install()
        {
            constexpr std::array pattern{ 0x4C, 0x8B, 0xDC, 0x55, 0x49, 0x8D, 0xAB, 0xA8, 0xFC, 0xFF, 0xFF, 0x48, 0x81, 0xEC, 0x50, 0x04, 0x00, 0x00 };
            auto* arrange = game::Find(game::Section(".text"), pattern);
            if (arrange && FindNames())
                arrangeHook = safetyhook::create_inline(arrange, Arrange);
            return static_cast<bool>(arrangeHook);
        }
    }

    namespace intro
    {
        SafetyHookInline logosSetter, moviePlay, movieFinished;
        bool* showLogos = nullptr;
        std::atomic<bool> openingPending = true;
        std::atomic<void*> openingMovie = nullptr;

        void KeepLogosOff(void* scene, void* frame, void* result)
        {
            logosSetter.call<void>(scene, frame, result);
            *showLogos = false;
        }

        void PlayMovie(void* movie, void* frame, void* result)
        {
            openingMovie = openingPending.exchange(false) ? movie : nullptr;
            moviePlay.call<void>(movie, frame, result);
        }

        void IsMovieFinished(void* movie, void* frame, bool* result)
        {
            movieFinished.call<void>(movie, frame, result);
            *result |= movie == openingMovie;
        }

        bool Skip()
        {
            auto* setter = scripting::Find("SetStartupLogo");
            auto* play = scripting::Find("MoviePlay");
            auto* finished = scripting::Find("IsEnd");
            bool* showSaveNotice = scripting::FlagReturnedBy(scripting::Find("IsStartupAutoSaveDisplay"));
            showLogos = scripting::FlagReturnedBy(scripting::Find("IsStartupLogo"));
            if (!setter || !play || !finished || !showSaveNotice || !showLogos)
                return false;
            *showSaveNotice = false;
            logosSetter = safetyhook::create_inline(setter, KeepLogosOff);
            moviePlay = safetyhook::create_inline(play, PlayMovie);
            movieFinished = safetyhook::create_inline(finished, IsMovieFinished);
            return logosSetter && moviePlay && movieFinished;
        }
    }

    void Report(const char* feature, bool installed)
    {
        if (installed)
            SPDLOG_INFO("{} ready.", feature);
        else
            SPDLOG_ERROR("{} not found in this game version.", feature);
    }

    DWORD WINAPI Main(LPVOID)
    {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(thisModule, path, MAX_PATH);
        const auto folder = std::filesystem::path(path).parent_path();
        spdlog::set_default_logger(spdlog::basic_logger_mt("ToA_ARFix", (folder / "ToA_ARFix.log").string(), true));
        spdlog::set_pattern("[%H:%M:%S.%e] %v");
        spdlog::flush_on(spdlog::level::info);
        SPDLOG_INFO("{} v{}", sFixName, sFixVersion);
        settings::file = folder / "ToA_ARFix.ini";
        settings::Read();
        if (settings::skipIntro)
            Report("Intro skip", game::Retry(intro::Skip));
        Report("Resolution", game::Retry(display::Install));
        Report("Camera", game::Retry(camera::Install));
        Report("HUD", game::Retry(hud::Install));
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        thisModule = module;
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr))
            CloseHandle(thread);
    }
    return TRUE;
}
